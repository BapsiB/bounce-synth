#!/usr/bin/env python3
"""Verify C-001-T22 finite-horizon drift against 55-digit references."""

from __future__ import annotations

import json
import subprocess
import sys
import tempfile
from pathlib import Path
from typing import Any

import mpmath as mp


REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tools" / "refsim"))
import tier2_refsim as t2  # noqa: E402

RUN_ID = "C-001-T22-001"
HORIZON = 1000
TIME_LIMIT_200 = mp.mpf("2e-8")
TIME_LIMIT_1000 = mp.mpf("2.5e-7")
POSITION_LIMIT_200 = mp.mpf("1e-8")
POSITION_LIMIT_1000 = mp.mpf("2e-7")


def registered_flat_fixture() -> dict[str, Any]:
    return {
        "curve": {
            "coeffs": ["0"],
            "curve_id": "C-001-T22-registered-flat",
            "domain": ["0", "1000"],
            "family": "polynomial",
        },
        "initial_state": [
            {
                "ball_id": 0,
                "pos": {"x": "0", "y": "1"},
                "radius": "0.1",
                "restitution": "1",
                "vel": {"vx": "0.1", "vy": "0"},
            }
        ],
        "physics": {"gravity": "10"},
        "provenance_tier": 1,
        "reference_events": [],
        "scenario_id": "C-001-T22-registered-flat",
        "schema_version": "1",
    }


def read_fixture(path: Path) -> dict[str, Any]:
    return json.loads(path.read_text(encoding="utf-8"))


def read_events(path: Path) -> list[dict[str, Any]]:
    events = []
    for line in path.read_text(encoding="utf-8").splitlines():
        if not line.strip():
            continue
        row = json.loads(line, parse_float=str)
        if "t" in row:
            events.append(row)
    return events


def run_engine(binary: Path, fixture_path: Path, output_path: Path) -> list[dict[str, Any]]:
    subprocess.run(
        [
            str(binary),
            "--scenario",
            str(fixture_path),
            "--out",
            str(output_path),
            "--max-events",
            str(HORIZON),
        ],
        cwd=REPO_ROOT,
        text=True,
        capture_output=True,
        check=True,
    )
    return read_events(output_path)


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


def worst_error(
    events: list[dict[str, Any]],
    reference: list[tuple[mp.mpf, mp.mpf, mp.mpf]],
    horizon: int,
    event_key: str,
    reference_index: int,
) -> tuple[mp.mpf, int]:
    aligned = min(len(events), len(reference), horizon)
    if aligned == 0:
        return mp.inf, -1
    errors = [
        abs(mp.mpf(events[index][event_key]) - reference[index][reference_index])
        for index in range(aligned)
    ]
    sequence, error = max(enumerate(errors), key=lambda item: item[1])
    return error, sequence


def duplicate_or_non_increasing_count(events: list[dict[str, Any]]) -> int:
    count = 0
    for index in range(1, len(events)):
        previous = events[index - 1]
        current = events[index]
        non_increasing = mp.mpf(current["t"]) <= mp.mpf(previous["t"])
        duplicate = current["t"] == previous["t"] and current["s"] == previous["s"]
        if non_increasing or duplicate:
            count += 1
    return count


def measure(
    label: str,
    verification: str,
    fixture: dict[str, Any],
    fixture_path: Path,
    binary: Path,
    output_path: Path,
) -> dict[str, Any]:
    events = run_engine(binary, fixture_path, output_path)
    reference = independent_reference(fixture)
    time_200 = worst_error(events, reference, 200, "t", 0)
    position_200 = worst_error(events, reference, 200, "s", 1)
    time_1000 = worst_error(events, reference, 1000, "t", 0)
    position_1000 = worst_error(events, reference, 1000, "s", 1)
    bad_order = duplicate_or_non_increasing_count(events)
    return {
        "label": label,
        "verification": verification,
        "event_count": len(events),
        "time_200": time_200,
        "position_200": position_200,
        "time_1000": time_1000,
        "position_1000": position_1000,
        "bad_order": bad_order,
    }


def metric_cell(metric: tuple[mp.mpf, int], unit: str) -> str:
    error, sequence = metric
    return f"{mp.nstr(error, 20)} {unit} @seq {sequence} (run:{RUN_ID})"


def permanent_pass(row: dict[str, Any]) -> bool:
    return (
        row["event_count"] == HORIZON
        and row["bad_order"] == 0
        and row["time_200"][0] <= TIME_LIMIT_200
        and row["time_1000"][0] <= TIME_LIMIT_1000
        and row["position_200"][0] <= POSITION_LIMIT_200
        and row["position_1000"][0] <= POSITION_LIMIT_1000
    )


def main() -> int:
    binary = (REPO_ROOT / "build/default/bounce-run-scenario").resolve()
    if not binary.is_file():
        raise FileNotFoundError(binary)

    flat = registered_flat_fixture()
    cases = [
        (
            "registered flat test",
            "permanent",
            flat,
            None,
        ),
        (
            "calibration parabola",
            "permanent",
            read_fixture(
                REPO_ROOT
                / "data/scenarios/calibration/t17/CF-E1-parabola-periodic.json"
            ),
            REPO_ROOT
            / "data/scenarios/calibration/t17/CF-E1-parabola-periodic.json",
        ),
        (
            "retired flat development cross-check",
            "development",
            read_fixture(
                REPO_ROOT / "tools/dev/experiments/HOB2-flat-periodic-1-body.json"
            ),
            REPO_ROOT / "tools/dev/experiments/HOB2-flat-periodic-1-body.json",
        ),
        (
            "retired parabola development cross-check",
            "development",
            read_fixture(
                REPO_ROOT
                / "tools/dev/experiments/HOB2-parabola-periodic-1-body.json"
            ),
            REPO_ROOT
            / "tools/dev/experiments/HOB2-parabola-periodic-1-body.json",
        ),
    ]

    rows = []
    with tempfile.TemporaryDirectory(prefix="verify_t22_horizon_") as directory:
        temporary = Path(directory)
        flat_path = temporary / "registered-flat.json"
        flat_path.write_text(
            json.dumps(flat, indent=2, sort_keys=True) + "\n", encoding="utf-8"
        )
        for index, (label, verification, fixture, fixture_path) in enumerate(cases):
            source = flat_path if fixture_path is None else fixture_path
            rows.append(
                measure(
                    label,
                    verification,
                    fixture,
                    source,
                    binary,
                    temporary / f"events-{index}.jsonl",
                )
            )

    print(
        "| row | status | event count | worst time error through 200 | "
        "worst position error through 200 | worst time error through 1,000 | "
        "worst position error through 1,000 | duplicate or non-increasing count |"
    )
    print("|---|---|---:|---|---|---|---|---:|")
    for row in rows:
        print(
            f"| {row['label']} | {row['verification']} | "
            f"{row['event_count']} (run:{RUN_ID}) | "
            f"{metric_cell(row['time_200'], 's')} | "
            f"{metric_cell(row['position_200'], 'm')} | "
            f"{metric_cell(row['time_1000'], 's')} | "
            f"{metric_cell(row['position_1000'], 'm')} | "
            f"{row['bad_order']} (run:{RUN_ID}) |"
        )

    passed = all(permanent_pass(row) for row in rows if row["verification"] == "permanent")
    print(
        f"permanent_verification={'PASS' if passed else 'FAILED'} "
        f"(run:{RUN_ID})"
    )
    return 0 if passed else 1


if __name__ == "__main__":
    raise SystemExit(main())
