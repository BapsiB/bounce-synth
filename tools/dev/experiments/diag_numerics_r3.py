#!/usr/bin/env python3
"""Measure one DIAG-NUMERICS-R3 candidate against independent references."""

from __future__ import annotations

import argparse
import hashlib
import json
import math
import subprocess
import sys
import tempfile
from pathlib import Path
from typing import Any

import mpmath as mp


REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tools" / "refsim"))
import tier2_refsim as t2  # noqa: E402

RUN_ID = "DIAG-NUMERICS-R3-001"
HORIZON = 200
FIXTURES = {
    "flat": REPO_ROOT / "tools/dev/experiments/HOB2-flat-periodic-1-body.json",
    "parabola": REPO_ROOT
    / "tools/dev/experiments/HOB2-parabola-periodic-1-body.json",
}
SPLIT = 134217729.0


def file_sha256(path: Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


def read_events(path: Path) -> list[dict[str, Any]]:
    return [
        row
        for line in path.read_text(encoding="utf-8").splitlines()
        if line.strip()
        for row in [json.loads(line)]
        if "t" in row
    ]


def run_engine(binary: Path, fixture_path: Path) -> list[dict[str, Any]]:
    with tempfile.TemporaryDirectory(prefix="diag_numerics_r3_matrix_") as tmp:
        output = Path(tmp) / "events.jsonl"
        subprocess.run(
            [
                str(binary),
                "--scenario",
                str(fixture_path),
                "--out",
                str(output),
                "--max-events",
                str(HORIZON),
            ],
            cwd=REPO_ROOT,
            text=True,
            capture_output=True,
            check=True,
        )
        return read_events(output)


def independent_reference(
    fixture: dict[str, Any],
) -> list[tuple[mp.mpf, mp.mpf, mp.mpf]]:
    ball = fixture["initial_state"][0]
    mp.mp.dps = 55
    return t2.simulate(
        fixture["curve"]["coeffs"],
        ball["pos"]["x"],
        ball["pos"]["y"],
        ball["vel"]["vx"],
        ball["vel"]["vy"],
        fixture["physics"]["gravity"],
        ball["restitution"],
        HORIZON,
    )


def two_sum(a: float, b: float) -> tuple[float, float]:
    total = a + b
    virtual = total - a
    error = (a - (total - virtual)) + (b - virtual)
    return total, error


def quick_two_sum(a: float, b: float) -> tuple[float, float]:
    total = a + b
    return total, b - (total - a)


def dd_add(a: tuple[float, float], b: tuple[float, float]) -> tuple[float, float]:
    hi, lo = two_sum(a[0], b[0])
    return quick_two_sum(hi, lo + a[1] + b[1])


def dd_mul(a: tuple[float, float], b: tuple[float, float]) -> tuple[float, float]:
    product = a[0] * b[0]
    split_a = SPLIT * a[0]
    a_hi = split_a - (split_a - a[0])
    a_lo = a[0] - a_hi
    split_b = SPLIT * b[0]
    b_hi = split_b - (split_b - b[0])
    b_lo = b[0] - b_hi
    error = (
        (a_hi * b_hi - product)
        + a_hi * b_lo
        + a_lo * b_hi
        + a[1] * b[0]
        + a[0] * b[1]
    )
    return quick_two_sum(product, error)


def dd_sub(a: tuple[float, float], b: tuple[float, float]) -> tuple[float, float]:
    return dd_add(a, (-b[0], -b[1]))


def reflect(
    coeffs: list[float], x: float, vx: float, vy: float, restitution: float
) -> tuple[float, float]:
    derivative = 0.0
    for index in range(len(coeffs) - 1, 0, -1):
        derivative = derivative * x + index * coeffs[index]
    normal_length = math.sqrt(derivative * derivative + 1.0)
    nx = -derivative / normal_length
    ny = 1.0 / normal_length
    vx_dd = (vx, 0.0)
    vy_dd = (vy, 0.0)
    nx_dd = (nx, 0.0)
    ny_dd = (ny, 0.0)
    vn = dd_add(dd_mul(vx_dd, nx_dd), dd_mul(vy_dd, ny_dd))
    coefficient = (1.0 + restitution, 0.0)
    reflected_vx = dd_sub(vx_dd, dd_mul(coefficient, dd_mul(vn, nx_dd)))
    reflected_vy = dd_sub(vy_dd, dd_mul(coefficient, dd_mul(vn, ny_dd)))
    return reflected_vx[0] + reflected_vx[1], reflected_vy[0] + reflected_vy[1]


def energy_residuals(
    fixture: dict[str, Any], events: list[dict[str, Any]]
) -> list[float]:
    ball = fixture["initial_state"][0]
    coeffs = [float(mp.mpf(value)) for value in fixture["curve"]["coeffs"]]
    gravity = float(mp.mpf(fixture["physics"]["gravity"]))
    restitution = float(mp.mpf(ball["restitution"]))
    previous_t = 0.0
    vx = float(mp.mpf(ball["vel"]["vx"]))
    vy = float(mp.mpf(ball["vel"]["vy"]))
    initial_y = float(mp.mpf(ball["pos"]["y"]))
    initial_energy = 0.5 * (vx * vx + vy * vy) + gravity * initial_y
    residuals: list[float] = []
    for event in events:
        event_t = float(event["t"])
        event_x = float(event["s"])
        contact_vy = vy - gravity * (event_t - previous_t)
        direction_vx, direction_vy = reflect(
            coeffs, event_x, vx, contact_vy, restitution
        )
        if direction_vx == 0.0:
            raise RuntimeError("cannot recover emitted vy from a zero reflected vx")
        emitted_vx = float(event["vx"])
        direction_scale = emitted_vx / direction_vx
        vx = emitted_vx
        vy = direction_vy * direction_scale
        curve_y = 0.0
        for coefficient in reversed(coeffs):
            curve_y = curve_y * event_x + coefficient
        energy = 0.5 * (vx * vx + vy * vy) + gravity * curve_y
        residuals.append(abs(energy - initial_energy))
        previous_t = event_t
    return residuals


def worst_error(
    events: list[dict[str, Any]],
    reference: list[tuple[mp.mpf, mp.mpf, mp.mpf]],
    event_key: str,
    reference_index: int,
) -> dict[str, Any]:
    errors = [
        abs(mp.mpf(str(event[event_key])) - reference[index][reference_index])
        for index, event in enumerate(events[: len(reference)])
    ]
    if not errors:
        return {"error": "n/a", "seq": "n/a"}
    seq, error = max(enumerate(errors), key=lambda item: item[1])
    return {"error": mp.nstr(error, 20), "seq": seq}


def first_divergence(
    events: list[dict[str, Any]],
    reference: list[tuple[mp.mpf, mp.mpf, mp.mpf]],
) -> dict[str, Any]:
    aligned = min(len(events), len(reference))
    for seq in range(aligned):
        time_error = abs(mp.mpf(str(events[seq]["t"])) - reference[seq][0])
        position_error = abs(mp.mpf(str(events[seq]["s"])) - reference[seq][1])
        if time_error > mp.mpf("1e-9") or position_error > mp.mpf("1e-9"):
            if seq > 0 and float(events[seq]["t"]) <= float(events[seq - 1]["t"]):
                mechanism = "duplicate/non-increasing false departure contact"
            elif (
                seq > 0
                and float(events[seq]["t"]) - float(events[seq - 1]["t"]) < 1e-12
            ):
                mechanism = "sub-picosecond false departure contact"
            else:
                mechanism = "recursive state/root divergence"
            return {
                "seq": seq,
                "time_error": mp.nstr(time_error, 20),
                "position_error": mp.nstr(position_error, 20),
                "mechanism": mechanism,
            }
    if len(events) != len(reference):
        return {
            "seq": aligned,
            "time_error": "n/a",
            "position_error": "n/a",
            "mechanism": "event-count shortfall",
        }
    return {
        "seq": "none",
        "time_error": "0",
        "position_error": "0",
        "mechanism": "none within 200 events",
    }


def analyze_fixture(
    fixture_path: Path, events: list[dict[str, Any]]
) -> dict[str, Any]:
    fixture = json.loads(fixture_path.read_text(encoding="utf-8"))
    reference = independent_reference(fixture)
    non_increasing = sum(
        float(events[index]["t"]) <= float(events[index - 1]["t"])
        for index in range(1, len(events))
    )
    residuals = energy_residuals(fixture, events)
    return {
        "event_count": len(events),
        "worst_time": worst_error(events, reference, "t", 0),
        "worst_position": worst_error(events, reference, "s", 1),
        "maximum_mechanical_energy_residual": (
            format(max(residuals), ".17g") if residuals else "n/a"
        ),
        "first_divergence": first_divergence(events, reference),
        "duplicate_or_non_increasing_time_count": non_increasing,
    }


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--label", required=True)
    parser.add_argument("--commit", required=True)
    parser.add_argument("--binary", required=True, type=Path)
    args = parser.parse_args()
    binary = args.binary.resolve()
    results = {
        name: analyze_fixture(path, run_engine(binary, path))
        for name, path in FIXTURES.items()
    }
    row = {
        "run_id": RUN_ID,
        "candidate": args.label,
        "branch_commit": args.commit,
        "binary_sha256": file_sha256(binary),
        "flat_event_count": results["flat"]["event_count"],
        "flat_worst_time": results["flat"]["worst_time"],
        "flat_worst_position": results["flat"]["worst_position"],
        "flat_maximum_mechanical_energy_residual": results["flat"][
            "maximum_mechanical_energy_residual"
        ],
        "parabola_event_count": results["parabola"]["event_count"],
        "parabola_first_divergence": results["parabola"]["first_divergence"],
        "parabola_worst_aligned_time": results["parabola"]["worst_time"],
        "parabola_worst_aligned_position": results["parabola"]["worst_position"],
        "duplicate_or_non_increasing_time_count": results["parabola"][
            "duplicate_or_non_increasing_time_count"
        ],
    }
    print(json.dumps(row, sort_keys=True, separators=(",", ":")))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
