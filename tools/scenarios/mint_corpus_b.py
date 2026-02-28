#!/usr/bin/env python3
"""Mint corpus-B: 33 HOB-* schema-1.1 fixtures (I-003-T5).

Refsim/CAS only — no C++ engine binary (Law 1).
Archives corpus-A separately; replaces heldout/ bodies with fresh parameters.
"""
from __future__ import annotations

import glob
import hashlib
import json
import os
import subprocess
import sys
from fractions import Fraction as F
from typing import Callable

import mpmath as mp

REPO_ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
HELDOUT_DIR = os.path.join(REPO_ROOT, "data", "scenarios", "heldout")
MANIFEST_PATH = os.path.join(HELDOUT_DIR, "MANIFEST.json")
SPLIT_LOCK_PATH = os.path.join(REPO_ROOT, "data", "scenarios", "split-lock.json")
SCHEMA_VERSION = "1.1"
WORKING_DPS = 55
PREFIX = "HOB-"

sys.path.insert(0, os.path.join(REPO_ROOT, "tools", "refsim"))
sys.path.insert(0, os.path.join(REPO_ROOT, "tools", "scenarios"))

import tier2_refsim as t2  # noqa: E402
import mint_tier1_heldout as t1  # noqa: E402
import mint_tier2_heldout as t2m  # noqa: E402


CELL_MAP = [
    ("flat-settle-1", f"{PREFIX}flat-settle-1", 1, "settle"),
    ("flat-settle-2", f"{PREFIX}flat-settle-2", 1, "settle"),
    ("flat-settle-3", f"{PREFIX}flat-settle-3", 1, "settle"),
    ("flat-settle-4", f"{PREFIX}flat-settle-4", 1, "settle"),
    ("flat-periodic-1", f"{PREFIX}flat-periodic-1", 1, "horizon"),
    ("flat-periodic-2", f"{PREFIX}flat-periodic-2", 1, "horizon"),
    ("flat-periodic-3", f"{PREFIX}flat-periodic-3", 1, "horizon"),
    ("parabola-settle-1", f"{PREFIX}parabola-settle-1", 1, "settle"),
    ("parabola-settle-2", f"{PREFIX}parabola-settle-2", 1, "settle"),
    ("parabola-settle-3", f"{PREFIX}parabola-settle-3", 1, "settle"),
    ("parabola-settle-4", f"{PREFIX}parabola-settle-4", 1, "settle"),
    ("parabola-periodic-1", f"{PREFIX}parabola-periodic-1", 1, "horizon"),
    ("parabola-periodic-2", f"{PREFIX}parabola-periodic-2", 1, "horizon"),
    ("graze-parabola-1", f"{PREFIX}graze-parabola-1", 1, "settle"),
    ("graze-parabola-2", f"{PREFIX}graze-parabola-2", 1, "settle"),
    ("graze-parabola-3", f"{PREFIX}graze-parabola-3", 1, "settle"),
    ("poly-settle-3", f"{PREFIX}poly-settle-3", 2, "settle"),
    ("poly-settle-4", f"{PREFIX}poly-settle-4", 2, "settle"),
    ("poly-settle-5", f"{PREFIX}poly-settle-5", 2, "settle"),
    ("poly-settle-6", f"{PREFIX}poly-settle-6", 2, "settle"),
    ("poly-periodic-1", f"{PREFIX}poly-periodic-1", 2, "horizon"),
    ("poly-periodic-2", f"{PREFIX}poly-periodic-2", 2, "horizon"),
    ("poly-quasichaotic-1", f"{PREFIX}poly-quasichaotic-1", 2, "cap"),
    ("poly-quasichaotic-2", f"{PREFIX}poly-quasichaotic-2", 2, "cap"),
    ("poly-quasichaotic-3", f"{PREFIX}poly-quasichaotic-3", 2, "cap"),
    ("poly-quasichaotic-4", f"{PREFIX}poly-quasichaotic-4", 2, "cap"),
    ("bezier-settle-1", f"{PREFIX}bezier-settle-1", 2, "settle"),
    ("bezier-settle-2", f"{PREFIX}bezier-settle-2", 2, "settle"),
    ("bezier-settle-3", f"{PREFIX}bezier-settle-3", 2, "settle"),
    ("bezier-periodic-1", f"{PREFIX}bezier-periodic-1", 2, "horizon"),
    ("bezier-periodic-2", f"{PREFIX}bezier-periodic-2", 2, "horizon"),
    ("poly-double-root-1", f"{PREFIX}poly-double-root-1", 2, "settle"),
    ("D4-scene", f"{PREFIX}parabola-D4scene-1", 1, "settle"),
]


def sha256_file(path: str) -> str:
    digest = hashlib.sha256()
    with open(path, "rb") as handle:
        for chunk in iter(lambda: handle.read(65536), b""):
            digest.update(chunk)
    return digest.hexdigest()


def git_commit() -> str:
    return subprocess.check_output(
        ["git", "rev-parse", "HEAD"], cwd=REPO_ROOT, text=True
    ).strip()


def termination_object(mode: str) -> dict:
    if mode == "settle":
        return {"mode": "settle"}
    if mode == "horizon":
        return {"mode": "horizon", "n_events": 200}
    if mode == "cap":
        return {"mode": "cap", "n_events": 25}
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


def remove_corpus_a_fixtures() -> None:
    for path in glob.glob(os.path.join(HELDOUT_DIR, "HO-*.json")):
        os.remove(path)


def build_d4_scene(v_graze, contact_version, v_graze_hex) -> tuple[dict, dict]:
    """Director D4-scene: even parabola, 5 balls centered line (v1.4 D3)."""
    a_str = "1/4"
    L_str = "10"
    r_str = "0.1"
    s_str = "0.5"
    y0_str = "6"
    e_str = "3/5"
    g_str = "10"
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

    per_ball = []
    n_events = 8
    for ball_id, (x, y) in enumerate(positions):
        evs = t1.simulate_mp(coeffs, x, y, mp.mpf(vx_str), mp.mpf(vy_str), g, mp.mpf(e_str), n_events)
        per_ball.append([(ev[0], ev[1], ev[2], ball_id) for ev in evs])
    ref = t1.merge_tb1(per_ball, n_events * 5)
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
            "d4_scene_checks": {
                "a": a_str,
                "L": L_str,
                "s": s_str,
                "r": r_str,
                "y0": y0_str,
                "e": e_str,
                "even_coeffs": checks["even_coeffs"],
                "s_gt_2r": bool(checks["s_gt_2r"]),
                "clearances": checks["clearances"],
                "tb1_merge": "independent per-ball Tier-1 sequences merged ascending t then ball_id",
            },
        },
    }
    return record, checks


def build_tier1_fresh(v_graze, contact_version, v_graze_hex) -> list[dict]:
    mp.mp.dps = WORKING_DPS
    scenarios: list[dict] = []

    flat_specs = [
        (f"{PREFIX}flat-settle-1", F(16), F(8), F(3, 5), F(3, 2), 6, 0, "settle"),
        (f"{PREFIX}flat-settle-2", F(8), F(4), F(2, 3), F(5, 4), 6, 0, "settle"),
        (f"{PREFIX}flat-settle-3", F(16), F(8), F(3, 5), F(3, 2), 4, 2, "settle"),
        (f"{PREFIX}flat-settle-4", F(16), F(8), F(3, 5), F(3, 2), 3, 3, "settle"),
    ]
    for sid, h, g, e, vx, n_ev, n_balls, term in flat_specs:
        if n_balls <= 1:
            evs = t1.flat_settle_events(h, g, e, vx, n_ev)
            ref = [
                {"seq": i, "t": t1.fmt_frac(t), "ball_id": 0,
                 "contact": {"x": t1.fmt_frac(x), "y": t1.fmt_frac(y)}, "tier": 1}
                for i, (t, x, y) in enumerate(evs)
            ]
            balls = [{"ball_id": 0, "pos": {"x": "0", "y": t1.fmt_frac(h)},
                      "vel": {"vx": t1.fmt_frac(vx), "vy": "0"}, "radius": "0.12",
                      "restitution": t1.fmt_frac(e)}]
        else:
            per_ball = []
            for b in range(n_balls):
                offset = F(b + 1)
                evs = t1.flat_settle_events(h, g, e, vx, n_ev)
                per_ball.append([(t, x + offset, y, b) for t, x, y in evs])
            ref = t1.merge_tb1(per_ball, n_ev * n_balls)
            balls = [
                {"ball_id": b, "pos": {"x": t1.fmt_frac(F(b + 1)), "y": t1.fmt_frac(h)},
                 "vel": {"vx": t1.fmt_frac(vx), "vy": "0"}, "radius": "0.12",
                 "restitution": t1.fmt_frac(e)}
                for b in range(n_balls)
            ]
        rec = t1.base_scenario(sid, "FL-HO", ["0"], balls, t1.fmt_frac(g), ref)
        scenarios.append(wrap_v11(rec, 1, term))

    periodic_specs = [
        (f"{PREFIX}flat-periodic-1", mp.mpf(2), mp.mpf(5), mp.mpf("3/4"), 6, "sqrt(7)"),
        (f"{PREFIX}flat-periodic-2", mp.mpf(5), mp.mpf(20), mp.mpf("2/5"), 4, "sqrt(10)"),
        (f"{PREFIX}flat-periodic-3", mp.mpf(2), mp.mpf(5), mp.mpf("3/4"), 4, "sqrt(7)"),
    ]
    period_vals = {"sqrt(7)": mp.sqrt(7), "sqrt(10)": mp.sqrt(10)}
    for sid, h, g, vx, n_ev, period_expr in periodic_specs:
        period_val = period_vals[period_expr]
        evs, check, _ = t1.flat_periodic_events(h, g, vx, n_ev, period_expr, period_val)
        n_balls = 2 if sid.endswith("periodic-3") else 1
        if n_balls <= 1:
            ref = t1.mp_events_to_ref(evs)
            balls = [{"ball_id": 0, "pos": {"x": "0", "y": mp.nstr(h, 50)},
                      "vel": {"vx": mp.nstr(vx, 50), "vy": "0"}, "radius": "0.12",
                      "restitution": "1"}]
        else:
            per_ball = []
            for b in range(n_balls):
                per_ball.append([(ev[0], ev[1] + mp.mpf(b + 2), ev[2], b) for ev in evs])
            merged = []
            for ball_events in per_ball:
                merged.extend(ball_events)
            merged.sort(key=lambda item: (item[0], item[1]))
            ref = []
            for seq, (t, x, y, ball_id) in enumerate(merged[: n_ev * n_balls]):
                ref.append({"seq": seq, "t": mp.nstr(t, 50), "ball_id": ball_id,
                            "contact": {"x": mp.nstr(x, 50), "y": mp.nstr(y, 50)}, "tier": 1})
            balls = [
                {"ball_id": b, "pos": {"x": str(b + 2), "y": mp.nstr(h, 50)},
                 "vel": {"vx": mp.nstr(vx, 50), "vy": "0"}, "radius": "0.12", "restitution": "1"}
                for b in range(n_balls)
            ]
        rec = t1.base_scenario(sid, "FL-HO", ["0"], balls, mp.nstr(g, 50), ref,
                               {"non_dyadicity_check": check})
        scenarios.append(wrap_v11(rec, 1, "horizon"))

    pb_specs = [
        (f"{PREFIX}parabola-settle-1", "1/8", "12", "5/4", "3/5", 4, 0, "settle"),
        (f"{PREFIX}parabola-settle-2", "1/6", "12", "7/5", "4/5", 4, 0, "settle"),
        (f"{PREFIX}parabola-settle-3", "1/8", "12", "5/4", "3/5", 3, 2, "settle"),
        (f"{PREFIX}parabola-settle-4", "1/8", "12", "5/4", "3/5", 2, 4, "settle"),
    ]
    for sid, c, g, vx, e, n_ev, n_balls, term in pb_specs:
        if n_balls <= 1:
            evs = t1.simulate_mp(["0", "0", c], 0, 6, mp.mpf(vx), 0, mp.mpf(g), mp.mpf(e), n_ev)
            ref = t1.mp_events_to_ref(evs)
            balls = [{"ball_id": 0, "pos": {"x": "0", "y": "6"}, "vel": {"vx": vx, "vy": "0"},
                      "radius": "0.12", "restitution": e}]
        else:
            per_ball = []
            for b in range(n_balls):
                evs = t1.simulate_mp(["0", "0", c], b + 2, 6, mp.mpf(vx), 0, mp.mpf(g), mp.mpf(e), n_ev)
                per_ball.append([(ev[0], ev[1], ev[2], b) for ev in evs])
            merged = []
            for ball_events in per_ball:
                for ev in ball_events:
                    merged.append(ev)
            merged.sort(key=lambda item: (item[0], item[1]))
            ref = []
            for seq, (t, x, y, ball_id) in enumerate(merged[: n_ev * n_balls]):
                ref.append({"seq": seq, "t": mp.nstr(t, 50), "ball_id": ball_id,
                            "contact": {"x": mp.nstr(x, 50), "y": mp.nstr(y, 50)}, "tier": 1})
            balls = [
                {"ball_id": b, "pos": {"x": str(b + 2), "y": "6"}, "vel": {"vx": vx, "vy": "0"},
                 "radius": "0.12", "restitution": e}
                for b in range(n_balls)
            ]
        rec = t1.base_scenario(sid, "PB-HO", ["0", "0", c], balls, g, ref)
        scenarios.append(wrap_v11(rec, 1, term))

    bowl_specs = [
        (f"{PREFIX}parabola-periodic-1", "1/3", "0.12", "0.012", "0.55", "0.45"),
        (f"{PREFIX}parabola-periodic-2", "1/5", "0.14", "0.0098", "0.45", "0.55"),
    ]
    for sid, c, x0s, y0s, vxs, vys in bowl_specs:
        evs, check, _ = t1.parabola_bowl_periodic(
            c, 6, x0=x0s, y0=y0s, vx=vxs, vy=vys, g="12"
        )
        ref = t1.mp_events_to_ref(evs)
        balls = [{"ball_id": 0, "pos": {"x": x0s, "y": y0s}, "vel": {"vx": vxs, "vy": vys},
                  "radius": "0.12", "restitution": "1"}]
        rec = t1.base_scenario(sid, "PB-HO", ["0", "0", c], balls, "12", ref,
                               {"non_dyadicity_check": check})
        scenarios.append(wrap_v11(rec, 1, "horizon"))

    g_mp = mp.mpf(12)
    graze_coeffs = {mp.mpf("0.5"): "1/6", mp.mpf("1"): "1/6", mp.mpf("2"): "1/5"}
    for idx, ratio in enumerate([mp.mpf("0.5"), mp.mpf("1"), mp.mpf("2")], start=1):
        sid = f"{PREFIX}graze-parabola-{idx}"
        coeff = graze_coeffs[ratio]
        graze = t1.construct_grazing(coeff, ratio, v_graze, g_mp)
        achieved2, err2 = t1.verify_grazing_ratio(coeff, graze["h"], graze["vx"], v_graze, g_mp, ratio)
        if err2 > mp.mpf("1e-30"):
            raise ValueError(f"{sid}: ratio verify failed")
        ref, _, _ = t1.grazing_reference_events(coeff, graze, g_mp, mp.mpf("3/5"), 4, ratio)
        extra = {
            "v_graze": {"value_hex": v_graze_hex, "value_mpf": mp.nstr(v_graze, 50),
                        "version": contact_version},
            "grazing_construction": {
                "target_ratio": mp.nstr(ratio, 35), "achieved_ratio": mp.nstr(achieved2, 35),
                "ratio_err": mp.nstr(err2, 35), "g1_classification": graze["g1_class"],
                "curve_coeff": coeff,
            },
        }
        balls = [{"ball_id": 0, "pos": {"x": "0", "y": mp.nstr(graze["h"], 50)},
                  "vel": {"vx": mp.nstr(graze["vx"], 50), "vy": "0"}, "radius": "0.12",
                  "restitution": "3/5"}]
        rec = t1.base_scenario(sid, "PB-HO", ["0", "0", coeff], balls, "12", ref, extra)
        scenarios.append(wrap_v11(rec, 1, "settle"))

    return scenarios


def build_tier2_fresh() -> list[dict]:
    mp.mp.dps = WORKING_DPS
    scenarios: list[dict] = []
    segments = t2m.standard_bezier_segments()
    c1 = t2.validate_c1_piecewise(segments)

    settle_specs = [
        (f"{PREFIX}poly-settle-3", 3, "1/20", "6", "3/5", "0.55"),
        (f"{PREFIX}poly-settle-4", 4, "1/20", "6", "3/5", "0.55"),
        (f"{PREFIX}poly-settle-5", 5, "1/20", "6", "3/5", "0.55"),
        (f"{PREFIX}poly-settle-6", 6, "1/20", "6", "3/5", "0.55"),
    ]
    for sid, deg, lead, h, e, vx in settle_specs:
        coeffs = t2m.poly_coeffs(deg, lead)
        g = mp.mpf(12)
        regen = t2m.make_poly_regen(coeffs, 0, h, vx, 0, g, e, 12)
        evs = regen(WORKING_DPS)
        ref = t2m.mp_events_to_ref(evs)
        curve = {"curve_id": sid + "-curve", "family": "polynomial", "coeffs": coeffs,
                 "domain": ["0", "100"]}
        balls = [{"ball_id": 0, "pos": {"x": "0", "y": h}, "vel": {"vx": vx, "vy": "0"},
                  "radius": "0.12", "restitution": e}]
        rec = t2m.base_scenario(sid, "POLY-HO", curve, balls, "12", ref)
        scenarios.append(wrap_v11(rec, 2, "settle"))

    for sid, deg in [(f"{PREFIX}poly-periodic-1", 4), (f"{PREFIX}poly-periodic-2", 6)]:
        lead = "1/6" if deg == 4 else "1/10"
        coeffs = t2m.poly_coeffs(deg, lead)
        c = mp.mpf(lead)
        g = mp.mpf(12)
        x0, y0 = mp.mpf("0.18"), c * mp.mpf("0.18") ** deg
        vx, vy = mp.mpf("0.42"), mp.mpf("0.38")
        two_cg = 2 * c * g
        period_expr = f"2*pi/sqrt({mp.nstr(two_cg, 50)})" if deg == 4 else f"pi/sqrt({mp.nstr(two_cg, 50)})"
        period_val = (2 * mp.pi / mp.sqrt(two_cg)) if deg == 4 else (mp.pi / mp.sqrt(two_cg))
        check = t2m.non_dyadic_check(period_expr, period_val)

        def regen(dps: int, cc=coeffs, x_loc=x0, y_loc=y0, vx_loc=vx, vy_loc=vy) -> list:
            mp.mp.dps = dps
            return t2.simulate(cc, x_loc, y_loc, vx_loc, vy_loc, g, mp.mpf(1), 8)

        evs = regen(WORKING_DPS)
        ref = t2m.mp_events_to_ref(evs)
        curve = {"curve_id": sid + "-curve", "family": "polynomial", "coeffs": coeffs,
                 "domain": ["0", "100"]}
        balls = [{"ball_id": 0, "pos": {"x": mp.nstr(x0, 50), "y": mp.nstr(y0, 50)},
                  "vel": {"vx": mp.nstr(vx, 50), "vy": mp.nstr(vy, 50)}, "radius": "0.12",
                  "restitution": "1"}]
        rec = t2m.base_scenario(sid, "POLY-HO", curve, balls, "12", ref,
                                {"non_dyadicity_check": check})
        scenarios.append(wrap_v11(rec, 2, "horizon"))

    qc_specs = [
        (f"{PREFIX}poly-quasichaotic-1", t2m.poly_coeffs(4, "1/20"), "vy", [("7", "0.35", "1.05")]),
        (f"{PREFIX}poly-quasichaotic-2", ["0", "0", "0", "0", "1/20", "1/8000"], "vy",
         [("7", "0.35", "1.05")]),
        (f"{PREFIX}poly-quasichaotic-3", t2m.poly_coeffs(6, "1/40"), "vy", [("5", "0.32", "1.15")]),
        (f"{PREFIX}poly-quasichaotic-4", t2m.poly_coeffs(6, "1/40"), "vy", [("6", "0.38", "1.05")]),
    ]
    for sid, coeffs, component, candidates in qc_specs:
        y0, vx, vy, cert = t2m.find_quasi_chaotic_params(coeffs, component, candidates, search=True)
        g, e = mp.mpf(12), mp.mpf("0.92")
        regen = t2m.make_poly_regen(coeffs, 0, y0, vx, vy, g, e, 25)
        evs = regen(WORKING_DPS)
        ref = t2m.mp_events_to_ref(evs)
        curve = {"curve_id": sid + "-curve", "family": "polynomial", "coeffs": coeffs,
                 "domain": ["0", "100"]}
        balls = [{"ball_id": 0, "pos": {"x": "0", "y": y0}, "vel": {"vx": vx, "vy": vy},
                  "radius": "0.12", "restitution": "0.92"}]
        rec = t2m.base_scenario(sid, "POLY-HO", curve, balls, "12", ref,
                                {"sensitivity_certificate": cert})
        scenarios.append(wrap_v11(rec, 2, "cap"))

    bezier_settle = [
        (f"{PREFIX}bezier-settle-1", ["1.2"], "0.55", "0", "3/5", 30),
        (f"{PREFIX}bezier-settle-2", ["1.2", "3.5"], "0.55", "0", "3/5", 30),
        (f"{PREFIX}bezier-settle-3", ["1.2", "3.5", "0.6"], "0.55", "0", "3/5", 30),
    ]
    for sid, x_positions, vx_s, vy_s, e_s, n_events in bezier_settle:
        g, e = mp.mpf(12), mp.mpf(e_s)
        vx, vy = mp.mpf(vx_s), mp.mpf(vy_s)
        n_balls = len(x_positions)
        if n_balls == 1:
            regen = t2m.make_bezier_regen(segments, mp.mpf(x_positions[0]), mp.mpf(3.5), vx, vy, g, e, n_events)
            evs = regen(WORKING_DPS)
            ref = t2m.mp_events_to_ref(evs)
            balls = [{"ball_id": 0, "pos": {"x": x_positions[0], "y": "3.5"},
                      "vel": {"vx": vx_s, "vy": vy_s}, "radius": "0.12", "restitution": e_s}]
        else:
            per_ball = []
            for b, x_s in enumerate(x_positions):
                evs_b = t2m.make_bezier_regen(segments, mp.mpf(x_s), mp.mpf(3.5), vx, vy, g, e, n_events)(WORKING_DPS)
                per_ball.append([(ev[0], ev[1], ev[2], b) for ev in evs_b])
            ref = t2m.merge_tb1(per_ball, n_events * n_balls)
            balls = [
                {"ball_id": b, "pos": {"x": x_s, "y": "3.5"}, "vel": {"vx": vx_s, "vy": vy_s},
                 "radius": "0.12", "restitution": e_s}
                for b, x_s in enumerate(x_positions)
            ]
        curve = {"curve_id": sid + "-curve", "family": "piecewise-bezier", "segments": segments,
                 "domain": ["0", "4"]}
        rec = t2m.base_scenario(sid, "BEZ-HO", curve, balls, "12", ref, {"c1_validation": c1})
        scenarios.append(wrap_v11(rec, 2, "settle"))

    bezier_periodic_specs = [
        (f"{PREFIX}bezier-periodic-1", mp.mpf("0.38"), mp.mpf("0.28"), "sqrt(11)"),
        (f"{PREFIX}bezier-periodic-2", mp.mpf("0.33"), mp.mpf("0.32"), "sqrt(13)"),
    ]
    period_vals = {"sqrt(11)": mp.sqrt(11), "sqrt(13)": mp.sqrt(13)}
    for sid, vx, vy, period_expr in bezier_periodic_specs:
        period_val = period_vals[period_expr]
        check = t2m.non_dyadic_check(period_expr, period_val)
        g = mp.mpf(12)
        regen = t2m.make_bezier_regen(segments, mp.mpf(1.2), mp.mpf(2.2), vx, vy, g, mp.mpf(1), 8)
        evs = regen(WORKING_DPS)
        ref = t2m.mp_events_to_ref(evs)
        curve = {"curve_id": sid + "-curve", "family": "piecewise-bezier", "segments": segments,
                 "domain": ["0", "4"]}
        balls = [{"ball_id": 0, "pos": {"x": "1.2", "y": "2.2"},
                  "vel": {"vx": mp.nstr(vx, 50), "vy": mp.nstr(vy, 50)}, "radius": "0.12",
                  "restitution": "1"}]
        rec = t2m.base_scenario(sid, "BEZ-HO", curve, balls, "12", ref,
                                {"non_dyadicity_check": check, "c1_validation": c1})
        scenarios.append(wrap_v11(rec, 2, "horizon"))

    coeffs = ["0", "0", "0", "1/180", "1/3"]
    h_s, vx_s, vy_s = "0.048", "4.2", "0.18"
    g, e = mp.mpf(12), mp.mpf("3/5")
    regen = t2m.make_poly_regen(coeffs, 0, h_s, vx_s, vy_s, g, e, 5)
    disc = t2.poly_discriminant_at_first_contact(coeffs, 0, h_s, vx_s, vy_s, g)
    if abs(disc) > mp.mpf("1e-6"):
        raise ValueError(f"double-root cert failed: |disc|={mp.nstr(abs(disc), 20)}")
    evs = regen(WORKING_DPS)
    ref = t2m.mp_events_to_ref(evs)
    disc_info = {"discriminant_50_digits": mp.nstr(disc, 50), "abs_disc": mp.nstr(abs(disc), 50)}
    curve = {"curve_id": f"{PREFIX}poly-double-root-1-curve", "family": "polynomial",
             "coeffs": coeffs, "domain": ["0", "100"]}
    balls = [{"ball_id": 0, "pos": {"x": "0", "y": h_s}, "vel": {"vx": vx_s, "vy": vy_s},
              "radius": "0.12", "restitution": "3/5"}]
    rec = t2m.base_scenario(f"{PREFIX}poly-double-root-1", "POLY-HO", curve, balls, "12", ref,
                            {"double_root_certificate": disc_info})
    scenarios.append(wrap_v11(rec, 2, "settle"))

    return scenarios


def concentration_ratios(scenario_ids: list[str]) -> dict[str, str]:
    counts = {"flat": 0, "parabola": 0, "deg3-6": 0, "bezier": 0}
    for sid in scenario_ids:
        if "-flat-" in sid:
            counts["flat"] += 1
        elif "-parabola-" in sid or "-graze-parabola-" in sid:
            counts["parabola"] += 1
        elif "-poly-" in sid:
            counts["deg3-6"] += 1
        elif "-bezier-" in sid:
            counts["bezier"] += 1
    total = len(scenario_ids)
    return {k: f"{v}/{total} ({100.0 * v / total:.4f}%)" for k, v in counts.items()}


def update_lock(manifest_entries: list[dict]) -> None:
    manifest = {
        "schema_version": "1.1",
        "description": "Corpus-B gate-bearing held-out: 33 HOB-* fixtures (I-003-T5).",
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
        "lock_version": "2",
        "calibration_count": 3,
        "heldout_count": len(manifest_entries),
        "heldout_manifest_sha256": manifest_hash,
        "note": "Corpus-B locked (I-003-T5). Held-out readable only when BOUNCE_HELDOUT_LOCK=1.",
    }
    with open(SPLIT_LOCK_PATH, "w", newline="\n") as handle:
        json.dump(lock, handle, indent=2, sort_keys=True)
        handle.write("\n")


def print_cell_map() -> None:
    print("cell_to_scenario_id_map (33 rows):")
    for cell, sid, tier, term in CELL_MAP:
        print(f"  {cell:20s} -> {sid:30s} tier={tier} termination={term}")


def print_d4_checks(checks: dict) -> None:
    print("D4-scene constructive checks:")
    print(f"  even_coeffs={checks['even_coeffs']}")
    print(f"  leading_a_positive={checks['leading_a_positive']}")
    print(f"  s_gt_2r={checks['s_gt_2r']}")
    for row in checks["clearances"]:
        print(f"  clearance ball x={row['x']}: {row['clearance']} pass={row['pass']}")
    print("  five (x,y) pairs:")
    for x, y in checks["positions"]:
        print(f"    ({x}, {y})")
    print("  TB-1 merge: independent per-ball Tier-1 sequences merged ascending t then ball_id")


def main() -> int:
    print_cell_map()
    v_graze, contact_version, v_graze_hex = t1.read_v_graze()
    remove_corpus_a_fixtures()

    scenarios = build_tier1_fresh(v_graze, contact_version, v_graze_hex)
    scenarios.extend(build_tier2_fresh())
    d4_record, d4_checks = build_d4_scene(v_graze, contact_version, v_graze_hex)
    scenarios.append(d4_record)

    if len(scenarios) != 33:
        print(f"mint-corpus-b-FAILED: expected 33, got {len(scenarios)}")
        return 1

    manifest_entries = []
    for record in scenarios:
        path = write_scenario(record)
        digest = sha256_file(path)
        manifest_entries.append({"scenario_id": record["scenario_id"], "sha256": digest})
        print(f"wrote {os.path.relpath(path, REPO_ROOT)} sha256={digest}")

    update_lock(manifest_entries)
    ids = [e["scenario_id"] for e in manifest_entries]
    ratios = concentration_ratios(ids)
    print("concentration_ratios:")
    for fam, ratio in ratios.items():
        print(f"  {fam}: {ratio}")
        pct = float(ratio.split("(")[1].rstrip("%)"))
        if pct > 50.0:
            print(f"mint-corpus-b-FAILED: concentration cap exceeded for {fam}")
            return 1

    print_d4_checks(d4_checks)
    print("mint-corpus-b-ok 33")
    return 0


if __name__ == "__main__":
    sys.exit(main())
