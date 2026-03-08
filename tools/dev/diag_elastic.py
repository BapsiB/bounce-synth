#!/usr/bin/env python3
"""DIAG-ELASTIC read-only investigation (PACKET 97).

Classifies R-1 (flat-periodic 3.41e-8) and R-2 (parabola-periodic 22/200).
Independent recomputation via refsim/CAS; engine on body-only temp JSON only.
"""
from __future__ import annotations

import json
import os
import subprocess
import sys
import tempfile
from fractions import Fraction
from typing import Any

import mpmath as mp

REPO_ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
HELDOUT = os.path.join(REPO_ROOT, "data", "scenarios", "heldout")
sys.path.insert(0, os.path.join(REPO_ROOT, "tools", "refsim"))
sys.path.insert(0, os.path.join(REPO_ROOT, "tools", "gaterunner"))

import tier2_refsim as t2  # noqa: E402
from check_p1a import read_engine_events  # noqa: E402

WORKING_DPS = 55
HORIZON = 200
FLAT_ID = "HOB2-flat-periodic-1"
PARA_ID = "HOB2-parabola-periodic-1"


def find_run_scenario() -> str:
    for path in (
        os.path.join(REPO_ROOT, "build", "default", "bounce-run-scenario"),
        os.path.join(REPO_ROOT, "build", "bounce-run-scenario"),
    ):
        if os.path.isfile(path) and os.access(path, os.X_OK):
            return path
    raise FileNotFoundError("bounce-run-scenario not found")


def load_fixture(scenario_id: str) -> dict[str, Any]:
    with open(os.path.join(HELDOUT, scenario_id + ".json"), encoding="utf-8") as handle:
        return json.load(handle)


def write_body_only(fixture: dict[str, Any], tmp_dir: str) -> str:
    body = dict(fixture)
    body["reference_events"] = []
    path = os.path.join(tmp_dir, fixture["scenario_id"] + ".body.json")
    with open(path, "w", encoding="utf-8") as handle:
        json.dump(body, handle)
    return path


def run_engine(fixture: dict[str, Any], max_events: int) -> list[dict[str, Any]]:
    run_bin = find_run_scenario()
    with tempfile.TemporaryDirectory(prefix="diag_elastic_") as tmp:
        body_path = write_body_only(fixture, tmp)
        out_path = os.path.join(tmp, "events.jsonl")
        proc = subprocess.run(
            [
                run_bin,
                "--scenario",
                body_path,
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
            raise RuntimeError(
                f"bounce-run-scenario failed rc={proc.returncode}: {proc.stderr.strip()}"
            )
        return read_engine_events(out_path)


def recompute_independent(fixture: dict[str, Any], n_events: int) -> list[tuple[mp.mpf, mp.mpf, mp.mpf]]:
    ball = fixture["initial_state"][0]
    curve = fixture["curve"]
    g = fixture["physics"]["gravity"]
    e = ball["restitution"]
    x0, y0 = ball["pos"]["x"], ball["pos"]["y"]
    vx, vy = ball["vel"]["vx"], ball["vel"]["vy"]
    mp.mp.dps = WORKING_DPS
    return t2.simulate(curve["coeffs"], x0, y0, vx, vy, g, e, n_events)


def frac_from_engine(event: dict[str, Any], key: str) -> Fraction:
    return Fraction(str(event[key]))


def frac_from_mp(val: mp.mpf) -> Fraction:
    return Fraction(mp.nstr(val, 55))


def worst_deltas(
    ref_events: list[tuple[mp.mpf, mp.mpf, mp.mpf]],
    eng_events: list[dict[str, Any]],
    lo: int,
    hi: int,
) -> dict[str, Any]:
    """Compare events [lo, hi) zero-based; returns worst |dt| and |ds|."""
    worst_dt = Fraction(0)
    worst_ds = Fraction(0)
    worst_dt_idx = None
    worst_ds_idx = None
    first_bad_idx = None
    for i in range(lo, min(hi, len(ref_events), len(eng_events))):
        rt, rx, _ry = ref_events[i]
        eng = eng_events[i]
        et = frac_from_engine(eng, "t")
        es = frac_from_engine(eng, "s")
        rt_f = frac_from_mp(rt)
        rx_f = frac_from_mp(rx)
        dt = abs(et - rt_f)
        ds = abs(es - rx_f)
        if dt > worst_dt:
            worst_dt = dt
            worst_dt_idx = i
        if ds > worst_ds:
            worst_ds = ds
            worst_ds_idx = i
        if first_bad_idx is None and (dt > Fraction(1, 10**9) or ds > Fraction(1, 10**9)):
            first_bad_idx = i
    return {
        "worst_dt": float(worst_dt),
        "worst_ds": float(worst_ds),
        "worst_dt_idx": worst_dt_idx,
        "worst_ds_idx": worst_ds_idx,
        "first_bad_idx": first_bad_idx,
        "count": min(hi, len(ref_events), len(eng_events)) - lo,
    }


def format_event_line(eng: dict[str, Any]) -> str:
    return (
        f"t={eng['t']} ball_id={eng.get('ball_id')} seq={eng.get('seq')} "
        f"s={eng.get('s')} vx={eng.get('vx')}"
    )


def infer_stop_reason(fixture: dict[str, Any], eng_events: list[dict[str, Any]]) -> dict[str, Any]:
    """Infer engine stop branch from post-stop state vs domain (read-only, no src edits)."""
    domain = [float(x) for x in fixture["curve"]["domain"]]
    domain_min, domain_max = domain
    last = eng_events[-1]
    vx = float(last.get("vx", 0))
    x = float(last.get("s", 0))
    # Engine uses domain_max as x bound for vx>0 (calibration_loader.cpp run_calibration_scenario).
    x_bound = domain_max if vx > 0 else domain_min
    outside = x > domain_max or x < domain_min
    heading_out = (vx > 0 and x >= domain_max) or (vx < 0 and x <= domain_min)
    return {
        "domain_min": domain_min,
        "domain_max": domain_max,
        "last_x": x,
        "last_vx": vx,
        "x_bound_used": x_bound,
        "last_inside_domain": not outside,
        "heading_out_of_domain": heading_out,
        "inferred_branch": (
            "ROOT_ISOLATION_MISS"
            if not heading_out and not outside
            else "DOMAIN_EXIT_OR_BOUND"
        ),
        "source_note": (
            "collision_sim.cpp: !step.found → ball.settled; "
            "vca.cpp step_ball_next_collision_x: !bracket.found when search_hi<=search_lo "
            "or vca_isolate_* fails within [x_min, x_max]"
        ),
    }


def r1_harness_cap_note() -> str:
    return (
        "kMaxScenarioRefEvents = 64 (calibration_loader.hpp:15). "
        "parse_reference_events() returns false when out.ref_event_count >= 64 "
        "(calibration_loader.cpp:628-629), so load_calibration_scenario cannot load "
        "200-event references. compare_elastic.py bypasses this by json.load of the full "
        "fixture reference_events array; engine runs body-only temp JSON."
    )


def main() -> int:
    print("=== R-1a: kMaxScenarioRefEvents + truncation path ===")
    print(r1_harness_cap_note())

    flat = load_fixture(FLAT_ID)
    print(f"\n=== R-1b/c/d: {FLAT_ID} independent recompute + engine ===")
    flat_ref = recompute_independent(flat, HORIZON)
    print(f"independent_recompute_events={len(flat_ref)} dps={WORKING_DPS}")
    flat_eng = run_engine(flat, HORIZON)
    print(f"engine_events={len(flat_eng)}")

    all200 = worst_deltas(flat_ref, flat_eng, 0, HORIZON)
    first64 = worst_deltas(flat_ref, flat_eng, 0, 64)
    past64 = worst_deltas(flat_ref, flat_eng, 64, HORIZON)

    print(f"worst_|dt| all-200: {all200['worst_dt']:.6e} at seq {all200['worst_dt_idx']}")
    print(f"worst_|ds| all-200: {all200['worst_ds']:.6e} at seq {all200['worst_ds_idx']}")
    print(f"worst_|dt| events 1-64 (seq 0-63): {first64['worst_dt']:.6e} at seq {first64['worst_dt_idx']}")
    print(f"worst_|ds| events 1-64 (seq 0-63): {first64['worst_ds']:.6e} at seq {first64['worst_ds_idx']}")
    print(f"worst_|dt| events 65-200 (seq 64-199): {past64['worst_dt']:.6e} at seq {past64['worst_dt_idx']}")
    print(f"worst_|ds| events 65-200 (seq 64-199): {past64['worst_ds']:.6e} at seq {past64['worst_ds_idx']}")

    if first64["worst_dt"] > 1e-12 or first64["worst_ds"] > 1e-12:
        idx = first64["first_bad_idx"] or first64["worst_dt_idx"]
        if idx is not None:
            rt, rx, _ = flat_ref[idx]
            eng = flat_eng[idx]
            print(
                f"first diverging within 1-64: seq={idx} "
                f"indep_t={mp.nstr(rt,20)} eng_t={eng['t']} "
                f"indep_x={mp.nstr(rx,20)} eng_s={eng['s']}"
            )
        print("R-1 VERDICT: ENGINE or REFERENCE defect (divergence within events 1-64)")
    elif past64["worst_dt"] > 1e-12 and first64["worst_dt"] <= 1e-12:
        print("R-1 VERDICT: gap only past event 64 — HARNESS-CAP ARTIFACT for capped-load paths")
    else:
        print("R-1 VERDICT: engine matches independent recomputation at ≤1e-12 — stored-ref or harness mismatch")

    # Also compare stored reference vs independent for discrimination
    stored = flat["reference_events"]
    stored_worst_dt = 0.0
    stored_worst_idx = None
    for i in range(min(len(stored), len(flat_ref))):
        dt = abs(
            float(Fraction(str(stored[i]["t"])))
            - float(frac_from_mp(flat_ref[i][0]))
        )
        if dt > stored_worst_dt:
            stored_worst_dt = dt
            stored_worst_idx = i
    print(
        f"stored_ref vs independent worst_|dt|={stored_worst_dt:.6e} at seq {stored_worst_idx}"
    )

    eng_vs_stored_worst = 0.0
    eng_vs_stored_idx = None
    for i in range(min(len(stored), len(flat_eng))):
        dt = abs(
            float(Fraction(str(stored[i]["t"])))
            - float(frac_from_engine(flat_eng[i], "t"))
        )
        if dt > eng_vs_stored_worst:
            eng_vs_stored_worst = dt
            eng_vs_stored_idx = i
    print(
        f"engine vs stored_ref worst_|dt|={eng_vs_stored_worst:.6e} at seq {eng_vs_stored_idx} "
        "(compare_elastic harness path)"
    )

    print(f"\n=== R-2a: {PARA_ID} engine last-3 + stop reason ===")
    para = load_fixture(PARA_ID)
    para_eng = run_engine(para, HORIZON)
    print(f"engine_events={len(para_eng)}/{HORIZON}")
    for ev in para_eng[-3:]:
        print(format_event_line(ev))
    stop = infer_stop_reason(para, para_eng)
    print(f"stop_inference: {json.dumps(stop, indent=2)}")

    print(f"\n=== R-2b: {PARA_ID} independent recompute events 20-25 ===")
    para_ref = recompute_independent(para, 30)
    print(f"independent_total_events={len(para_ref)}")
    for i in range(20, min(26, len(para_ref))):
        t, x, y = para_ref[i]
        print(f"seq={i} t={mp.nstr(t,20)} x={mp.nstr(x,20)} y={mp.nstr(y,20)}")
    has_successor = len(para_ref) > 22
    print(f"event_22_has_successor_in_recompute={has_successor}")
    if has_successor:
        t22, x22, y22 = para_ref[22]
        print(f"recompute seq=22: t={mp.nstr(t22,20)} x={mp.nstr(x22,20)} y={mp.nstr(y22,20)}")
    if len(para_eng) == 22:
        print(
            "engine stopped after emitting seq=21 (22 events); "
            "independent recomputation continues — NOT settle (e=1, should_settle_after_bounce gated)"
        )

    print("\n=== R-2 classification ===")
    if has_successor:
        if stop["heading_out_of_domain"] or stop["last_x"] > stop["domain_max"] or stop["last_x"] < stop["domain_min"]:
            print("R-2 CLASS: DOMAIN_EXIT (ball/orbit leaves declared domain — fixture G2/confinement)")
        else:
            print("R-2 CLASS: ROOT_ISOLATION_MISS (successor exists in refsim; engine !step.found)")
    else:
        print("R-2 CLASS: OTHER (independent recompute also stops before 23)")

    print("\n=== SYNTHESIS ===")
    print("| residual | classification | owner | next action |")
    r1_class = (
        "engine"
        if first64["worst_dt"] > 1e-12
        else ("harness-cap artifact" if past64["worst_dt"] > 1e-12 else "reference/harness")
    )
    r1_owner = {"engine": "engine", "harness-cap artifact": "harness", "reference/harness": "harness"}[r1_class]
    r2_class = (
        "domain-exit-oracle"
        if has_successor and (stop["heading_out_of_domain"] or not stop["last_inside_domain"])
        else "root-isolation-engine"
        if has_successor
        else "other"
    )
    r2_owner = {
        "domain-exit-oracle": "fixture",
        "root-isolation-engine": "engine",
        "other": "TBD",
    }[r2_class]
    print(f"| R-1 | {r1_class} | {r1_owner} | scoped fix per class |")
    print(f"| R-2 | {r2_class} | {r2_owner} | scoped fix per class |")

    return 0


if __name__ == "__main__":
    sys.exit(main())
