# SPDX-License-Identifier: GPL-3.0-only
"""Sanity checks for the references and measurement code, without the engine."""
import io
import unittest
from fractions import Fraction as F

from cases import cases, references
from run import EVENT, measure, stable


CASES = {c["name"]: c for c in cases()}


def event(t, x, seq):
    return EVENT.pack(t, x, 1, 0, 1, 1, 0, seq, 1)


class BenchmarkTest(unittest.TestCase):
    def test_exact_pair(self):
        for name in ("separated", "close", "tangent", "near-miss"):
            c = CASES[name]
            _, a, _, b, _, d = map(F, c["segments"][0])
            centre = F(c["centre"])
            # X(u)=u. Compare all coefficients of 1-u²-Y(u) with (u-c)²-d².
            self.assertEqual([1-a, 2*(a-b), -1-a+2*b-d],
                             [centre**2-F(c["half_gap_squared"]), -2*centre, 1])
            ref, _ = references(c)
            if name in ("separated", "close"):
                t, x = next(ref)
                self.assertEqual(t, x)
                self.assertLess(t, centre)
                self.assertEqual((F(t)-centre)**2, F(c["half_gap_squared"]))

    def test_signed_error_and_interval(self):
        trace = io.BytesIO()
        data = event(1.25, 1, 0) + event(2.875, -1, 1)
        m = measure(CASES["bowl-dyadic"], data, b"", trace)
        self.assertEqual(m["signed_s"], {1: .25, 2: -.125})
        self.assertEqual(m["peak_interval_s"], .375)
        self.assertEqual(m["first_sequence_change"], 3)
        self.assertEqual(len(trace.getvalue()), 48)

    def test_sequence_before_error(self):
        missing = measure(CASES["close"], b"", b"", None)
        self.assertEqual(missing["count_delta"], -1)
        self.assertNotIn("peak_s", missing)
        for t, x in [(1, 1), (1+1e-10, 1), (3, 1), (5, -1)]:
            data = event(1, 1, 0) + event(t, x, 1)
            m = measure(CASES["bowl-dyadic"], data, b"", None)
            self.assertEqual(m["first_sequence_change"], 2)
            self.assertEqual(m["duplicate_contacts"], int(t == 1))

    def test_comparison(self):
        a = dict(cpu={"max_us": 4}, event_sha256="a", replay_equal=True)
        self.assertEqual(stable(a), stable(dict(a, cpu={"max_us": 5})))
        self.assertNotEqual(stable(a), stable(dict(a, event_sha256="b")))
        self.assertNotEqual(stable(a), stable(dict(a, replay_equal=False)))


if __name__ == "__main__":
    unittest.main()
