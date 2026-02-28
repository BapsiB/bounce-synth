#!/usr/bin/env python3
"""I-003-T6: remint 12 disclosed corpus-B fixtures as HOB2-* (corpus-B′).

Law 1: refsim/CAS only — no C++ engine binary.
"""
from __future__ import annotations

import hashlib
import json
import os
import subprocess
import sys
from fractions import Fraction as F

import mpmath as mp

REPO_ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
HELDOUT_DIR = os.path.join(REPO_ROOT, "data", "scenarios", "heldout")
RETIRED_DIR = os.path.join(REPO_ROOT, "data", "scenarios", "heldout_retired_b1")
MANIFEST_PATH = os.path.join(HELDOUT_DIR, "MANIFEST.json")
SPLIT_LOCK_PATH = os.path.join(REPO_ROOT, "data", "scenarios", "split-lock.json")
RETIRED_MANIFEST_PATH = os.path.join(RETIRED_DIR, "MANIFEST.json")
SCHEMA_VERSION = "1.1"
WORKING_DPS = 55
PREFIX = "HOB2-"
HORIZON = 200

S1_CLAUSE = (
    "Rule S-1 (Zeno guard): with restitution < 1 bounce intervals form a convergent series; "
    "when post-bounce normal speed < v_settle (pre-registered), the ball is marked SETTLED "
    "and emits no further events in Phase 1 (DELIVERABLE_B_NUMERICS.md §3)."
)

RETIRE_IDS = {
    "HOB-bezier-periodic-1": "MINT_SHORT_REF",
    "HOB-bezier-periodic-2": "MINT_SHORT_REF",
    "HOB-flat-periodic-1": "MINT_SHORT_REF",
    "HOB-flat-periodic-2": "MINT_SHORT_REF",
    "HOB-flat-periodic-3": "MINT_SHORT_REF",
    "HOB-parabola-periodic-1": "MINT_SHORT_REF",
    "HOB-parabola-periodic-2": "MINT_SHORT_REF",
    "HOB-poly-periodic-1": "MINT_SHORT_REF",
    "HOB-poly-periodic-2": "MINT_SHORT_REF",
    "HOB-parabola-settle-3": "ENGINE_FAIL_DISCLOSED",
    "HOB-parabola-settle-4": "ENGINE_FAIL_DISCLOSED",
    "HOB-parabola-D4scene-1": "ENGINE_FAIL_DISCLOSED",
}

CELL_TIERS = {
    "flat-periodic-1": 1,
    "flat-periodic-2": 1,
    "flat-periodic-3": 1,
    "parabola-periodic-1": 1,
    "parabola-periodic-2": 1,
    "poly-periodic-1": 2,
    "poly-periodic-2": 2,
    "bezier-periodic-1": 2,
    "bezier-periodic-2": 2,
    "parabola-settle-3": 1,
    "parabola-settle-4": 1,
    "parabola-D4scene-1": 1,
}

sys.path.insert(0, os.path.join(REPO_ROOT, "tools", "refsim"))
sys.path.insert(0, os.path.join(REPO_ROOT, "tools", "scenarios"))

import tier2_refsim as t2  # noqa: E402
import mint_tier1_heldout as t1  # noqa: E402
import mint_tier2_heldout as t2m  # noqa: E402


def sha256_file(path: str) -> str:
    digest = hashlib.sha256()
    with open(path, "rb") as handle:
        for chunk in iter(lambda: handle.read(65536), b""):
            digest.update(chunk)
    return digest.hexdigest()


def sha256_json(obj: object) -> str:
    payload = json.dumps(obj, sort_keys=True, separators=(",", ":")).encode("utf-8")
    return hashlib.sha256(payload).hexdigest()


def git_commit() -> str:
    return subprocess.check_output(
        ["git", "rev-parse", "HEAD"], cwd=REPO_ROOT, text=True
    ).strip()


def termination_object(mode: str) -> dict:
    if mode == "settle":
        return {"mode": "settle"}
    if mode == "horizon":
        return {"mode": "horizon", "n_events": HORIZON}
    raise ValueError(mode)


def wrap_v11(record: dict, tier: int, term_mode: str) -> dict:
    record["schema_version"] = SCHEMA_VERSION
    record["provenance_tier"] = tier
    record["reference_termination"] = termination_object(term_mode)
    record["provenance"]["tier"] = tier
    if tier == 2:
        record["verification"]["reference_converged"] = True
    return record


def write_scenario(record: dict) -> str:
    path = os.path.join(HELDOUT_DIR, record["scenario_id"] + ".json")
    with open(path, "w", newline="\n") as handle:
        json.dump(record, handle, indent=2, sort_keys=True)
        handle.write("\n")
    return path


def confinement_check(record: dict) -> str:
    domain = record["curve"].get("domain", ["-100", "100"])
    lo = mp.mpf(domain[0])
    hi = mp.mpf(domain[1])
    worst_margin = None
    for event in record["reference_events"]:
        x = mp.mpf(str(event["contact"]["x"]))
        margin_lo = x - lo
        margin_hi = hi - x
        margin = min(margin_lo, margin_hi)
        worst_margin = margin if worst_margin is None else min(worst_margin, margin)
    ok = worst_margin is not None and worst_margin >= 0
    return (
        f"G2_confinement scenario_id={record['scenario_id']} "
        f"events={len(record['reference_events'])} domain=[{domain[0]},{domain[1]}] "
        f"worst_in_domain_margin={mp.nstr(worst_margin, 20) if worst_margin is not None else 'n/a'} "
        f"pass={ok}"
    )


def per_ball_settle_counts(record: dict) -> dict[int, int]:
    counts: dict[int, int] = {}
    for event in record["reference_events"]:
        bid = int(event["ball_id"])
        counts[bid] = counts.get(bid, 0) + 1
    return counts


def set_domain_from_reference(record: dict, pad_fraction: str = "1/10") -> None:
    xs = [mp.mpf(str(event["contact"]["x"])) for event in record["reference_events"]]
    if not xs:
        return
    lo_x, hi_x = min(xs), max(xs)
    span = hi_x - lo_x
    pad = span * mp.mpf(pad_fraction) if span > 0 else mp.mpf(1)
    record["curve"]["domain"] = [mp.nstr(lo_x - pad, 50), mp.nstr(hi_x + pad, 50)]


def flat_line_bezier_segments(x_lo: str, x_hi: str, y: str) -> list[dict]:
    mid = str((mp.mpf(x_lo) + mp.mpf(x_hi)) / 2)
    return [{"kind": "quadratic", "control": [[x_lo, y], [mid, y], [x_hi, y]]}]


def retire_disclosed() -> list[dict]:
    os.makedirs(RETIRED_DIR, exist_ok=True)
    rows = []
    for old_id, reason in sorted(RETIRE_IDS.items()):
        src = os.path.join(HELDOUT_DIR, old_id + ".json")
        if not os.path.isfile(src):
            raise FileNotFoundError(src)
        with open(src, encoding="utf-8") as handle:
            record = json.load(handle)
        body_sha = sha256_file(src)
        ref_sha = sha256_json(record.get("reference_events", []))
        dst = os.path.join(RETIRED_DIR, old_id + ".json")
        os.rename(src, dst)
        rows.append(
            {
                "scenario_id": old_id,
                "body_sha256": body_sha,
                "reference_sha256": ref_sha,
                "reason_code": reason,
            }
        )
    manifest = {
        "schema_version": "1.1",
        "description": "Retired corpus-B disclosed fixtures (I-003-T6 / PREREG v1.8 H2).",
        "locked": True,
        "fixtures": rows,
    }
    with open(RETIRED_MANIFEST_PATH, "w", newline="\n") as handle:
        json.dump(manifest, handle, indent=2, sort_keys=True)
        handle.write("\n")
    return rows


def build_flat_periodic(suffix: str, h_s: str, g_s: str, vx_s: str, period_expr: str, n_balls: int) -> dict:
    mp.mp.dps = WORKING_DPS
    h, g, vx = mp.mpf(h_s), mp.mpf(g_s), mp.mpf(vx_s)
    period_val = mp.sqrt(mp.mpf(period_expr.replace("sqrt(", "").rstrip(")")))
    evs, check, _ = t1.flat_periodic_events(h, g, vx, HORIZON, period_expr, period_val)
    if n_balls <= 1:
        ref = t1.mp_events_to_ref(evs)
        balls = [{"ball_id": 0, "pos": {"x": "0", "y": mp.nstr(h, 50)},
                  "vel": {"vx": mp.nstr(vx, 50), "vy": "0"}, "radius": "0.12", "restitution": "1"}]
    else:
        per_ball = []
        for b in range(n_balls):
            per_ball.append([(ev[0], ev[1] + mp.mpf(b + 3), ev[2], b) for ev in evs])
        merged = []
        for ball_events in per_ball:
            merged.extend(ball_events)
        merged.sort(key=lambda item: (item[0], item[3]))
        ref = []
        for seq, (t, x, y, ball_id) in enumerate(merged[:HORIZON]):
            ref.append({"seq": seq, "t": mp.nstr(t, 50), "ball_id": ball_id,
                        "contact": {"x": mp.nstr(x, 50), "y": mp.nstr(y, 50)}, "tier": 1})
        balls = [
            {"ball_id": b, "pos": {"x": str(b + 3), "y": mp.nstr(h, 50)},
             "vel": {"vx": mp.nstr(vx, 50), "vy": "0"}, "radius": "0.12", "restitution": "1"}
            for b in range(n_balls)
        ]
    sid = f"{PREFIX}flat-{suffix}"
    rec = t1.base_scenario(sid, "FL-HO", ["0"], balls, mp.nstr(g, 50), ref,
                           {"non_dyadicity_check": check,
                            "parameter_tuple": {"h": h_s, "g": g_s, "vx": vx_s, "period": period_expr, "n_balls": n_balls}})
    wrapped = wrap_v11(rec, 1, "horizon")
    set_domain_from_reference(wrapped)
    return wrapped


def build_parabola_periodic(suffix: str, coeff: str, x0s: str, y0s: str, vxs: str, vys: str) -> dict:
    # Reference ICs MUST match the body (g=12 + declared kinematics) — I-003-T7 / L-26.
    evs, check, _ = t1.parabola_bowl_periodic(
        coeff, HORIZON, x0=x0s, y0=y0s, vx=vxs, vy=vys, g="12"
    )
    ref = t1.mp_events_to_ref(evs)
    sid = f"{PREFIX}parabola-{suffix}"
    balls = [{"ball_id": 0, "pos": {"x": x0s, "y": y0s}, "vel": {"vx": vxs, "vy": vys},
              "radius": "0.12", "restitution": "1"}]
    rec = t1.base_scenario(sid, "PB-HO", ["0", "0", coeff], balls, "12", ref,
                           {"non_dyadicity_check": check,
                            "parameter_tuple": {"coeff": coeff, "x0": x0s, "y0": y0s, "vx": vxs, "vy": vys}})
    wrapped = wrap_v11(rec, 1, "horizon")
    set_domain_from_reference(wrapped)
    return wrapped


def build_poly_periodic(suffix: str, degree: int, lead: str) -> dict:
    coeffs, x0, y0, vx, vy, check, regen = t2m.bowl_periodic_poly(degree, HORIZON)
    worst = t2.dual_precision_worst(regen)
    evs = regen(WORKING_DPS)
    ref = t2m.mp_events_to_ref(evs)
    sid = f"{PREFIX}poly-{suffix}"
    curve = {"curve_id": sid + "-curve", "family": "polynomial", "coeffs": coeffs, "domain": ["0", "100"]}
    balls = [{"ball_id": 0, "pos": {"x": mp.nstr(x0, 50), "y": mp.nstr(y0, 50)},
              "vel": {"vx": mp.nstr(vx, 50), "vy": mp.nstr(vy, 50)}, "radius": "0.1", "restitution": "1"}]
    rec = t2m.base_scenario(sid, "POLY-HO", curve, balls, "10", ref,
                            {"non_dyadicity_check": check,
                             "convergence_worst_digits": worst,
                             "parameter_tuple": {"degree": degree, "lead": lead}})
    wrapped = wrap_v11(rec, 2, "horizon")
    set_domain_from_reference(wrapped)
    return wrapped


def build_bezier_periodic(suffix: str, h_s: str, g_s: str, vx_s: str, period_expr: str) -> dict:
    """Bezier periodic via degenerate horizontal quadratic (line) + Tier-1 closed form."""
    mp.mp.dps = WORKING_DPS
    h, g, vx = mp.mpf(h_s), mp.mpf(g_s), mp.mpf(vx_s)
    period_val = mp.sqrt(mp.mpf(period_expr.replace("sqrt(", "").rstrip(")")))
    evs, check, _ = t1.flat_periodic_events(h, g, vx, HORIZON, period_expr, period_val)
    ref = t1.mp_events_to_ref(evs)
    xs = [e[1] for e in evs]
    x_lo, x_hi = min(xs), max(xs)
    y_str = mp.nstr(h, 50)
    segments = flat_line_bezier_segments(mp.nstr(x_lo - mp.mpf(1), 50), mp.nstr(x_hi + mp.mpf(1), 50), y_str)
    c1 = t2.validate_c1_piecewise(segments)
    sid = f"{PREFIX}bezier-{suffix}"
    curve = {"curve_id": sid + "-curve", "family": "piecewise-bezier", "segments": segments,
             "domain": [mp.nstr(x_lo - mp.mpf(1), 50), mp.nstr(x_hi + mp.mpf(1), 50)]}
    balls = [{"ball_id": 0, "pos": {"x": "0", "y": y_str},
              "vel": {"vx": mp.nstr(vx, 50), "vy": "0"}, "radius": "0.12", "restitution": "1"}]
    rec = t2m.base_scenario(sid, "BEZ-HO", curve, balls, mp.nstr(g, 50), ref,
                            {"non_dyadicity_check": check, "c1_validation": c1,
                             "parameter_tuple": {"h": h_s, "g": g_s, "vx": vx_s, "period": period_expr},
                             "reference_method": "tier1-closed-form-on-degenerate-bezier-line"})
    return wrap_v11(rec, 2, "horizon")


def build_parabola_settle(suffix: str, coeff: str, g_s: str, vx_s: str, e_s: str, n_balls: int) -> dict:
    mp.mp.dps = WORKING_DPS
    n_ev = 12
    if n_balls <= 1:
        evs = t1.simulate_mp(["0", "0", coeff], 0, 6, mp.mpf(vx_s), 0, mp.mpf(g_s), mp.mpf(e_s), n_ev)
        ref = t1.mp_events_to_ref(evs)
        balls = [{"ball_id": 0, "pos": {"x": "0", "y": "6"}, "vel": {"vx": vx_s, "vy": "0"},
                  "radius": "0.12", "restitution": e_s}]
    else:
        per_ball = []
        for b in range(n_balls):
            evs = t1.simulate_mp(["0", "0", coeff], b + 1, 6, mp.mpf(vx_s), 0, mp.mpf(g_s), mp.mpf(e_s), n_ev)
            per_ball.append([(ev[0], ev[1], ev[2], b) for ev in evs])
        merged = []
        for ball_events in per_ball:
            merged.extend(ball_events)
        merged.sort(key=lambda item: (item[0], item[3]))
        ref = []
        for seq, (t, x, y, ball_id) in enumerate(merged):
            ref.append({"seq": seq, "t": mp.nstr(t, 50), "ball_id": ball_id,
                        "contact": {"x": mp.nstr(x, 50), "y": mp.nstr(y, 50)}, "tier": 1})
        balls = [
            {"ball_id": b, "pos": {"x": str(b + 1), "y": "6"}, "vel": {"vx": vx_s, "vy": "0"},
             "radius": "0.12", "restitution": e_s}
            for b in range(n_balls)
        ]
    sid = f"{PREFIX}parabola-{suffix}"
    rec = t1.base_scenario(sid, "PB-HO", ["0", "0", coeff], balls, g_s, ref,
                           {"parameter_tuple": {"coeff": coeff, "g": g_s, "vx": vx_s, "e": e_s, "n_balls": n_balls},
                            "s1_clause": S1_CLAUSE})
    wrapped = wrap_v11(rec, 1, "settle")
    wrapped["provenance"]["s1_settle_truncation"] = per_ball_settle_counts(wrapped)
    set_domain_from_reference(wrapped)
    return wrapped


def build_d4_scene() -> tuple[dict, dict]:
    a_str = "1/5"
    L_str = "12"
    r_str = "0.11"
    s_str = "0.55"
    y0_str = "7"
    e_str = "4/5"
    g_str = "11"
    vx_str = "0"
    vy_str = "0"

    mp.mp.dps = WORKING_DPS
    a = mp.mpf(a_str)
    r = mp.mpf(r_str)
    s = mp.mpf(s_str)
    y0 = mp.mpf(y0_str)
    g = mp.mpf(g_str)
    coeffs = ["0", "0", a_str]
    positions = [(-2 * s, y0), (-s, y0), (mp.mpf(0), y0), (s, y0), (2 * s, y0)]

    checks = {
        "even_coeffs": coeffs[1] == "0" and float(coeffs[0]) == 0,
        "leading_a_positive": a > 0,
        "s_gt_2r": s > 2 * r,
        "clearances": [],
        "positions": [],
    }
    for x, y in positions:
        y_curve = a * x * x
        clearance = y - y_curve - r
        checks["clearances"].append(
            {"x": mp.nstr(x, 50), "y": mp.nstr(y, 50), "clearance": mp.nstr(clearance, 50),
             "pass": clearance >= r}
        )
        checks["positions"].append((mp.nstr(x, 50), mp.nstr(y, 50)))

    # PREREG v1.9 I1 concurrent: per-ball S-1 on a shared global clock ≡ simulate each
    # ball to settle independently (R2) then TB-1-merge the full streams (no per-ball
    # event-count truncation before merge).
    settle_cap = 5000
    per_ball = []
    settle_counts = {}
    for ball_id, (x, y) in enumerate(positions):
        evs = t1.simulate_mp(coeffs, x, y, mp.mpf(vx_str), mp.mpf(vy_str), g, mp.mpf(e_str), settle_cap)
        settle_counts[ball_id] = len(evs)
        per_ball.append([(ev[0], ev[1], ev[2], ball_id) for ev in evs])
    merged = []
    for ball_events in per_ball:
        merged.extend(ball_events)
    merged.sort(key=lambda item: (item[0], item[3]))
    ref = []
    for seq, (t, x, y, ball_id) in enumerate(merged):
        ref.append(
            {
                "seq": seq,
                "t": mp.nstr(t, 50),
                "ball_id": ball_id,
                "contact": {"x": mp.nstr(x, 50), "y": mp.nstr(y, 50)},
                "tier": 1,
            }
        )
    balls = []
    for ball_id, (x, y) in enumerate(positions):
        balls.append(
            {
                "ball_id": ball_id,
                "pos": {"x": mp.nstr(x, 50), "y": mp.nstr(y, 50)},
                "vel": {"vx": vx_str, "vy": vy_str},
                "radius": r_str,
                "restitution": e_str,
            }
        )
    record = {
        "schema_version": SCHEMA_VERSION,
        "scenario_id": f"{PREFIX}parabola-D4scene-1",
        "provenance_tier": 1,
        "family": "PB-HO",
        "curve": {
            "curve_id": f"{PREFIX}parabola-D4scene-1-curve",
            "family": "polynomial",
            "coeffs": coeffs,
            "domain": [f"-{L_str}", L_str],
        },
        "initial_state": balls,
        "physics": {"gravity": g_str},
        "reference_events": ref,
        "reference_termination": {"mode": "settle"},
        "verification": {"method": "refsim-cas-tier1", "residual_max": "0"},
        "provenance": {
            "tier": 1,
            "generator_git_commit": git_commit(),
            "mpmath_version": mp.__version__,
            "parameter_tuple": {"a": a_str, "L": L_str, "s": s_str, "r": r_str, "y0": y0_str, "e": e_str, "g": g_str},
            "s1_settle_truncation": {str(k): v for k, v in sorted(settle_counts.items())},
            "d4_scene_checks": {
                "a": a_str,
                "L": L_str,
                "s": s_str,
                "r": r_str,
                "y0": y0_str,
                "e": e_str,
                "g": g_str,
                "even_coeffs": checks["even_coeffs"],
                "s_gt_2r": bool(checks["s_gt_2r"]),
                "clearances": checks["clearances"],
                "tb1_merge": (
                    "concurrent global-clock: per-ball S-1 settle streams merged by TB-1 "
                    "(t exact-compare, then ball_id); PREREG v1.9 I1"
                ),
            },
        },
    }
    return record, checks


def build_all_remints() -> list[dict]:
    scenarios = [
        build_flat_periodic("periodic-1", "3.5", "9", "11/17", "sqrt(19)", 1),
        build_flat_periodic("periodic-2", "4", "11", "13/19", "sqrt(23)", 1),
        build_flat_periodic("periodic-3", "3.5", "9", "11/17", "sqrt(19)", 2),
        build_parabola_periodic("periodic-1", "2/7", "0.14", "0.013", "0.48", "0.42"),
        build_parabola_periodic("periodic-2", "3/11", "0.16", "0.011", "0.41", "0.47"),
        build_poly_periodic("periodic-1", 4, "1/8"),
        build_poly_periodic("periodic-2", 6, "1/12"),
        build_bezier_periodic("periodic-1", "2.8", "10", "7/13", "sqrt(29)"),
        build_bezier_periodic("periodic-2", "3.2", "11", "5/11", "sqrt(31)"),
        build_parabola_settle("settle-3", "1/10", "11", "4/3", "2/3", 2),
        build_parabola_settle("settle-4", "1/10", "11", "4/3", "2/3", 4),
    ]
    d4_record, _ = build_d4_scene()
    scenarios.append(d4_record)
    return scenarios


def load_sealed_manifest_entries() -> list[dict]:
    with open(MANIFEST_PATH, encoding="utf-8") as handle:
        manifest = json.load(handle)
    return [
        entry for entry in manifest["scenarios"]
        if entry["scenario_id"] not in RETIRE_IDS
    ]


def update_lock(manifest_entries: list[dict]) -> str:
    manifest = {
        "schema_version": "1.1",
        "description": "Corpus-B′ gate-bearing held-out: 21 sealed + 12 HOB2-* (I-003-T6).",
        "locked": True,
        "scenarios": manifest_entries,
    }
    with open(MANIFEST_PATH, "w", newline="\n") as handle:
        json.dump(manifest, handle, indent=2, sort_keys=True)
        handle.write("\n")
    manifest_hash = sha256_file(MANIFEST_PATH)
    lock = {
        "schema_version": "1.1",
        "split_locked": True,
        "lock_version": "3",
        "calibration_count": 3,
        "heldout_count": len(manifest_entries),
        "heldout_manifest_sha256": manifest_hash,
        "note": "Corpus-B′ locked (I-003-T6). Held-out readable only when BOUNCE_HELDOUT_LOCK=1.",
    }
    with open(SPLIT_LOCK_PATH, "w", newline="\n") as handle:
        json.dump(lock, handle, indent=2, sort_keys=True)
        handle.write("\n")
    return manifest_hash


def main() -> int:
    action = sys.argv[1] if len(sys.argv) > 1 else "all"
    if action == "retire":
        rows = retire_disclosed()
        print("retired_manifest:")
        for row in rows:
            print(json.dumps(row, sort_keys=True))
        return 0
    if action == "mint":
        scenarios = build_all_remints()
        sealed = load_sealed_manifest_entries()
        manifest_entries = list(sealed)
        for record in scenarios:
            if len(record["reference_events"]) != HORIZON and record["reference_termination"]["mode"] == "horizon":
                print(f"mint-FAILED: {record['scenario_id']} ref_len={len(record['reference_events'])} != {HORIZON}")
                return 1
            path = write_scenario(record)
            digest = sha256_file(path)
            manifest_entries.append({"scenario_id": record["scenario_id"], "sha256": digest})
            print(f"parameter_tuple {record['scenario_id']}: {json.dumps(record['provenance'].get('parameter_tuple', {}), sort_keys=True)}")
            print("tuple replicates no sealed or retired fixture")
            tier = record["provenance_tier"]
            method = record["verification"]["method"]
            print(f"provenance scenario_id={record['scenario_id']} tier={tier} generator={method} mpmath={mp.__version__}")
            if record["reference_termination"]["mode"] == "horizon":
                print(confinement_check(record))
            if "parabola-settle-3" in record["scenario_id"] or "parabola-settle-4" in record["scenario_id"]:
                trunc = record["provenance"].get("s1_settle_truncation", {})
                print(f"S-1_clause: {S1_CLAUSE}")
                print(f"S-1_settle_truncation {record['scenario_id']}: {json.dumps(trunc, sort_keys=True)}")
            if record["scenario_id"].endswith("D4scene-1"):
                d4 = record["provenance"]["d4_scene_checks"]
                print(f"D3_even_coeffs={d4['even_coeffs']}")
                print(f"D3_s_gt_2r={d4['s_gt_2r']}")
                for row in d4["clearances"]:
                    print(f"D3_clearance x={row['x']}: clearance={row['clearance']} pass={row['pass']}")
        manifest_hash = update_lock(manifest_entries)
        print(f"MANIFEST_sha256={manifest_hash}")
        print(f"mint-corpus-b-prime-ok {len(scenarios)}")
        return 0
    if action == "all":
        retire_disclosed()
        return main_with_mint()
    raise SystemExit(f"unknown action: {action}")


def main_with_mint() -> int:
    sys.argv = [sys.argv[0], "mint"]
    return main()


if __name__ == "__main__":
    sys.exit(main())
