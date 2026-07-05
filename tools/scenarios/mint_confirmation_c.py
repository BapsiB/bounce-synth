#!/usr/bin/env python3
"""I-003-T10: mint confirmation-C (8 fresh HOB3-* elastic fixtures); archive exposed HOB2-17.

Law 1: pinned venv / refsim/CAS only — no C++ engine binary.
PREREG v2.8 S3 / Director decision 19(a) size=8.
"""
from __future__ import annotations

import hashlib
import json
import os
import shutil
import subprocess
import sys

import mpmath as mp

REPO_ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
HELDOUT_DIR = os.path.join(REPO_ROOT, "data", "scenarios", "heldout")
RETIRED_EXPOSED_DIR = os.path.join(
    REPO_ROOT, "data", "scenarios", "heldout_retired_exposed_p1a"
)
MANIFEST_PATH = os.path.join(HELDOUT_DIR, "MANIFEST.json")
SPLIT_LOCK_PATH = os.path.join(REPO_ROOT, "data", "scenarios", "split-lock.json")
WORKING_DPS = 55
HORIZON = 200
TOL = mp.mpf("1e-9")
SCHEMA_VERSION = "1.1"
PREFIX = "HOB3-"

sys.path.insert(0, os.path.join(REPO_ROOT, "tools", "refsim"))
sys.path.insert(0, os.path.join(REPO_ROOT, "tools", "scenarios"))

import mint_bezier_r1 as bez  # noqa: E402
import mint_tier1_heldout as t1  # noqa: E402
import mint_tier2_heldout as t2m  # noqa: E402
import tier2_refsim as t2  # noqa: E402

# Fresh parameters — materially distinct from live HOB2, archived HO/HOB, retired.
FLAT_MULTI = {
    "h": "4.5",
    "g": "14",
    "vx": "19/29",
    "period_expr": "sqrt(43)",
    "radius": "0.12",
    "n_balls": 2,
}
GRAZE_SPECS = [
    ("HOB3-graze-parabola-1", mp.mpf("1"), "1/9"),
    ("HOB3-graze-parabola-2", mp.mpf("2"), "3/11"),
]
DOUBLE_ROOT = {
    "coeffs": ["0", "0", "0", "1/220", "1/5"],
    "h": "0.025",
    "vx": "4.1",
    "vy": "0.03",
    "g": "10",
}
POLY_PERIODICS = [
    ("HOB3-poly-periodic-1", 4, "1/5", "0.18", "0.42", "0.33"),
    ("HOB3-poly-periodic-2", 6, "1/11", "0.18", "0.42", "0.33"),
]
PARABOLA_PERIODIC = {
    "coeff": "4/15",
    "x0": "0.17",
    "y0": "0.014",
    "vx": "0.45",
    "vy": "0.36",
    "g": "11",
    "radius": "0.12",
}
BEZIER_PERIODIC = {
    "segments": [{"kind": "quadratic", "control": [[0, 3.8], [6.5, 0], [13, 3.8]]}],
    "x0": "1.3",
    "y0": "3.2",
    "vx": "0.33",
    "vy": "0.23",
    "g": "12",
    "period_expr": "sqrt(47)",
    "kappa_min_derivation": (
        "κ_min = min_{s∈[0,1]}|κ(s)| on the concave quadratic bowl arc with controls "
        "(0,3.8),(6.5,0),(13,3.8); evaluated at 65 uniform samples in s."
    ),
}

COMPARE_DIRS = [
    HELDOUT_DIR,
    os.path.join(REPO_ROOT, "data", "scenarios", "heldout_damping"),
    os.path.join(REPO_ROOT, "data", "scenarios", "heldout_retired_numerics"),
    os.path.join(REPO_ROOT, "data", "scenarios", "heldout_corpus_A"),
    RETIRED_EXPOSED_DIR,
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


def load_json(path: str) -> dict:
    with open(path, encoding="utf-8") as handle:
        return json.load(handle)


def write_json(path: str, obj: dict) -> None:
    with open(path, "w", newline="\n") as handle:
        json.dump(obj, handle, indent=2, sort_keys=True)
        handle.write("\n")


def set_domain_from_reference(record: dict, pad_fraction: str = "1/10") -> None:
    xs = [mp.mpf(str(event["contact"]["x"])) for event in record["reference_events"]]
    if not xs:
        return
    lo_x, hi_x = min(xs), max(xs)
    span = hi_x - lo_x
    pad = span * mp.mpf(pad_fraction) if span > 0 else mp.mpf(1)
    record["curve"]["domain"] = [mp.nstr(lo_x - pad, 50), mp.nstr(hi_x + pad, 50)]


def wrap_horizon(record: dict, tier: int, n_events: int = HORIZON) -> dict:
    record["schema_version"] = SCHEMA_VERSION
    record["provenance_tier"] = tier
    record["reference_termination"] = {"mode": "horizon", "n_events": n_events}
    record["provenance"]["tier"] = tier
    return record


def parse_sqrt_period(period_expr: str) -> mp.mpf:
    if period_expr.startswith("sqrt(") and period_expr.endswith(")"):
        return mp.sqrt(mp.mpf(period_expr[5:-1]))
    return mp.mpf(period_expr)


def body_tuple(record: dict) -> tuple:
    """Canonical parameter fingerprint for freshness assertions."""
    curve = record["curve"]
    balls = tuple(
        (
            int(b["ball_id"]),
            str(b["pos"]["x"]),
            str(b["pos"]["y"]),
            str(b["vel"]["vx"]),
            str(b["vel"]["vy"]),
            str(b["radius"]),
            str(b["restitution"]),
        )
        for b in record["initial_state"]
    )
    if curve["family"] == "polynomial":
        shape = ("polynomial", tuple(curve["coeffs"]))
    else:
        segs = tuple(
            (seg["kind"], tuple(tuple(p) for p in seg["control"]))
            for seg in curve["segments"]
        )
        shape = ("piecewise-bezier", segs)
    return (shape, str(record["physics"]["gravity"]), balls)


def collect_existing_tuples() -> dict[str, tuple]:
    out: dict[str, tuple] = {}
    for d in COMPARE_DIRS:
        if not os.path.isdir(d):
            continue
        for name in os.listdir(d):
            if not name.endswith(".json") or name == "MANIFEST.json":
                continue
            path = os.path.join(d, name)
            try:
                rec = load_json(path)
            except Exception:
                continue
            if not isinstance(rec, dict) or "scenario_id" not in rec:
                continue
            if "initial_state" not in rec or "curve" not in rec:
                continue
            out[rec["scenario_id"]] = body_tuple(rec)
    return out


def assert_fresh(record: dict, existing: dict[str, tuple]) -> None:
    tup = body_tuple(record)
    for sid, other in existing.items():
        if other == tup:
            raise RuntimeError(
                f"{record['scenario_id']} parameter tuple matches existing {sid}"
            )
    print(f"freshness PASS {record['scenario_id']} (≠ {len(existing)} existing bodies)")


def assert_no_byte_match(new_paths: list[str]) -> None:
    for new_path in new_paths:
        new_bytes = open(new_path, "rb").read()
        new_name = os.path.basename(new_path)
        for d in COMPARE_DIRS:
            if not os.path.isdir(d):
                continue
            for name in os.listdir(d):
                if not name.endswith(".json") or name == "MANIFEST.json":
                    continue
                other = os.path.join(d, name)
                if os.path.abspath(other) == os.path.abspath(new_path):
                    continue
                if open(other, "rb").read() == new_bytes:
                    raise RuntimeError(f"{new_path} byte-matches {other}")
        print(f"no-byte-match ok for {new_name}")


def archive_exposed_hob2() -> list[str]:
    """Move 17 HOB2 fixtures + freeze pre-move MANIFEST into retired archive."""
    os.makedirs(RETIRED_EXPOSED_DIR, exist_ok=True)
    archived_already = sorted(
        n
        for n in os.listdir(RETIRED_EXPOSED_DIR)
        if n.startswith("HOB2-") and n.endswith(".json")
    )
    hob2_live = sorted(
        n for n in os.listdir(HELDOUT_DIR) if n.startswith("HOB2-") and n.endswith(".json")
    )
    if len(archived_already) == 17 and not hob2_live:
        # Idempotent re-entry after a partial mint failure.
        pre_manifest_path = os.path.join(RETIRED_EXPOSED_DIR, "MANIFEST.json")
        if not os.path.isfile(pre_manifest_path):
            raise RuntimeError("archive dir has HOB2 but missing frozen MANIFEST")
        pre_sha = sha256_file(pre_manifest_path)
        print(f"archive already complete (17); MANIFEST sha256={pre_sha}")
        return [n[:-5] for n in archived_already]

    pre_manifest = load_json(MANIFEST_PATH)
    pre_manifest_path = os.path.join(RETIRED_EXPOSED_DIR, "MANIFEST.json")
    write_json(pre_manifest_path, pre_manifest)
    pre_sha = sha256_file(pre_manifest_path)
    print(f"archive pre-move MANIFEST sha256={pre_sha}")

    if len(hob2_live) != 17:
        raise RuntimeError(f"expected 17 HOB2 fixtures to archive, found {len(hob2_live)}")
    ids = []
    for name in hob2_live:
        src = os.path.join(HELDOUT_DIR, name)
        dst = os.path.join(RETIRED_EXPOSED_DIR, name)
        shutil.move(src, dst)
        ids.append(name[:-5])
        print(f"archived {name} -> heldout_retired_exposed_p1a/")
    leftover = [
        n for n in os.listdir(HELDOUT_DIR) if n.startswith("HOB2-") and n.endswith(".json")
    ]
    if leftover:
        raise RuntimeError(f"HOB2 still in heldout/: {leftover}")
    print(f"ARCHIVE_OK count={len(ids)}")
    return ids


def mint_flat_periodic() -> dict:
    mp.mp.dps = WORKING_DPS
    p = FLAT_MULTI
    h, g, vx = mp.mpf(p["h"]), mp.mpf(p["g"]), mp.mpf(p["vx"])
    period_expr = p["period_expr"]
    period_val = parse_sqrt_period(period_expr)
    n_balls = int(p["n_balls"])
    evs, check, _ = t1.flat_periodic_events(h, g, vx, HORIZON, period_expr, period_val)
    if len(evs) != HORIZON:
        raise RuntimeError(f"flat: expected {HORIZON} single-ball events, got {len(evs)}")
    # TB-1 concurrent merge: identical periods, offset x by ball_id+3 (corpus-B′ pattern).
    per_ball = []
    for b in range(n_balls):
        per_ball.append([(ev[0], ev[1] + mp.mpf(b + 3), ev[2], b) for ev in evs])
    merged = []
    for ball_events in per_ball:
        merged.extend(ball_events)
    merged.sort(key=lambda item: (item[0], item[3]))
    ref = []
    for seq, (t, x, y, ball_id) in enumerate(merged[:HORIZON]):
        ref.append(
            {
                "seq": seq,
                "t": mp.nstr(t, 50),
                "ball_id": ball_id,
                "contact": {"x": mp.nstr(x, 50), "y": mp.nstr(y, 50)},
                "tier": 1,
            }
        )
    balls = [
        {
            "ball_id": b,
            "pos": {"x": str(b + 3), "y": mp.nstr(h, 50)},
            "vel": {"vx": mp.nstr(vx, 50), "vy": "0"},
            "radius": p["radius"],
            "restitution": "1",
        }
        for b in range(n_balls)
    ]
    sid = PREFIX + "flat-periodic-1"
    rec = t1.base_scenario(
        sid,
        "FL-HO",
        ["0"],
        balls,
        mp.nstr(g, 50),
        ref,
        {
            "non_dyadicity_check": check,
            "parameter_tuple": {
                "h": p["h"],
                "g": p["g"],
                "vx": p["vx"],
                "period": period_expr,
                "n_balls": n_balls,
            },
        },
    )
    wrapped = wrap_horizon(rec, 1)
    set_domain_from_reference(wrapped)
    path = os.path.join(HELDOUT_DIR, sid + ".json")
    write_json(path, wrapped)
    digest = sha256_file(path)
    print(
        f"MINT {sid}: n_events={len(ref)} term=horizon-200 n_balls={n_balls} "
        f"sha256={digest}"
    )
    return {
        "scenario_id": sid,
        "sha256": digest,
        "path": path,
        "n_ref": len(ref),
        "tier": 1,
        "termination": wrapped["reference_termination"],
        "record": wrapped,
    }


def mint_graze(
    sid: str,
    ratio: mp.mpf,
    coeff: str,
    v_graze: mp.mpf,
    contact_version: str,
    v_graze_hex: str,
) -> dict:
    mp.mp.dps = WORKING_DPS
    g_mp = mp.mpf(12)
    graze = t1.construct_grazing(coeff, ratio, v_graze, g_mp)
    achieved, err = t1.verify_grazing_ratio(
        coeff, graze["h"], graze["vx"], v_graze, g_mp, ratio
    )
    if err > mp.mpf("1e-30"):
        raise RuntimeError(f"{sid}: ratio verify failed err={err}")

    def regen(dps: int):
        return t1.simulate_mp(
            ["0", "0", coeff],
            0,
            graze["h"],
            graze["vx"],
            0,
            g_mp,
            mp.mpf(1),
            HORIZON,
            dps=dps,
        )

    t_cf, x_cf, y_cf = t1.closed_parabola_first_contact(
        coeff, graze["h"], graze["vx"], mp.mpf(0), g_mp, WORKING_DPS
    )
    raw = regen(WORKING_DPS)
    if len(raw) != HORIZON:
        raise RuntimeError(f"{sid}: expected {HORIZON} events, got {len(raw)}")
    resid0 = max(abs(raw[0][0] - t_cf), abs(raw[0][1] - x_cf), abs(raw[0][2] - y_cf))
    worst = None
    if ratio == mp.mpf("1"):
        if resid0 > mp.mpf("1e-15"):
            raise RuntimeError(f"{sid}: closed-form residual {resid0} too large")
    else:
        worst = t1.dual_precision_check(regen)
    ref = t1.mp_events_to_ref(raw)
    extra = {
        "v_graze": {
            "value_hex": v_graze_hex,
            "value_mpf": mp.nstr(v_graze, 50),
            "version": contact_version,
        },
        "grazing_construction": {
            "target_ratio": mp.nstr(ratio, 35),
            "achieved_ratio": mp.nstr(achieved, 35),
            "ratio_err": mp.nstr(err, 35),
            "g1_classification": graze["g1_class"],
            "curve_coeff": coeff,
            "vn": mp.nstr(graze["vn"], 50),
            "contact_seq_index": 0,
            "first_contact_closed_form_residual": mp.nstr(resid0, 35),
            "dual_precision_worst_digits": worst,
        },
    }
    if ratio == mp.mpf("1"):
        extra["g1_oracle_classification"] = graze["g1_class"]
    balls = [
        {
            "ball_id": 0,
            "pos": {"x": "0", "y": mp.nstr(graze["h"], 50)},
            "vel": {"vx": mp.nstr(graze["vx"], 50), "vy": "0"},
            "radius": "0.12",
            "restitution": "1",
        }
    ]
    rec = t1.base_scenario(sid, "PB-HO", ["0", "0", coeff], balls, "12", ref, extra)
    rec["verification"]["residual_max"] = mp.nstr(resid0, 35)
    wrapped = wrap_horizon(rec, 1)
    set_domain_from_reference(wrapped)
    path = os.path.join(HELDOUT_DIR, sid + ".json")
    write_json(path, wrapped)
    digest = sha256_file(path)
    print(
        f"MINT {sid}: ratio={mp.nstr(ratio, 10)} coeff={coeff} n_events={len(ref)} "
        f"term=horizon-200 dual={worst} sha256={digest}"
    )
    return {
        "scenario_id": sid,
        "sha256": digest,
        "path": path,
        "n_ref": len(ref),
        "tier": 1,
        "termination": wrapped["reference_termination"],
        "record": wrapped,
    }


def mint_double_root() -> dict:
    mp.mp.dps = WORKING_DPS
    sid = PREFIX + "poly-double-root-1"
    coeffs = DOUBLE_ROOT["coeffs"]
    h_s, vx_s, vy_s, g_s = (
        DOUBLE_ROOT["h"],
        DOUBLE_ROOT["vx"],
        DOUBLE_ROOT["vy"],
        DOUBLE_ROOT["g"],
    )
    g = mp.mpf(g_s)
    disc = t2.poly_discriminant_at_first_contact(coeffs, 0, h_s, vx_s, vy_s, g)
    abs_disc = abs(disc)
    if abs_disc > mp.mpf("1e-6"):
        raise RuntimeError(f"double-root |Δ|={mp.nstr(abs_disc, 20)} > 1e-6")
    disc_real = mp.re(disc) if isinstance(disc, mp.mpc) else disc

    def regen(dps: int):
        mp.mp.dps = dps
        return t2.simulate(coeffs, 0, h_s, vx_s, vy_s, g, mp.mpf(1), HORIZON)

    worst = t2.dual_precision_worst(regen)
    if worst < 45:
        raise RuntimeError(f"double-root dual-precision failed: {worst}")
    evs = regen(WORKING_DPS)
    if len(evs) != HORIZON:
        raise RuntimeError(f"double-root: expected {HORIZON}, got {len(evs)}")
    ref = t2m.mp_events_to_ref(evs)
    disc_info = {
        "discriminant_50_digits": mp.nstr(disc_real, 50),
        "abs_disc": mp.nstr(abs_disc, 50),
        "contact_seq_index": 0,
        "dual_precision_worst_digits": worst,
    }
    curve = {
        "curve_id": sid + "-curve",
        "family": "polynomial",
        "coeffs": coeffs,
        "domain": ["0", "100"],
    }
    balls = [
        {
            "ball_id": 0,
            "pos": {"x": "0", "y": h_s},
            "vel": {"vx": vx_s, "vy": vy_s},
            "radius": "0.12",
            "restitution": "1",
        }
    ]
    rec = t2m.base_scenario(
        sid, "POLY-HO", curve, balls, g_s, ref, {"double_root_certificate": disc_info}
    )
    wrapped = wrap_horizon(rec, 2)
    set_domain_from_reference(wrapped)
    path = os.path.join(HELDOUT_DIR, sid + ".json")
    write_json(path, wrapped)
    digest = sha256_file(path)
    print(
        f"MINT {sid}: |Δ|={mp.nstr(abs_disc, 20)} n_events={len(ref)} "
        f"term=horizon-200 dual={worst} sha256={digest}"
    )
    return {
        "scenario_id": sid,
        "sha256": digest,
        "path": path,
        "n_ref": len(ref),
        "tier": 2,
        "termination": wrapped["reference_termination"],
        "record": wrapped,
    }


def mint_poly_periodic(
    sid: str, degree: int, lead: str, x0_s: str, vx_s: str, vy_s: str
) -> dict:
    mp.mp.dps = WORKING_DPS
    coeffs = t2m.poly_coeffs(degree, lead)
    c = mp.mpf(lead)
    g_s = "10"
    x0 = mp.mpf(x0_s)
    y0 = c * x0**degree
    y0_s = mp.nstr(y0, 50)
    vx, vy = mp.mpf(vx_s), mp.mpf(vy_s)
    two_cg = 2 * c * mp.mpf(g_s)
    if degree == 4:
        period_expr = f"2*pi/sqrt({mp.nstr(two_cg, 50)})"
        period_val = 2 * mp.pi / mp.sqrt(two_cg)
    else:
        period_expr = f"pi/sqrt({mp.nstr(two_cg, 50)})"
        period_val = mp.pi / mp.sqrt(two_cg)
    check = t2m.non_dyadic_check(period_expr, period_val)

    def regen(dps: int):
        # Reconstruct ICs from strings at the target dps (avoids stale mpf pollution).
        mp.mp.dps = dps
        c_loc = mp.mpf(lead)
        x_loc = mp.mpf(x0_s)
        y_loc = c_loc * x_loc**degree
        return t2.simulate(
            coeffs,
            x_loc,
            y_loc,
            mp.mpf(vx_s),
            mp.mpf(vy_s),
            mp.mpf(g_s),
            mp.mpf(1),
            HORIZON,
        )

    worst = t2.dual_precision_worst(regen)
    if worst < 45:
        raise RuntimeError(f"{sid}: dual-precision failed: {worst}")
    mp.mp.dps = WORKING_DPS
    evs = regen(WORKING_DPS)
    if len(evs) != HORIZON:
        raise RuntimeError(f"{sid}: expected {HORIZON}, got {len(evs)}")
    ref = t2m.mp_events_to_ref(evs)
    curve = {
        "curve_id": sid + "-curve",
        "family": "polynomial",
        "coeffs": coeffs,
        "domain": ["0", "100"],
    }
    balls = [
        {
            "ball_id": 0,
            "pos": {"x": x0_s, "y": y0_s},
            "vel": {"vx": vx_s, "vy": vy_s},
            "radius": "0.1",
            "restitution": "1",
        }
    ]
    rec = t2m.base_scenario(
        sid,
        "POLY-HO",
        curve,
        balls,
        g_s,
        ref,
        {
            "non_dyadicity_check": check,
            "convergence_worst_digits": worst,
            "parameter_tuple": {
                "degree": degree,
                "lead": lead,
                "x0": x0_s,
                "vx": vx_s,
                "vy": vy_s,
            },
        },
    )
    wrapped = wrap_horizon(rec, 2)
    set_domain_from_reference(wrapped)
    path = os.path.join(HELDOUT_DIR, sid + ".json")
    write_json(path, wrapped)
    digest = sha256_file(path)
    print(
        f"MINT {sid}: deg={degree} lead={lead} n_events={len(ref)} "
        f"term=horizon-200 dual={worst} sha256={digest}"
    )
    return {
        "scenario_id": sid,
        "sha256": digest,
        "path": path,
        "n_ref": len(ref),
        "tier": 2,
        "termination": wrapped["reference_termination"],
        "record": wrapped,
    }


def mint_bezier_periodic() -> dict:
    mp.mp.dps = WORKING_DPS
    p = BEZIER_PERIODIC
    sid = PREFIX + "bezier-periodic-1"
    segments = p["segments"]
    c1 = t2.validate_c1_piecewise(segments)
    if not c1["ok"]:
        raise RuntimeError(f"{sid}: C1 validation failed")
    kappa_mins = [bez.min_curvature_on_segment(seg) for seg in segments]
    kappa_min = min(kappa_mins)
    if kappa_min <= 0:
        raise RuntimeError(f"{sid}: non-positive κ_min")
    regen = t2m.make_bezier_regen(
        segments,
        mp.mpf(p["x0"]),
        mp.mpf(p["y0"]),
        mp.mpf(p["vx"]),
        mp.mpf(p["vy"]),
        mp.mpf(p["g"]),
        mp.mpf(1),
        HORIZON,
    )
    evs = regen(WORKING_DPS)
    if len(evs) != HORIZON:
        raise RuntimeError(f"{sid}: expected {HORIZON}, got {len(evs)}")
    worst = t2.dual_precision_worst(regen, dps_lo=55, dps_hi=56)
    if worst < 45:
        raise RuntimeError(f"{sid}: dual-precision failed: {worst}")
    period_expr = p["period_expr"]
    period_val = parse_sqrt_period(period_expr)
    check = t2m.non_dyadic_check(period_expr, period_val)
    ref = t2m.mp_events_to_ref(evs)
    for event in ref:
        xc = mp.mpf(str(event["contact"]["x"]))
        yc = mp.mpf(str(event["contact"]["y"]))
        seg_idx, s_hit = bez.find_s_for_contact(segments, xc, yc)
        kappa = bez.curvature_quad_segment(segments[seg_idx], s_hit)
        if kappa < kappa_min:
            raise RuntimeError(f"{sid}: contact curvature {kappa} < κ_min {kappa_min}")
    x_domain_lo = min(mp.mpf(str(pt[0])) for seg in segments for pt in seg["control"])
    x_domain_hi = max(mp.mpf(str(pt[0])) for seg in segments for pt in seg["control"])
    curve = {
        "curve_id": sid + "-curve",
        "family": "piecewise-bezier",
        "segments": segments,
        "domain": [mp.nstr(x_domain_lo, 50), mp.nstr(x_domain_hi, 50)],
    }
    balls = [
        {
            "ball_id": 0,
            "pos": {"x": p["x0"], "y": p["y0"]},
            "vel": {"vx": p["vx"], "vy": p["vy"]},
            "radius": "0.12",
            "restitution": "1",
        }
    ]
    rec = t2m.base_scenario(
        sid,
        "BEZ-HO",
        curve,
        balls,
        p["g"],
        ref,
        {
            "c1_validation": c1,
            "non_dyadicity_check": check,
            "convergence_worst_digits": worst,
            "parameter_tuple": {
                "x0": p["x0"],
                "y0": p["y0"],
                "vx": p["vx"],
                "vy": p["vy"],
                "g": p["g"],
                "period": period_expr,
            },
            "kappa_min": mp.nstr(kappa_min, 50),
            "kappa_min_derivation": p["kappa_min_derivation"],
            "reference_method": "refsim-cas-tier2-piecewise-bezier",
        },
    )
    wrapped = wrap_horizon(rec, 2)
    set_domain_from_reference(wrapped)
    path = os.path.join(HELDOUT_DIR, sid + ".json")
    write_json(path, wrapped)
    digest = sha256_file(path)
    print(
        f"MINT {sid}: n_events={len(ref)} term=horizon-200 C1=ok "
        f"kappa_min={mp.nstr(kappa_min, 20)} dual={worst} sha256={digest}"
    )
    return {
        "scenario_id": sid,
        "sha256": digest,
        "path": path,
        "n_ref": len(ref),
        "tier": 2,
        "termination": wrapped["reference_termination"],
        "record": wrapped,
    }


def mint_parabola_periodic() -> dict:
    mp.mp.dps = WORKING_DPS
    p = PARABOLA_PERIODIC
    sid = PREFIX + "parabola-periodic-1"
    evs, check, _ = t1.parabola_bowl_periodic(
        p["coeff"],
        HORIZON,
        x0=p["x0"],
        y0=p["y0"],
        vx=p["vx"],
        vy=p["vy"],
        g=p["g"],
    )
    if len(evs) != HORIZON:
        raise RuntimeError(f"{sid}: expected {HORIZON}, got {len(evs)}")
    ref = t1.mp_events_to_ref(evs)
    balls = [
        {
            "ball_id": 0,
            "pos": {"x": p["x0"], "y": p["y0"]},
            "vel": {"vx": p["vx"], "vy": p["vy"]},
            "radius": p["radius"],
            "restitution": "1",
        }
    ]
    rec = t1.base_scenario(
        sid,
        "PB-HO",
        ["0", "0", p["coeff"]],
        balls,
        p["g"],
        ref,
        {
            "non_dyadicity_check": check,
            "parameter_tuple": {
                "coeff": p["coeff"],
                "x0": p["x0"],
                "y0": p["y0"],
                "vx": p["vx"],
                "vy": p["vy"],
                "g": p["g"],
            },
        },
    )
    wrapped = wrap_horizon(rec, 1)
    set_domain_from_reference(wrapped)
    path = os.path.join(HELDOUT_DIR, sid + ".json")
    write_json(path, wrapped)
    digest = sha256_file(path)
    print(
        f"MINT {sid}: n_events={len(ref)} term=horizon-200 "
        f"coeff={p['coeff']} sha256={digest}"
    )
    return {
        "scenario_id": sid,
        "sha256": digest,
        "path": path,
        "n_ref": len(ref),
        "tier": 1,
        "termination": wrapped["reference_termination"],
        "record": wrapped,
    }


def write_manifest_and_lock(rows: list[dict]) -> str:
    if len(rows) != 8:
        raise RuntimeError(f"expected 8 rows, got {len(rows)}")
    entries = [
        {"scenario_id": r["scenario_id"], "sha256": r["sha256"]}
        for r in sorted(rows, key=lambda r: r["scenario_id"])
    ]
    for entry in entries:
        path = os.path.join(HELDOUT_DIR, entry["scenario_id"] + ".json")
        actual = sha256_file(path)
        if actual != entry["sha256"]:
            raise RuntimeError(f"digest mismatch {entry['scenario_id']}")
    manifest = {
        "schema_version": "1.1",
        "description": (
            "Confirmation-C gate-bearing held-out corpus (I-003-T10 / PREREG v2.8): "
            "exactly 8 fresh elastic HOB3-* fixtures (6 repair-stress + 2 smoke). "
            "Prior 17 HOB2 fixtures archived to heldout_retired_exposed_p1a/."
        ),
        "locked": True,
        "scenarios": entries,
    }
    write_json(MANIFEST_PATH, manifest)
    manifest_hash = sha256_file(MANIFEST_PATH)
    lock = {
        "schema_version": "1.1",
        "split_locked": True,
        "lock_version": "9",
        "calibration_count": 3,
        "heldout_count": 8,
        "heldout_manifest_sha256": manifest_hash,
        "note": (
            "PREREG v2.8 / I-003-T10 confirmation-C: 8 HOB3-* elastic fixtures; "
            "exposed HOB2-17 retired to heldout_retired_exposed_p1a/. "
            "Held-out readable only when BOUNCE_HELDOUT_LOCK=1."
        ),
    }
    write_json(SPLIT_LOCK_PATH, lock)
    print(f"MANIFEST sha256={manifest_hash} heldout_count=8 lock_version=9 locked=true")
    return manifest_hash


def main() -> int:
    mp.mp.dps = WORKING_DPS
    print(f"mpmath={mp.__version__} dps={mp.mp.dps} python={sys.version.split()[0]}")
    print(f"venv={sys.executable}")
    print(f"git_commit={git_commit()}")

    archived_ids = archive_exposed_hob2()
    print("archived_ids:", ",".join(archived_ids))

    expected_ids = [
        "HOB3-flat-periodic-1",
        "HOB3-graze-parabola-1",
        "HOB3-graze-parabola-2",
        "HOB3-poly-double-root-1",
        "HOB3-poly-periodic-1",
        "HOB3-poly-periodic-2",
        "HOB3-bezier-periodic-1",
        "HOB3-parabola-periodic-1",
    ]
    existing_hob3 = {
        sid: os.path.join(HELDOUT_DIR, sid + ".json")
        for sid in expected_ids
        if os.path.isfile(os.path.join(HELDOUT_DIR, sid + ".json"))
    }
    complete_prior = len(existing_hob3) == 8

    if not complete_prior:
        for name in list(os.listdir(HELDOUT_DIR)):
            if name.startswith("HOB3-") and name.endswith(".json"):
                os.remove(os.path.join(HELDOUT_DIR, name))
                print(f"cleared partial {name}")

    # Fingerprints after archive (+ clear of incomplete partials).
    existing = collect_existing_tuples()
    # When finalizing a complete prior mint, exclude self ids from the compare set.
    if complete_prior:
        for sid in expected_ids:
            existing.pop(sid, None)
    print(f"freshness corpus size={len(existing)}")

    v_graze, contact_version, v_graze_hex = t1.read_v_graze()
    print(
        f"v_graze_mpf={mp.nstr(v_graze, 50)} hex={v_graze_hex} version={contact_version}"
    )

    rows: list[dict] = []
    if complete_prior:
        print("finalize-only: all 8 HOB3 fixtures present; skip remint")
        for sid in expected_ids:
            path = os.path.join(HELDOUT_DIR, sid + ".json")
            rec = load_json(path)
            digest = sha256_file(path)
            rows.append(
                {
                    "scenario_id": sid,
                    "sha256": digest,
                    "path": path,
                    "n_ref": len(rec["reference_events"]),
                    "tier": rec["provenance_tier"],
                    "termination": rec["reference_termination"],
                    "record": rec,
                }
            )
            print(
                f"LOAD {sid}: n_events={len(rec['reference_events'])} "
                f"term={rec['reference_termination']} sha256={digest}"
            )
    else:
        mp.mp.dps = WORKING_DPS
        rows.append(mint_flat_periodic())
        mp.mp.dps = WORKING_DPS
        for sid, ratio, coeff in GRAZE_SPECS:
            rows.append(
                mint_graze(sid, ratio, coeff, v_graze, contact_version, v_graze_hex)
            )
            mp.mp.dps = WORKING_DPS
        rows.append(mint_double_root())
        mp.mp.dps = WORKING_DPS
        for sid, deg, lead, x0, vx, vy in POLY_PERIODICS:
            rows.append(mint_poly_periodic(sid, deg, lead, x0, vx, vy))
            mp.mp.dps = WORKING_DPS
        rows.append(mint_bezier_periodic())
        mp.mp.dps = WORKING_DPS
        rows.append(mint_parabola_periodic())

    for row in rows:
        assert_fresh(row["record"], existing)
        existing[row["scenario_id"]] = body_tuple(row["record"])

    paths = [r["path"] for r in rows]
    assert_no_byte_match(paths)

    # Drop in-memory records before lock write.
    for row in rows:
        row.pop("record", None)

    write_manifest_and_lock(rows)

    hob2_left = [
        n for n in os.listdir(HELDOUT_DIR) if n.startswith("HOB2-") and n.endswith(".json")
    ]
    hob3 = sorted(
        n for n in os.listdir(HELDOUT_DIR) if n.startswith("HOB3-") and n.endswith(".json")
    )
    if hob2_left:
        raise RuntimeError(f"HOB2 remain in heldout/: {hob2_left}")
    if len(hob3) != 8:
        raise RuntimeError(f"expected 8 HOB3 in heldout/, got {len(hob3)}")
    print("heldout HOB3 ids:", ",".join(n[:-5] for n in hob3))
    for row in rows:
        print(
            f"summary {row['scenario_id']}: n_events={row['n_ref']} "
            f"term={row['termination']} tier={row['tier']}"
        )
    print("mint-confirmation-c-ok fixtures=8")
    return 0


if __name__ == "__main__":
    sys.exit(main())
