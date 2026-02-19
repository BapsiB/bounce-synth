#!/usr/bin/env python3
"""GATE-P1 P1-A checker and study executor (reference_agreement)."""
from __future__ import annotations

import argparse
import json
import os
import sys
from collections import defaultdict
from dataclasses import dataclass, field
from fractions import Fraction
from typing import Any

REPO_ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
sys.path.insert(0, os.path.join(REPO_ROOT, "tools", "gaterunner"))

import gaterunner  # noqa: E402
from ref_parse import (  # noqa: E402
    TOL_S as EXACT_TOL_S,
    TOL_T as EXACT_TOL_T,
    compare_event_deltas,
    derive_confirmatory_window,
    engine_event_fraction,
    is_quasi_cap_fixture,
    parse_reference_number,
)

HELDOUT_DIR = os.path.join(REPO_ROOT, "data", "scenarios", "heldout")
EVENTS_DIR = os.path.join(REPO_ROOT, "tools", "gaterunner", "events")
MANIFESTS_DIR = os.path.join(REPO_ROOT, "tools", "gaterunner", "manifests")
QUASI_WINDOW = 12
EXPLORATORY_END = 25
D4_SCENE_SCENARIO = "HOB-parabola-D4scene-1"
DELTA_ORDER = Fraction(1, 10**12)
ZERO_EVENT_GRAZING = frozenset({"HO-graze-parabola-1", "HOB-graze-parabola-1"})

QUASI_IDS = {
    "HOB-poly-quasichaotic-1",
    "HOB-poly-quasichaotic-2",
    "HOB-poly-quasichaotic-3",
    "HOB-poly-quasichaotic-4",
}


@dataclass
class ScenarioResult:
    scenario_id: str
    family: str
    regime: str
    tier: int
    window: int
    ref_count: int
    eng_count: int
    verdict_class: str
    rules_fired: list[str] = field(default_factory=list)
    worst_dt: float | None = None
    worst_ds: float | None = None
    pass_primary: bool = False
    notes: str = ""


def load_json(path: str) -> Any:
    with open(path, encoding="utf-8") as handle:
        return json.load(handle)


def parse_family_regime(scenario_id: str, fixture: dict[str, Any]) -> tuple[str, str]:
    if "quasichaotic" in scenario_id:
        regime = "quasi-chaotic"
    elif "periodic" in scenario_id:
        regime = "periodic"
    elif "graze" in scenario_id:
        regime = "grazing"
    elif "settle" in scenario_id or "double-root" in scenario_id:
        regime = "settle/transient"
    else:
        regime = "other"
    family = fixture.get("family", "unknown")
    if scenario_id.startswith(("HO-flat", "HOB-flat")):
        curve_family = "flat"
    elif scenario_id.startswith(("HO-parabola", "HOB-parabola", "HO-graze-parabola", "HOB-graze-parabola")):
        curve_family = "parabola"
    elif scenario_id.startswith(("HO-poly", "HOB-poly")):
        curve_family = "deg3-6"
    elif scenario_id.startswith(("HO-bezier", "HOB-bezier")):
        curve_family = "bezier"
    else:
        curve_family = family
    return curve_family, regime


def confirmatory_window(fixture: dict[str, Any], scenario_id: str) -> int:
    """Registered confirmatory window W — never shrinks to engine length."""
    return derive_confirmatory_window(fixture, scenario_id)


def reference_time_fraction(ref: dict[str, Any]) -> Fraction:
    return parse_reference_number(str(ref["t"]))


def check_fixture_admissibility(
    fixture: dict[str, Any],
    scenario_id: str,
) -> tuple[str | None, str]:
    """v1.7 G1 — return (verdict_class, rule) when inadmissible."""
    if scenario_id in ZERO_EVENT_GRAZING:
        return None, ""

    refs = fixture.get("reference_events", [])
    ref_len = len(refs)
    termination = fixture.get("reference_termination")
    if not termination:
        return "INADMISSIBLE_FIXTURE", "G1:missing_reference_termination"

    mode = termination["mode"]
    if mode in ("horizon", "cap"):
        n = int(termination["n_events"])
        if ref_len != n:
            return "INADMISSIBLE_FIXTURE", f"G1:reference_length_{ref_len}_!=_n_{n}"
    elif mode == "settle":
        if ref_len < 1:
            return "INADMISSIBLE_FIXTURE", "G1:settle_reference_empty"
    else:
        return "INADMISSIBLE_FIXTURE", f"G1:unknown_mode_{mode!r}"
    return None, ""


def build_tie_sets(refs: list[dict[str, Any]], window: int) -> list[list[int]]:
    if window <= 0:
        return []
    sets: list[list[int]] = []
    current = [0]
    for index in range(1, window):
        delta_t = abs(
            reference_time_fraction(refs[index]) - reference_time_fraction(refs[index - 1])
        )
        if delta_t < DELTA_ORDER:
            current.append(index)
        else:
            sets.append(current)
            current = [index]
    sets.append(current)
    return sets


def event_identity_matches(ref: dict[str, Any], event: dict[str, Any]) -> bool:
    return int(ref["ball_id"]) == int(event.get("ball_id", -1)) and int(ref["seq"]) == int(
        event.get("seq", -1)
    )


def compare_reference_agreement(
    refs: list[dict[str, Any]],
    eng: list[dict[str, Any]],
    window: int,
) -> tuple[bool, float | None, float | None, list[str]]:
    """Compare reference events to engine events (v1.7 G3 tie-set pairing)."""
    rules = ["reference_agreement", "G3_tie_set"]
    if len(refs) == 0 and len(eng) == 0:
        return True, 0.0, 0.0, rules

    if len(refs) < window or len(eng) < window:
        return False, None, None, rules + ["reference_agreement:shortfall"]

    tie_sets = build_tie_sets(refs, window)
    worst_dt = Fraction(0)
    worst_ds = Fraction(0)
    ok = True
    eng_idx = 0

    for set_num, ref_indices in enumerate(tie_sets):
        chunk_size = len(ref_indices)
        if eng_idx + chunk_size > len(eng):
            ok = False
            break

        eng_slice = eng[eng_idx : eng_idx + chunk_size]
        eng_idx += chunk_size

        ref_ball_ids = sorted(int(refs[i]["ball_id"]) for i in ref_indices)
        eng_ball_ids = sorted(int(event.get("ball_id", -1)) for event in eng_slice)
        if ref_ball_ids != eng_ball_ids:
            ok = False

        for ref_index in ref_indices:
            ref = refs[ref_index]
            ball_id = int(ref["ball_id"])
            matches = [
                event for event in eng_slice if int(event.get("ball_id", -1)) == ball_id
            ]
            if len(matches) != 1:
                ok = False
                continue
            dt, ds = compare_event_deltas(ref, matches[0])
            worst_dt = max(worst_dt, dt)
            worst_ds = max(worst_ds, ds)
            if dt > EXACT_TOL_T or ds > EXACT_TOL_S:
                ok = False

        if set_num + 1 < len(tie_sets):
            next_indices = tie_sets[set_num + 1]
            ref_last = refs[ref_indices[-1]]
            ref_first = refs[next_indices[0]]
            if eng_idx >= len(eng):
                ok = False
            else:
                if not event_identity_matches(ref_last, eng_slice[-1]):
                    ok = False
                if not event_identity_matches(ref_first, eng[eng_idx]):
                    ok = False

    return ok, float(worst_dt), float(worst_ds), rules


def read_engine_events(path: str) -> list[dict[str, Any]]:
    events: list[dict[str, Any]] = []
    with open(path, encoding="utf-8") as handle:
        for lineno, line in enumerate(handle):
            line = line.strip()
            if not line:
                continue
            obj = json.loads(line)
            if lineno == 0 and obj.get("schema") == "bounce-events-v1":
                continue
            events.append(obj)
    return events


def engine_contact_x(event: dict[str, Any]) -> Fraction:
    contact = event.get("contact", {})
    if "x" in contact:
        return parse_reference_number(str(contact["x"]))
    return engine_event_fraction(event, "s", "s_hex")


def engine_post_vx(event: dict[str, Any]) -> Fraction | None:
    if "vx_hex" in event:
        value = float.fromhex(str(event["vx_hex"]))
        return Fraction(*value.as_integer_ratio())
    if "vx" in event:
        value = float(event["vx"])
        return Fraction(*value.as_integer_ratio())
    return None


def center_ball_id(fixture: dict[str, Any]) -> int | None:
    for ball in fixture.get("initial_state", []):
        x = parse_reference_number(str(ball["pos"]["x"]))
        vx = parse_reference_number(str(ball["vel"]["vx"]))
        if x == 0 and vx == 0:
            return int(ball["ball_id"])
    return None


def check_center_ball_symmetry(
    scenario_id: str,
    fixture: dict[str, Any],
    refs: list[dict[str, Any]],
    eng: list[dict[str, Any]],
    window: int,
) -> tuple[bool, str]:
    if scenario_id != D4_SCENE_SCENARIO:
        return True, ""

    center = center_ball_id(fixture)
    if center is None:
        return False, "no center ball with x=0 and vx=0 in initial_state"

    ref_window = refs[:window]
    center_ref_seqs = {
        int(ref["seq"])
        for ref in ref_window
        if int(ref["ball_id"]) == center
    }
    if not center_ref_seqs:
        return True, ""

    eng_by_seq = {
        int(ev.get("seq", -1)): ev
        for ev in eng
        if int(ev.get("ball_id", -1)) == center
    }

    for seq in sorted(center_ref_seqs):
        ev = eng_by_seq.get(seq)
        if ev is None:
            return False, f"center ball seq={seq} missing in engine stream"
        contact_x = engine_contact_x(ev)
        if contact_x != 0:
            return False, f"center ball seq={seq} contact.x={contact_x} != 0"
        vx = engine_post_vx(ev)
        if vx is None:
            return False, f"center ball seq={seq} missing vx/vx_hex (required for v1.5)"
        if vx != 0:
            return False, f"center ball seq={seq} vx={vx} != 0"

    return True, ""


def format_worst(value: float | None, rule: str) -> str:
    if value is None:
        return f"n/a ({rule})"
    return f"{value:.6e}"


def _event_label(event: dict[str, Any], source: str) -> str:
    if source == "reference":
        return f"(t={event['t']!r}, ball_id={event['ball_id']}, seq={event['seq']})"
    t_val = event.get("t", event.get("t_hex", "?"))
    return f"(t={t_val!r}, ball_id={event.get('ball_id')}, seq={event.get('seq')})"


def verbose_scenario(scenario_id: str) -> int:
    """Per-event G3 tie-set pairing listing over the confirmatory window."""
    fixture_path = os.path.join(HELDOUT_DIR, scenario_id + ".json")
    event_path = os.path.join(EVENTS_DIR, "P1-A", scenario_id + ".jsonl")
    fixture = load_json(fixture_path)
    refs = fixture.get("reference_events", [])
    eng = read_engine_events(event_path)
    window = confirmatory_window(fixture, scenario_id)
    ref_window = refs[:window]

    print(f"verbose-scenario: {scenario_id}")
    print(f"window={window} ref_total={len(refs)} eng_total={len(eng)}")
    print(
        f"{'pos':>4} {'ref':<48} {'eng':<48} {'match':<8}"
    )

    matched_eng: set[int] = set()
    eng_idx = 0
    tie_sets = build_tie_sets(refs, window)
    pos = 0

    for set_num, ref_indices in enumerate(tie_sets):
        chunk_size = len(ref_indices)
        eng_slice = eng[eng_idx : eng_idx + chunk_size] if eng_idx + chunk_size <= len(eng) else []
        for local_i, ref_index in enumerate(ref_indices):
            ref = refs[ref_index]
            ball_id = int(ref["ball_id"])
            eng_match = None
            eng_match_idx = None
            for j, event in enumerate(eng_slice):
                if int(event.get("ball_id", -1)) == ball_id:
                    eng_match = event
                    eng_match_idx = eng_idx + j
                    break
            if eng_match is not None and eng_match_idx is not None:
                matched_eng.add(eng_match_idx)
            identity_ok = (
                eng_match is not None
                and int(ref["ball_id"]) == int(eng_match.get("ball_id", -1))
                and int(ref["seq"]) == int(eng_match.get("seq", -1))
            )
            value_ok = False
            if eng_match is not None:
                dt, ds = compare_event_deltas(ref, eng_match)
                value_ok = dt <= EXACT_TOL_T and ds <= EXACT_TOL_S
            status = "match" if identity_ok and value_ok else "mismatch"
            eng_label = _event_label(eng_match, "engine") if eng_match else "(none)"
            print(
                f"{pos:4d} {_event_label(ref, 'reference'):<48} {eng_label:<48} {status:<8}"
            )
            pos += 1
        eng_idx += chunk_size

    first_orphan = None
    for idx in range(min(window, len(eng))):
        if idx not in matched_eng:
            first_orphan = eng[idx]
            print(
                "first_engine_event_without_reference_counterpart: "
                + _event_label(first_orphan, "engine")
            )
            break
    if first_orphan is None and len(eng) > window:
        first_orphan = eng[window]
        print(
            "first_engine_event_without_reference_counterpart: "
            + _event_label(first_orphan, "engine")
        )
    elif first_orphan is None:
        print("first_engine_event_without_reference_counterpart: (none in window)")
    return 0


def compare_scenario(scenario_id: str) -> tuple[ScenarioResult, dict[str, Any] | None]:
    fixture_path = os.path.join(HELDOUT_DIR, scenario_id + ".json")
    event_path = os.path.join(EVENTS_DIR, "P1-A", scenario_id + ".jsonl")
    fixture = load_json(fixture_path)
    family, regime = parse_family_regime(scenario_id, fixture)
    tier = int(fixture.get("provenance_tier", fixture.get("provenance", {}).get("tier", 0)))
    refs = fixture.get("reference_events", [])
    eng = read_engine_events(event_path) if os.path.isfile(event_path) else []

    if scenario_id in ZERO_EVENT_GRAZING:
        ok = len(refs) == 0 and len(eng) == 0
        return (
            ScenarioResult(
                scenario_id=scenario_id,
                family=family,
                regime=regime,
                tier=tier,
                window=0,
                ref_count=0,
                eng_count=len(eng),
                verdict_class="PASS" if ok else "FAIL",
                rules_fired=["zero_event_grazing"],
                worst_dt=0.0 if ok else None,
                worst_ds=0.0 if ok else None,
                pass_primary=ok,
                notes="empty-reference grazing fixture",
            ),
            None,
        )

    inadmissible_class, inadmissible_rule = check_fixture_admissibility(fixture, scenario_id)
    if inadmissible_class is not None:
        return (
            ScenarioResult(
                scenario_id=scenario_id,
                family=family,
                regime=regime,
                tier=tier,
                window=confirmatory_window(fixture, scenario_id),
                ref_count=len(refs),
                eng_count=len(eng),
                verdict_class=inadmissible_class,
                rules_fired=[inadmissible_rule],
                worst_dt=None,
                worst_ds=None,
                pass_primary=False,
                notes="fixture defect — engine comparison not performed",
            ),
            None,
        )

    window = confirmatory_window(fixture, scenario_id)
    ok, worst_dt, worst_ds, rules = compare_reference_agreement(refs, eng, window)
    rules_fired = list(rules)
    sym_ok, sym_note = check_center_ball_symmetry(scenario_id, fixture, refs, eng, window)
    if not sym_ok:
        ok = False
        rules_fired.append("D4_center_ball_symmetry")
    notes = sym_note

    exploratory = None
    if is_quasi_cap_fixture(fixture, scenario_id) or scenario_id in QUASI_IDS:
        exploratory = {"scenario_id": scenario_id, "rows": []}
        for i in range(QUASI_WINDOW, min(EXPLORATORY_END, len(refs), len(eng))):
            ref = refs[i]
            ev = eng[i]
            dt, ds = compare_event_deltas(ref, ev)
            exploratory["rows"].append(
                {
                    "event": i,
                    "abs_dt": float(dt),
                    "abs_ds": float(ds),
                }
            )

    return (
        ScenarioResult(
            scenario_id=scenario_id,
            family=family,
            regime=regime,
            tier=tier,
            window=window,
            ref_count=len(refs),
            eng_count=len(eng),
            verdict_class="PASS" if ok else "FAIL",
            rules_fired=rules_fired,
            worst_dt=worst_dt,
            worst_ds=worst_ds,
            pass_primary=ok,
            notes=notes,
        ),
        exploratory,
    )


def execute_study(study_path: str, manifest_out: str) -> int:
    study = load_json(study_path)
    study_id = study["study_id"]
    gate_id = study["gate_id"]
    engine = study.get("engine", "exact")
    engine_params = study.get("engine_params")
    scenario_ids = gaterunner.resolve_scenario_ids(study)
    per_horizon = study.get("per_scenario_max_events", {})
    default_max = gaterunner.horizon_to_max_events(study["horizon"])
    timing_runs = study.get("timing_runs", 1)
    binary = (
        gaterunner.DEFAULT_BASELINE_BINARY
        if engine == "baseline"
        else gaterunner.DEFAULT_BINARY
    )

    gaterunner.validate_split_lock()
    engine_commit, dirty = gaterunner.git_head_info()
    code, tracked_status, _ = gaterunner.run_command(
        ["git", "status", "--porcelain", "--untracked-files=no"]
    )
    tracked_dirty = code == 0 and bool(tracked_status.strip())
    if tracked_dirty:
        print("gaterunner-failed: tracked working tree dirty")
        return 1

    os.makedirs(os.path.join(EVENTS_DIR, study_id), exist_ok=True)
    scenario_records: list[dict[str, Any]] = []
    heldout_ids = gaterunner.list_heldout_scenario_ids()

    for scenario_id in scenario_ids:
        max_events = int(per_horizon.get(scenario_id, default_max))
        scen_path = gaterunner.scenario_path(scenario_id)
        scenario_sha = gaterunner.sha256_file(scen_path)
        out_path = os.path.join(EVENTS_DIR, study_id, scenario_id + ".jsonl")
        wall_times: list[float] = []
        exit_code = 0
        if scenario_id in heldout_ids:
            gaterunner.append_access_intent(
                scenario_id=scenario_id,
                gate_id=gate_id,
            )
        try:
            for _ in range(timing_runs):
                exit_code, elapsed = gaterunner.run_single_scenario(
                    binary=binary,
                    scenario_id=scenario_id,
                    out_path=out_path,
                    max_events=max_events,
                    engine=engine,
                    engine_params=engine_params,
                )
                wall_times.append(elapsed)
        except RuntimeError as exc:
            print(str(exc))
            return 1
        event_sha = gaterunner.sha256_file(out_path)
        scenario_records.append(
            {
                "scenario_id": scenario_id,
                "scenario_sha256": scenario_sha,
                "event_file_sha256": event_sha,
                "event_count": gaterunner.count_events(out_path),
                "exit_code": exit_code,
                "wall_times_seconds": wall_times,
                "wall_time_median_seconds": wall_times[-1],
            }
        )
        if scenario_id in heldout_ids:
            gaterunner.append_access_log(
                scenario_id=scenario_id,
                scenario_sha256=scenario_sha,
                study_id=study_id,
                gate_id=gate_id,
                engine_commit=engine_commit,
            )

    manifest = {
        "engine": engine,
        "engine_binary_sha256": gaterunner.sha256_file(binary),
        "engine_git_commit": engine_commit,
        "engine_git_dirty": tracked_dirty,
        "toolchain": gaterunner.collect_toolchain(),
        "fp_determinism_flags": gaterunner.read_fp_flags(),
        "runner_tool_sha256": gaterunner.sha256_file(gaterunner.RUNNER_VERSION_PATH),
        "study_spec": study,
        "scenarios": scenario_records,
    }
    gaterunner.write_json(manifest_out, manifest)
    print(f"gate-exec-ok study={study_id} manifest={manifest_out}")
    return 0


def family_counts(results: list[ScenarioResult]) -> dict[str, int]:
    counts: dict[str, int] = defaultdict(int)
    for row in results:
        counts[row.family] += 1
    return counts


def largest_family(families: dict[str, int]) -> str:
    return max(families, key=lambda k: families[k])


def print_report(manifest_path: str) -> int:
    manifest = load_json(manifest_path)
    if manifest.get("engine_git_dirty"):
        print("CHECK-FAILED: manifest engine_git_dirty=true")
        return 1

    results: list[ScenarioResult] = []
    exploratory_rows: list[dict[str, Any]] = []
    for entry in manifest["scenarios"]:
        row, exploratory = compare_scenario(entry["scenario_id"])
        results.append(row)
        if exploratory:
            exploratory_rows.append(exploratory)

    print("P1-A per-scenario verdict table (confirmatory window):")
    print(
        f"{'scenario_id':<28} {'verdict':<22} {'rules':<36} "
        f"{'worst_|dt|':>18} {'worst_|ds|':>18}"
    )
    inadmissible_ids: list[str] = []
    admissible_results: list[ScenarioResult] = []
    for row in sorted(results, key=lambda r: r.scenario_id):
        if row.verdict_class == "INADMISSIBLE_FIXTURE":
            inadmissible_ids.append(row.scenario_id)
        else:
            admissible_results.append(row)
        rules = ",".join(row.rules_fired)
        preclude = row.rules_fired[0] if row.verdict_class == "INADMISSIBLE_FIXTURE" else "comparison"
        dt_text = format_worst(row.worst_dt, preclude)
        ds_text = format_worst(row.worst_ds, preclude)
        print(
            f"{row.scenario_id:<28} {row.verdict_class:<22} {rules:<36} "
            f"{dt_text:>18} {ds_text:>18} {row.notes}"
        )

    print("\nPer-family distribution (worst |dt|, admissible scenarios only):")
    by_family: dict[str, list[float]] = defaultdict(list)
    by_regime: dict[str, list[float]] = defaultdict(list)
    for row in admissible_results:
        if row.worst_dt is not None:
            by_family[row.family].append(row.worst_dt)
            by_regime[row.regime].append(row.worst_dt)
    for key in sorted(by_family):
        vals = by_family[key]
        print(f"  {key}: n={len(vals)} max={max(vals):.6e} median={sorted(vals)[len(vals)//2]:.6e}")
    print("\nPer-regime distribution (worst |dt|, admissible scenarios only):")
    for key in sorted(by_regime):
        vals = by_regime[key]
        print(f"  {key}: n={len(vals)} max={max(vals):.6e} median={sorted(vals)[len(vals)//2]:.6e}")

    print("\nQuasi-chaotic exploratory events 13–25 (|dt|, |ds|):")
    for block in exploratory_rows:
        print(f"  {block['scenario_id']}:")
        for item in block["rows"]:
            print(
                f"    event {item['event']:>2}: |dt|={item['abs_dt']:.6e} |ds|={item['abs_ds']:.6e}"
            )

    families = family_counts(admissible_results)
    dom = largest_family(families) if families else "none"
    print(f"\nRed team — leave-one-family-out (exclude {dom}):")
    rt_results = [r for r in admissible_results if r.family != dom]
    rt_pass = all(r.pass_primary for r in rt_results)
    print(f"  scenarios={len(rt_results)} verdict={'PASS' if rt_pass else 'FAIL'}")

    print("\nRed team — Tier-1 fixtures only:")
    t1_results = [r for r in admissible_results if r.tier == 1]
    t1_pass = all(r.pass_primary for r in t1_results)
    print(f"  scenarios={len(t1_results)} verdict={'PASS' if t1_pass else 'FAIL'}")

    d4_row = next((r for r in results if r.scenario_id == D4_SCENE_SCENARIO), None)
    if d4_row is not None and d4_row.verdict_class != "INADMISSIBLE_FIXTURE":
        fixture = load_json(os.path.join(HELDOUT_DIR, D4_SCENE_SCENARIO + ".json"))
        refs = fixture.get("reference_events", [])
        eng = read_engine_events(os.path.join(EVENTS_DIR, "P1-A", D4_SCENE_SCENARIO + ".jsonl"))
        window = confirmatory_window(fixture, D4_SCENE_SCENARIO)
        sym_ok, sym_note = check_center_ball_symmetry(
            D4_SCENE_SCENARIO, fixture, refs, eng, window
        )
        print(
            f"\nD4-scene symmetry ({D4_SCENE_SCENARIO}): "
            f"{'PASS' if sym_ok else 'FAIL'}"
            + (f" — {sym_note}" if sym_note else "")
        )

    admissible_pass = all(r.pass_primary for r in admissible_results)
    corpus_pass = admissible_pass and not inadmissible_ids
    worst_dt_vals = [r.worst_dt for r in admissible_results if r.worst_dt is not None]
    worst_ds_vals = [r.worst_ds for r in admissible_results if r.worst_ds is not None]
    worst_dt = max(worst_dt_vals, default=0.0)
    worst_ds = max(worst_ds_vals, default=0.0)
    inadmissible_text = ", ".join(sorted(inadmissible_ids)) if inadmissible_ids else "none"
    print(f"\nP1-A CORPUS VERDICT: {'PASS' if corpus_pass else 'FAIL'}")
    print(f"  admissible scenarios: {len(admissible_results)}/{len(results)} PASS="
          f"{sum(1 for r in admissible_results if r.pass_primary)}")
    print(f"  INADMISSIBLE_FIXTURE list: {inadmissible_text}")
    print(f"  corpus worst |dt|={worst_dt:.6e}  corpus worst |ds|={worst_ds:.6e}")
    return 0 if corpus_pass else 1


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--execute", action="store_true")
    parser.add_argument("--check", action="store_true")
    parser.add_argument("--study", default=os.path.join(REPO_ROOT, "tools", "gaterunner", "studies", "P1-A.json"))
    parser.add_argument(
        "--manifest",
        default=os.path.join(MANIFESTS_DIR, "P1-A.json"),
    )
    parser.add_argument(
        "--verbose-scenario",
        metavar="SCENARIO_ID",
        help="per-event G3 pairing listing for one scenario (read-only)",
    )
    args = parser.parse_args()
    if args.verbose_scenario:
        return verbose_scenario(args.verbose_scenario)
    if args.execute:
        return execute_study(args.study, args.manifest)
    if args.check:
        return print_report(args.manifest)
    parser.error("specify --execute and/or --check")
    return 1


if __name__ == "__main__":
    sys.exit(main())
