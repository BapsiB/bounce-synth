#!/usr/bin/env python3
"""C-001-T20 development comparison against heldout_retired_b1 (v1.8 H2).

Uses v1.7 G3 tie-set pairing semantics from tools/gaterunner/check_p1a.py.
Does not touch data/scenarios/heldout/.
"""
from __future__ import annotations

import argparse
import json
import os
import subprocess
import sys
import tempfile
from fractions import Fraction
from typing import Any

REPO_ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
RETIRED_DIR = os.path.join(REPO_ROOT, "data", "scenarios", "heldout_retired_b1")
sys.path.insert(0, os.path.join(REPO_ROOT, "tools", "gaterunner"))

from check_p1a import (  # noqa: E402
    build_tie_sets,
    center_ball_id,
    compare_reference_agreement,
    engine_contact_x,
    engine_post_vx,
    event_identity_matches,
    read_engine_events,
)
from ref_parse import parse_reference_number  # noqa: E402

DELTA_ORDER = Fraction(1, 10**12)

SCENARIOS = [
    ("HOB-parabola-settle-3", 6),
    ("HOB-parabola-settle-4", 8),
    ("HOB-parabola-D4scene-1", 40),
    ("HOB-parabola-periodic-1", 6),
    ("HOB-parabola-periodic-2", 6),
]


def find_run_scenario() -> str:
    candidates = [
        os.path.join(REPO_ROOT, "build", "bounce-run-scenario"),
        os.path.join(REPO_ROOT, "build", "default", "bounce-run-scenario"),
    ]
    for path in candidates:
        if os.path.isfile(path) and os.access(path, os.X_OK):
            return path
    raise FileNotFoundError("bounce-run-scenario not found under build/")


def load_fixture(scenario_id: str) -> dict[str, Any]:
    path = os.path.join(RETIRED_DIR, scenario_id + ".json")
    with open(path, encoding="utf-8") as handle:
        return json.load(handle)


def count_identity_mismatches(
    refs: list[dict[str, Any]], eng: list[dict[str, Any]], window: int
) -> int:
    if len(refs) < window or len(eng) < window:
        return window
    tie_sets = build_tie_sets(refs, window)
    mismatches = 0
    eng_idx = 0
    for set_num, ref_indices in enumerate(tie_sets):
        chunk = len(ref_indices)
        if eng_idx + chunk > len(eng):
            mismatches += chunk
            break
        eng_slice = eng[eng_idx : eng_idx + chunk]
        eng_idx += chunk
        ref_balls = sorted(int(refs[i]["ball_id"]) for i in ref_indices)
        eng_balls = sorted(int(e.get("ball_id", -1)) for e in eng_slice)
        if ref_balls != eng_balls:
            mismatches += chunk
            continue
        for ref_index in ref_indices:
            ball_id = int(refs[ref_index]["ball_id"])
            matches = [e for e in eng_slice if int(e.get("ball_id", -1)) == ball_id]
            if len(matches) != 1:
                mismatches += 1
        if set_num + 1 < len(tie_sets):
            next_indices = tie_sets[set_num + 1]
            if eng_idx >= len(eng):
                mismatches += 1
            else:
                if not event_identity_matches(refs[ref_indices[-1]], eng_slice[-1]):
                    mismatches += 1
                if not event_identity_matches(refs[next_indices[0]], eng[eng_idx]):
                    mismatches += 1
    return mismatches


def extra_in_window_events(
    refs: list[dict[str, Any]], eng: list[dict[str, Any]], window: int
) -> int:
    """Engine events inside the reference time window that have no G3 counterpart."""
    if window <= 0 or not refs:
        return 0
    t_end = parse_reference_number(str(refs[window - 1]["t"]))
    # Count engine events with t <= t_end beyond the paired window length.
    in_window = 0
    for event in eng:
        et = Fraction(*float(event["t"]).as_integer_ratio()) if "t_hex" not in event else Fraction(
            *float.fromhex(str(event["t_hex"])).as_integer_ratio()
        )
        if et <= t_end + DELTA_ORDER:
            in_window += 1
        else:
            break
    return max(0, in_window - window)


def compare_one(run_bin: str, scenario_id: str, window: int) -> dict[str, Any]:
    fixture = load_fixture(scenario_id)
    refs = fixture["reference_events"]
    with tempfile.TemporaryDirectory(prefix="t20_cmp_") as tmp:
        out_path = os.path.join(tmp, "events.jsonl")
        # Generous cap so settle Zeno can complete; window comparison uses `window`.
        max_events = max(2000, window * 50)
        proc = subprocess.run(
            [
                run_bin,
                "--scenario",
                os.path.join(RETIRED_DIR, scenario_id + ".json"),
                "--out",
                out_path,
                "--max-events",
                str(max_events),
            ],
            cwd=REPO_ROOT,
            capture_output=True,
            text=True,
            check=False,
        )
        if proc.returncode != 0:
            return {
                "scenario_id": scenario_id,
                "error": f"run_scenario failed rc={proc.returncode}: {proc.stderr.strip()}",
            }
        eng = read_engine_events(out_path)

    ok, worst_dt, worst_ds, _rules = compare_reference_agreement(refs, eng, window)
    identity_mismatches = count_identity_mismatches(refs, eng, window)
    extras = extra_in_window_events(refs, eng, window)

    result: dict[str, Any] = {
        "scenario_id": scenario_id,
        "window": window,
        "matched_positions": window if ok and identity_mismatches == 0 else "shortfall_or_mismatch",
        "worst_dt": worst_dt,
        "worst_ds": worst_ds,
        "identity_mismatches": identity_mismatches,
        "extra_in_window": extras,
        "pass": bool(
            ok
            and identity_mismatches == 0
            and extras == 0
            and worst_dt is not None
            and worst_ds is not None
            and worst_dt <= 1e-9
            and worst_ds <= 1e-9
        ),
        "eng_total": len(eng),
        "ref_total": len(refs),
    }

    if scenario_id == "HOB-parabola-D4scene-1":
        center = center_ball_id(fixture)
        center_events = [e for e in eng if int(e.get("ball_id", -1)) == center]
        result["center_ball_id"] = center
        result["center_ball_event_count"] = len(center_events)
        sym_lines = []
        for event in center_events[:8]:
            sx = float(engine_contact_x(event))
            vx = engine_post_vx(event)
            vx_f = float(vx) if vx is not None else float("nan")
            sym_lines.append(
                f"center_event seq={event.get('seq')} x={sx!r} vx={vx_f!r} "
                f"x_exact_zero={sx == 0.0} vx_exact_zero={vx_f == 0.0}"
            )
        result["exact_symmetry_lines"] = sym_lines
        if len(center_events) != 8:
            result["pass"] = False

    return result


def format_line(result: dict[str, Any]) -> str:
    if "error" in result:
        return f"{result['scenario_id']}: ERROR {result['error']}"
    line = (
        f"{result['scenario_id']}: matched_positions={result['matched_positions']} "
        f"worst_|dt|={result['worst_dt']!r} worst_|ds|={result['worst_ds']!r} "
        f"identity_mismatches={result['identity_mismatches']} "
        f"extra_in_window={result['extra_in_window']} "
        f"pass={result['pass']} eng_total={result['eng_total']} ref_total={result['ref_total']}"
    )
    if "center_ball_event_count" in result:
        line += f" center_ball_count={result['center_ball_event_count']}"
    return line


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--scenario", action="append", default=[])
    args = parser.parse_args()
    run_bin = find_run_scenario()
    selected = SCENARIOS
    if args.scenario:
        wanted = set(args.scenario)
        selected = [(s, w) for s, w in SCENARIOS if s in wanted]
    all_pass = True
    for scenario_id, window in selected:
        result = compare_one(run_bin, scenario_id, window)
        print(format_line(result))
        if "exact_symmetry_lines" in result:
            for sym in result["exact_symmetry_lines"]:
                print("  " + sym)
        if not result.get("pass"):
            all_pass = False
    return 0 if all_pass else 1


if __name__ == "__main__":
    sys.exit(main())
