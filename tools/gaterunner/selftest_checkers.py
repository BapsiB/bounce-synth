#!/usr/bin/env python3
"""Checker shape self-test for GATE-P1 pre-flight (L-17 v2)."""
from __future__ import annotations

import json
import os
import sys
from dataclasses import dataclass
from typing import Any

REPO_ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
sys.path.insert(0, os.path.join(REPO_ROOT, "tools", "gaterunner"))

from check_p1a import (  # noqa: E402
    check_center_ball_symmetry,
    check_fixture_admissibility,
    compare_reference_agreement,
    read_engine_events,
)
from ref_parse import derive_confirmatory_window  # noqa: E402

FIXTURE_ROOTS = [
    os.path.join(REPO_ROOT, "tools", "gaterunner", "selftest_fixtures"),
    os.path.join(REPO_ROOT, "tests", "fixtures", "gaterunner-selftest"),
]


@dataclass
class VectorSpec:
    name: str
    expect_pass: bool
    expected_fail: bool = False
    zero_event: bool = False
    symmetry: bool = False
    inadmissible: bool = False
    na_reporting: bool = False
    window_assert: int | None = None


VECTORS: list[VectorSpec] = [
    VectorSpec("rational_5_2", expect_pass=True),
    VectorSpec("decimal_scientific", expect_pass=True),
    VectorSpec("zero_event", expect_pass=True, zero_event=True),
    VectorSpec("within_tolerance", expect_pass=True),
    VectorSpec("over_tolerance", expect_pass=False, expected_fail=True),
    VectorSpec("rational_hexfloat_mixed", expect_pass=True),
    VectorSpec("five_ball_tb1", expect_pass=True),
    VectorSpec("short_stream_fail", expect_pass=False, expected_fail=True, window_assert=3),
    VectorSpec("symmetry_fail", expect_pass=False, expected_fail=True, symmetry=True),
    VectorSpec("symmetry_missing_vx", expect_pass=False, expected_fail=True, symmetry=True),
    VectorSpec("termination_settle", expect_pass=True, window_assert=2),
    VectorSpec("termination_horizon", expect_pass=True, window_assert=2),
    VectorSpec("termination_cap", expect_pass=True, window_assert=12),
    VectorSpec("inadmissible_short_ref", expect_pass=False, inadmissible=True),
    VectorSpec("tie_set_swap", expect_pass=True),
    VectorSpec("tie_set_value_fail", expect_pass=False, expected_fail=True),
    VectorSpec("tie_set_boundary_order", expect_pass=False, expected_fail=True),
    VectorSpec("na_reporting", expect_pass=False, inadmissible=True, na_reporting=True),
]


def resolve_vector_dir(name: str) -> str:
    for root in FIXTURE_ROOTS:
        candidate = os.path.join(root, name)
        if os.path.isdir(candidate):
            return candidate
    raise FileNotFoundError(f"selftest vector not found: {name}")


def load_vector(name: str) -> tuple[dict[str, Any], list[dict[str, Any]], list[dict[str, Any]]]:
    vector_dir = resolve_vector_dir(name)
    fixture_path = os.path.join(vector_dir, "fixture.json")
    events_path = os.path.join(vector_dir, "events.jsonl")
    with open(fixture_path, encoding="utf-8") as handle:
        fixture = json.load(handle)
    refs = fixture.get("reference_events", [])
    eng = read_engine_events(events_path)
    return fixture, refs, eng


def run_vector(spec: VectorSpec) -> tuple[str, str, str]:
    fixture, refs, eng = load_vector(spec.name)
    scenario_id = fixture.get("scenario_id", spec.name)

    if spec.inadmissible:
        verdict_class, rule = check_fixture_admissibility(fixture, scenario_id)
        passed = verdict_class is None
        if spec.na_reporting:
            detail = f"rule={rule} worst=n/a"
            status = "PASS" if verdict_class == "INADMISSIBLE_FIXTURE" and "n/a" in detail else "FAIL"
            return spec.name, status, detail
        detail = f"verdict={verdict_class} rule={rule}"
        status = "INADMISSIBLE_FIXTURE" if verdict_class == "INADMISSIBLE_FIXTURE" else "FAIL"
        return spec.name, status, detail

    if spec.zero_event:
        passed = len(refs) == 0 and len(eng) == 0
        detail = "count-only empty reference and engine"
    elif spec.symmetry:
        window = derive_confirmatory_window(fixture, scenario_id)
        sym_ok, sym_note = check_center_ball_symmetry(scenario_id, fixture, refs, eng, window)
        passed = sym_ok
        detail = sym_note or f"window={window}"
    else:
        window = derive_confirmatory_window(fixture, scenario_id)
        if spec.window_assert is not None and window != spec.window_assert:
            return spec.name, "FAIL", f"window={window} expected {spec.window_assert}"
        passed, worst_dt, worst_ds, rules = compare_reference_agreement(refs, eng, window)
        if worst_dt is None or worst_ds is None:
            detail = f"window={window} worst_|dt|=n/a worst_|ds|=n/a rules={','.join(rules)}"
        else:
            detail = (
                f"window={window} worst_|dt|={worst_dt:.6e} worst_|ds|={worst_ds:.6e} "
                f"rules={','.join(rules)}"
            )

    if spec.expected_fail:
        status = "expected-fail ok" if not passed else "FAIL"
    elif passed == spec.expect_pass:
        status = "PASS"
    else:
        status = "FAIL"

    return spec.name, status, detail


def main() -> int:
    print(f"{'vector':<28} {'status':>18} detail")
    ok = True
    for spec in VECTORS:
        name, status, detail = run_vector(spec)
        if status == "FAIL":
            ok = False
        print(f"{name:<28} {status:>18} {detail}")

    if not ok:
        print("checker-shape-selftest: FAIL")
        return 1
    print("checker-shape-selftest: PASS")
    return 0


if __name__ == "__main__":
    sys.exit(main())
