#!/usr/bin/env python3
"""DIAG-ORACLE L-26 body↔reference consistency audit (PACKET 92).

Read-only recomputation via refsim/CAS from each fixture body's OWN ICs.
Never invokes the C++ engine on heldout paths; never writes fixtures/locks.
"""
from __future__ import annotations

import json
import os
import sys
from collections import Counter
from typing import Any

import mpmath as mp

REPO_ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
sys.path.insert(0, os.path.join(REPO_ROOT, "tools", "refsim"))
sys.path.insert(0, os.path.join(REPO_ROOT, "tools", "scenarios"))
sys.path.insert(0, os.path.join(REPO_ROOT, "tools", "gaterunner"))

import mint_tier1_heldout as t1  # noqa: E402
import tier2_refsim as t2  # noqa: E402
from check_p1a import read_engine_events  # noqa: E402

HELDOUT = os.path.join(REPO_ROOT, "data", "scenarios", "heldout")
RETIRED = os.path.join(REPO_ROOT, "data", "scenarios", "heldout_retired_b1")
MANIFEST = os.path.join(HELDOUT, "MANIFEST.json")
TOL = mp.mpf("1e-9")
WORKING_DPS = 55


def load_json(path: str) -> dict[str, Any]:
    with open(path, encoding="utf-8") as handle:
        return json.load(handle)


def simulate_ball_events(fixture: dict[str, Any], ball: dict[str, Any], n_events: int):
    curve = fixture["curve"]
    g = fixture["physics"]["gravity"]
    e = ball["restitution"]
    x0, y0 = ball["pos"]["x"], ball["pos"]["y"]
    vx, vy = ball["vel"]["vx"], ball["vel"]["vy"]
    family = curve["family"]
    if family == "polynomial":
        return t2.simulate(curve["coeffs"], x0, y0, vx, vy, g, e, n_events)
    if family == "piecewise-bezier":
        return t2.simulate_piecewise_bezier(
            curve["segments"], x0, y0, vx, vy, g, e, n_events
        )
    raise ValueError(f"unsupported curve family {family}")


def recompute_merged_stream(fixture: dict[str, Any], n_per_ball: int):
    """Independent per-ball refsim + TB-1 merge (non-interacting balls ≡ concurrent)."""
    per_ball = []
    for ball in fixture["initial_state"]:
        evs = simulate_ball_events(fixture, ball, n_per_ball)
        bid = int(ball["ball_id"])
        per_ball.append([(t, x, y, bid) for t, x, y in evs])
    merged = []
    for ball_events in per_ball:
        merged.extend(ball_events)
    merged.sort(key=lambda item: (item[0], item[3]))
    return merged, per_ball


def delta_t(a: mp.mpf, b: mp.mpf) -> mp.mpf:
    return abs(a - b)


def audit_fixture(fixture: dict[str, Any]) -> dict[str, Any]:
    sid = fixture["scenario_id"]
    refs = fixture["reference_events"]
    term = fixture.get("reference_termination", {})
    is_periodic = term.get("mode") == "horizon"
    # First-event audit needs 1 contact/ball; periodic mid-stream needs index 100.
    n_balls = len(fixture["initial_state"])
    if is_periodic:
        # Worst case all 101 early merged events come from one ball.
        n_need = 101
    elif len(refs) == 0:
        n_need = 2  # confirm still empty / graze
    else:
        n_need = 1
    if n_balls > 1 and not is_periodic:
        n_need = max(n_need, 1)
    merged, _per = recompute_merged_stream(fixture, n_need)

    row: dict[str, Any] = {
        "scenario_id": sid,
        "n_ref": len(refs),
        "n_recomputed": len(merged),
        "is_periodic": is_periodic,
    }

    if len(refs) == 0:
        row["first_delta"] = mp.mpf(0) if len(merged) == 0 else mp.mpf("nan")
        row["first_verdict"] = (
            "CONSISTENT" if len(merged) == 0 else "MISMATCH"
        )
        row["idx100_delta"] = None
        row["idx100_verdict"] = None
        row["verdict"] = row["first_verdict"]
        return row

    if len(merged) == 0:
        row["first_delta"] = mp.mpf("nan")
        row["first_verdict"] = "MISMATCH"
        row["idx100_delta"] = None
        row["idx100_verdict"] = None
        row["verdict"] = "MISMATCH"
        return row

    rt = mp.mpf(refs[0]["t"])
    rb = int(refs[0]["ball_id"])
    ct, _cx, _cy, cb = merged[0]
    d0 = delta_t(ct, rt)
    ball_ok = cb == rb
    first_ok = d0 <= TOL and ball_ok
    row["first_delta"] = d0
    row["first_ball_match"] = ball_ok
    row["first_verdict"] = "CONSISTENT" if first_ok else "MISMATCH"
    row["first_recomputed_t"] = ct
    row["first_stored_t"] = rt

    if is_periodic:
        if len(refs) > 100 and len(merged) > 100:
            rt100 = mp.mpf(refs[100]["t"])
            rb100 = int(refs[100]["ball_id"])
            ct100, _, _, cb100 = merged[100]
            d100 = delta_t(ct100, rt100)
            ok100 = d100 <= TOL and cb100 == rb100
            row["idx100_delta"] = d100
            row["idx100_verdict"] = "CONSISTENT" if ok100 else "MISMATCH"
        else:
            row["idx100_delta"] = mp.mpf("nan")
            row["idx100_verdict"] = "MISMATCH"
        row["verdict"] = (
            "CONSISTENT"
            if row["first_verdict"] == "CONSISTENT"
            and row["idx100_verdict"] == "CONSISTENT"
            else "MISMATCH"
        )
    else:
        row["idx100_delta"] = None
        row["idx100_verdict"] = None
        row["verdict"] = row["first_verdict"]
    return row


def fmt_delta(d) -> str:
    if d is None:
        return "n/a"
    if d != d:  # nan
        return "nan"
    return mp.nstr(d, 12)


def claim_iii_fixture(sid: str) -> dict[str, Any]:
    path = os.path.join(RETIRED, sid + ".json")
    fixture = load_json(path)
    ball = fixture["initial_state"][0]
    coeffs = fixture["curve"]["coeffs"]
    g = fixture["physics"]["gravity"]
    body_ics = {
        "x0": ball["pos"]["x"],
        "y0": ball["pos"]["y"],
        "vx": ball["vel"]["vx"],
        "vy": ball["vel"]["vy"],
        "g": g,
        "e": ball["restitution"],
        "coeffs": coeffs,
    }
    mp.mp.dps = WORKING_DPS
    body_evs = t2.simulate(
        coeffs,
        ball["pos"]["x"],
        ball["pos"]["y"],
        ball["vel"]["vx"],
        ball["vel"]["vy"],
        g,
        ball["restitution"],
        3,
    )
    bowl_evs, _check, _regen = t1.parabola_bowl_periodic(coeffs[2], 6)
    bowl_ics = {
        "x0": "0.1",
        "y0": mp.nstr(mp.mpf(coeffs[2]) * mp.mpf("0.1") ** 2, 50),
        "vx": "0.5",
        "vy": "0.5",
        "g": "10",
        "note": "hardcoded inside parabola_bowl_periodic (mint_tier1_heldout.py)",
    }
    refs = fixture["reference_events"][:3]
    body_ts = [mp.nstr(t, 35) for t, _, _ in body_evs]
    bowl_ts = [mp.nstr(t, 35) for t, _, _ in bowl_evs[:3]]
    stored_ts = [r["t"] for r in refs]
    d_body = abs(body_evs[0][0] - mp.mpf(refs[0]["t"]))
    d_bowl = abs(bowl_evs[0][0] - mp.mpf(refs[0]["t"]))
    verdict = "BODY_REF_CONSISTENT" if d_body <= TOL else "BODY_REF_MISMATCH"
    return {
        "scenario_id": sid,
        "body_ics": body_ics,
        "bowl_ics": bowl_ics,
        "stored_first3": refs,
        "body_recomputed_t": body_ts,
        "bowl_recomputed_t": bowl_ts,
        "stored_t": stored_ts,
        "delta_body_vs_stored": mp.nstr(d_body, 20),
        "delta_bowl_vs_stored": mp.nstr(d_bowl, 20),
        "verdict": verdict,
    }


def claim_ii() -> dict[str, Any]:
    # Governing sentences
    deliverable_b_engine = (
        "One global event queue; next event = minimum over balls of the next collision. "
        "Total order: (t exact-compare, ball_id, curve segment index, event kind)."
    )
    prereg_d3 = (
        "Independent balls under TB-1 (R2: no ball–ball interaction); reference = per-ball "
        "Tier-1 sequences merged by TB-1 (min t, then ball_id)."
    )
    mint_line = (
        "tools/scenarios/mint_corpus_b.py build_d4 / tools/scenarios/mint_corpus_b_prime.py "
        "build_d4_scene: per_ball simulate_mp(... n_events); ref = merge_tb1(per_ball, n_events*5); "
        "provenance tb1_merge = 'independent per-ball Tier-1 sequences merged ascending t then ball_id'"
    )

    fixture = load_json(os.path.join(RETIRED, "HOB-parabola-D4scene-1.json"))
    refs = fixture["reference_events"]
    t_end = mp.mpf(refs[39]["t"])
    mp.mp.dps = WORKING_DPS
    merged, per_ball = recompute_merged_stream(fixture, 5000)
    settle_counts = {
        int(ball["ball_id"]): len(evs)
        for ball, evs in zip(fixture["initial_state"], per_ball)
    }

    in_win = [e for e in merged if e[0] <= t_end]
    concurrent_counts = dict(sorted(Counter(b for *_, b in in_win).items()))
    concurrent_offcenter = sum(1 for *_, b in in_win if b != 2)
    concurrent_total_in_win = len(in_win)

    # Independent-8 merge matches stored (mint truncation model)
    per8 = [evs[:8] for evs in per_ball]
    m8 = []
    for evs in per8:
        m8.extend(evs)
    m8.sort(key=lambda item: (item[0], item[3]))
    match_stored = all(
        m8[i][3] == refs[i]["ball_id"]
        and abs(m8[i][0] - mp.mpf(refs[i]["t"])) <= TOL
        for i in range(40)
    )

    engine_extras_reported = 1590
    if concurrent_offcenter < 500:
        merge_verdict = "MERGE_MODEL_MISMATCH"
        merge_note = (
            f"correctly-S-1 concurrent reference has {concurrent_offcenter} off-center "
            f"events in the retired ref time window (total in-window {concurrent_total_in_win}); "
            f"far fewer than the engine's {engine_extras_reported} extras. "
            f"Stored reference matches independent-8-per-ball merge (match={match_stored})."
        )
    else:
        merge_verdict = "MERGE_MODEL_MATCHES_ENGINE"
        merge_note = (
            f"concurrent S-1 off-center in-window={concurrent_offcenter} comparable to "
            f"engine extras {engine_extras_reported}"
        )

    return {
        "deliverable_b_engine_sentence": deliverable_b_engine,
        "prereg_d3_reference_sentence": prereg_d3,
        "registered_multi_ball_merge_model": prereg_d3,
        "mint_construction": mint_line,
        "settle_counts_refsim": settle_counts,
        "concurrent_s1_in_window_total": concurrent_total_in_win,
        "concurrent_s1_in_window_per_ball": concurrent_counts,
        "concurrent_s1_offcenter": concurrent_offcenter,
        "engine_extra_in_window_reported": engine_extras_reported,
        "independent8_matches_stored_ref": match_stored,
        "merge_verdict": merge_verdict,
        "merge_note": merge_note,
        "t_end": mp.nstr(t_end, 20),
    }


def claim_ii_secondary(engine_events_path: str) -> dict[str, Any]:
    fixture = load_json(os.path.join(RETIRED, "HOB-parabola-D4scene-1.json"))
    refs = fixture["reference_events"]
    t_end = mp.mpf(refs[39]["t"])
    eng = read_engine_events(engine_events_path)

    def eng_t(e):
        return mp.mpf(float.fromhex(e["t_hex"]))

    in_win = [e for e in eng if eng_t(e) <= t_end + mp.mpf("1e-12")]
    counts = dict(sorted(Counter(int(e["ball_id"]) for e in in_win).items()))
    all_counts = dict(sorted(Counter(int(e["ball_id"]) for e in eng).items()))

    mp.mp.dps = WORKING_DPS
    _merged, per_ball = recompute_merged_stream(fixture, 5000)
    phys = {
        int(ball["ball_id"]): len(evs)
        for ball, evs in zip(fixture["initial_state"], per_ball)
    }

    outliers = []
    for bid in range(5):
        iw = counts.get(bid, 0)
        if bid != 2 and iw > phys[bid] * 2:
            outliers.append(bid)

    if outliers:
        which = (
            "ENGINE_OUTLIER: off-center ball(s) emit >> physical S-1 settle count "
            f"(balls {outliers}); S-1 truncation still incomplete"
        )
    else:
        which = (
            "ORACLE_OUTLIER: off-center balls settle near S-1 counts; reference differs "
            "by merge-model truncation"
        )

    return {
        "eng_total": len(eng),
        "in_window_total": len(in_win),
        "extra_vs_40": max(0, len(in_win) - 40),
        "in_window_per_ball": counts,
        "all_eng_per_ball": all_counts,
        "phys_settle_per_ball": phys,
        "which_outlier": which,
    }


def main() -> int:
    mp.mp.dps = WORKING_DPS
    print("=== DIAG-ORACLE L-26 AUDIT ===")
    print(f"mpmath {mp.__version__} dps={mp.mp.dps}")

    # CLAIM-iii
    print("\n=== CLAIM-iii ===")
    for sid in ("HOB-parabola-periodic-1", "HOB-parabola-periodic-2"):
        r = claim_iii_fixture(sid)
        print(json.dumps(r, indent=2, default=str))

    # CLAIM-ii
    print("\n=== CLAIM-ii ===")
    cii = claim_ii()
    print(json.dumps(cii, indent=2, default=str))

    # Locked corpus
    print("\n=== LOCKED CORPUS L-26 ===")
    man = load_json(MANIFEST)
    ids = man["scenarios"]
    if ids and isinstance(ids[0], dict):
        ids = [row["scenario_id"] for row in ids]
    rows = []
    for sid in ids:
        fixture = load_json(os.path.join(HELDOUT, sid + ".json"))
        row = audit_fixture(fixture)
        rows.append(row)
        d0 = fmt_delta(row["first_delta"])
        d100 = fmt_delta(row["idx100_delta"])
        flag = " ***" if row["verdict"] == "MISMATCH" else ""
        print(
            f"{sid} | firstΔ={d0} | idx100Δ={d100} | {row['verdict']}{flag}"
        )

    n_mis = sum(1 for r in rows if r["verdict"] == "MISMATCH")
    print(f"\nSUMMARY: {len(rows)} fixtures, {n_mis} MISMATCH, {len(rows)-n_mis} CONSISTENT")

    # Emit machine table for TR
    out_path = os.path.join(
        REPO_ROOT,
        "docs/03_TRACKS/C-001_exact_collision_engine/reports/DIAG_ORACLE_L26_TABLE.json",
    )
    payload = {
        "claim_iii": [
            claim_iii_fixture("HOB-parabola-periodic-1"),
            claim_iii_fixture("HOB-parabola-periodic-2"),
        ],
        "claim_ii": cii,
        "locked_rows": [
            {
                "scenario_id": r["scenario_id"],
                "first_delta": fmt_delta(r["first_delta"]),
                "idx100_delta": fmt_delta(r["idx100_delta"]),
                "verdict": r["verdict"],
            }
            for r in rows
        ],
    }
    with open(out_path, "w", encoding="utf-8") as handle:
        json.dump(payload, handle, indent=2)
        handle.write("\n")
    print(f"wrote {out_path}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
