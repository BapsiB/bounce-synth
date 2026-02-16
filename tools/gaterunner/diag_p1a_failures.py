#!/usr/bin/env python3
"""Read-only P1-A failure taxonomy diagnostic (DIAG-P1A-F).

Reads fixture bodies, reference streams, and committed engine streams for the
registered FAIL set only. Refuses any scenario_id outside that closed set.
"""
from __future__ import annotations

import json
import os
import sys
from collections import Counter
from fractions import Fraction
from typing import Any

REPO_ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
sys.path.insert(0, os.path.join(REPO_ROOT, "tools", "gaterunner"))

from check_p1a import (  # noqa: E402
    D4_SCENE_SCENARIO,
    HELDOUT_DIR,
    EVENTS_DIR,
    check_center_ball_symmetry,
    compare_reference_agreement,
    confirmatory_window,
    read_engine_events,
)
from ref_parse import TOL_S, TOL_T, compare_event_deltas, parse_reference_number  # noqa: E402

FAIL_SET = frozenset(
    {
        "HOB-bezier-periodic-1",
        "HOB-bezier-periodic-2",
        "HOB-flat-periodic-1",
        "HOB-flat-periodic-2",
        "HOB-flat-periodic-3",
        "HOB-parabola-periodic-1",
        "HOB-parabola-periodic-2",
        "HOB-poly-periodic-1",
        "HOB-poly-periodic-2",
        "HOB-parabola-settle-3",
        "HOB-parabola-settle-4",
        "HOB-parabola-D4scene-1",
    }
)

VALUE_TOL = Fraction(1, 10**9)


def load_json(path: str) -> Any:
    with open(path, encoding="utf-8") as handle:
        return json.load(handle)


def per_ball_counts(events: list[dict[str, Any]]) -> dict[int, int]:
    counts: Counter[int] = Counter()
    for event in events:
        counts[int(event["ball_id"])] += 1
    return dict(sorted(counts.items()))


def event_identity(event: dict[str, Any], source: str) -> tuple[Any, Any, Any]:
    t = event.get("t") if source == "reference" else event.get("t", event.get("t_hex"))
    return (t, int(event["ball_id"]), int(event["seq"]))


def diagnose_rules(
    scenario_id: str,
    fixture: dict[str, Any],
    refs: list[dict[str, Any]],
    eng: list[dict[str, Any]],
    window: int,
) -> list[str]:
    rules: list[str] = []
    if len(refs) < window:
        rules.append(f"reference_agreement:len(refs)={len(refs)} < window={window}")
    if len(eng) < window:
        rules.append(f"reference_agreement:len(eng)={len(eng)} < window={window}")
    if len(refs) >= window and len(eng) >= window:
        for i in range(window):
            ref = refs[i]
            ev = eng[i]
            if int(ref["ball_id"]) != int(ev.get("ball_id", -1)):
                rules.append(f"reference_agreement:ball_id_mismatch@index={i}")
                break
            if int(ref["seq"]) != int(ev.get("seq", -1)):
                rules.append(f"reference_agreement:seq_mismatch@index={i}")
                break
        ok, worst_dt, worst_ds = compare_reference_agreement(refs, eng, window)
        if worst_dt > float(TOL_T) or worst_ds > float(TOL_S):
            rules.append(
                f"reference_agreement:value_tolerance@worst_|dt|={worst_dt:.6e},"
                f"worst_|ds|={worst_ds:.6e}"
            )
        if not ok and not rules:
            rules.append("reference_agreement:primary_fail")
    if scenario_id == D4_SCENE_SCENARIO:
        sym_ok, sym_note = check_center_ball_symmetry(scenario_id, fixture, refs, eng, window)
        if not sym_ok:
            rules.append(f"center_ball_symmetry:{sym_note}")
    return rules


def first_identity_mismatch(
    refs: list[dict[str, Any]], eng: list[dict[str, Any]], limit: int
) -> str | None:
    for i in range(min(limit, len(refs), len(eng))):
        ref = refs[i]
        ev = eng[i]
        ref_id = (int(ref["ball_id"]), int(ref["seq"]))
        eng_id = (int(ev.get("ball_id", -1)), int(ev.get("seq", -1)))
        if ref_id != eng_id:
            return (
                f"index={i} reference (t={ref['t']!r}, ball_id={ref['ball_id']}, seq={ref['seq']}) "
                f"vs engine (t={ev.get('t', ev.get('t_hex'))!r}, ball_id={ev.get('ball_id')}, "
                f"seq={ev.get('seq')})"
            )
    if len(refs) != len(eng):
        shorter = min(len(refs), len(eng))
        if shorter < max(len(refs), len(eng)):
            return f"stream_length_mismatch: ref={len(refs)} eng={len(eng)} (no paired mismatch before shorter end)"
    return None


def first_value_mismatch(
    refs: list[dict[str, Any]], eng: list[dict[str, Any]], limit: int
) -> str | None:
    for i in range(min(limit, len(refs), len(eng))):
        ref = refs[i]
        ev = eng[i]
        dt, ds = compare_event_deltas(ref, ev)
        if dt > VALUE_TOL or ds > VALUE_TOL:
            rt = ref["t"]
            et = ev.get("t", ev.get("t_hex"))
            return (
                f"index={i} |dt|={float(dt):.6e} |ds|={float(ds):.6e} "
                f"ref_t={rt!r} eng_t={et!r}"
            )
    return None


def center_ball_events(events: list[dict[str, Any]], center: int, n: int = 3) -> list[dict[str, Any]]:
    center_events = [ev for ev in events if int(ev["ball_id"]) == center]
    return center_events[-n:]


def diagnose_scenario(scenario_id: str) -> None:
    if scenario_id not in FAIL_SET:
        raise ValueError(f"refused scenario_id outside FAIL set: {scenario_id!r}")

    fixture_path = os.path.join(HELDOUT_DIR, scenario_id + ".json")
    event_path = os.path.join(EVENTS_DIR, "P1-A", scenario_id + ".jsonl")
    fixture = load_json(fixture_path)
    refs = fixture.get("reference_events", [])
    eng = read_engine_events(event_path)
    window = confirmatory_window(fixture, scenario_id)
    ball_count = len(fixture.get("initial_state", []))
    termination = fixture.get("reference_termination")

    print(f"=== {scenario_id} ===")
    print(f"counts: ref_total={len(refs)} ref_per_ball={per_ball_counts(refs)}")
    print(f"counts: eng_total={len(eng)} eng_per_ball={per_ball_counts(eng)}")
    print(f"checker_rules: {diagnose_rules(scenario_id, fixture, refs, eng, window)}")
    ident = first_identity_mismatch(refs, eng, window)
    print(f"first_identity_mismatch: {ident if ident else 'none'}")
    val = first_value_mismatch(refs, eng, window)
    print(f"first_value_mismatch_gt_1e-9: {val if val else 'none'}")

    if scenario_id == D4_SCENE_SCENARIO:
        center = None
        for ball in fixture.get("initial_state", []):
            x = parse_reference_number(str(ball["pos"]["x"]))
            vx = parse_reference_number(str(ball["vel"]["vx"]))
            if x == 0 and vx == 0:
                center = int(ball["ball_id"])
                break
        if center is not None:
            print(f"d4scene_eng_per_ball={per_ball_counts(eng)}")
            print(f"d4scene_ref_last3_center={center_ball_events(refs, center)}")
            print(f"d4scene_eng_last3_center={center_ball_events(eng, center)}")
        else:
            print("d4scene_center_ball: not found")
        print(f"d4scene_reference_termination={json.dumps(termination, sort_keys=True)}")

    print(f"reference_termination={json.dumps(termination, sort_keys=True)} ball_count={ball_count}")
    print()


def main(argv: list[str] | None = None) -> int:
    args = argv if argv is not None else sys.argv[1:]
    if not args:
        targets = sorted(FAIL_SET)
    else:
        for scenario_id in args:
            if scenario_id not in FAIL_SET:
                print(f"diag_p1a_failures: refused scenario_id outside FAIL set: {scenario_id}", file=sys.stderr)
                return 1
        targets = args

    for scenario_id in targets:
        diagnose_scenario(scenario_id)
    return 0


if __name__ == "__main__":
    sys.exit(main())
