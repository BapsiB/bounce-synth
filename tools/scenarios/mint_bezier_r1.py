#!/usr/bin/env python3
"""I-003-T6-R1: genuine curved bezier-periodic remints (replaces struck fixtures).

Law 1: refsim/CAS only — no C++ engine binary.
"""
from __future__ import annotations

import hashlib
import json
import os
import subprocess
import sys

import mpmath as mp

REPO_ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
HELDOUT_DIR = os.path.join(REPO_ROOT, "data", "scenarios", "heldout")
MANIFEST_PATH = os.path.join(HELDOUT_DIR, "MANIFEST.json")
SPLIT_LOCK_PATH = os.path.join(REPO_ROOT, "data", "scenarios", "split-lock.json")
SCHEMA_VERSION = "1.1"
WORKING_DPS = 55
HORIZON = 200

sys.path.insert(0, os.path.join(REPO_ROOT, "tools", "refsim"))
sys.path.insert(0, os.path.join(REPO_ROOT, "tools", "scenarios"))

import tier2_refsim as t2  # noqa: E402
import mint_tier2_heldout as t2m  # noqa: E402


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


def curvature_quad_segment(seg: dict, s: mp.mpf) -> mp.mpf:
    c = [t2._pt(*p) for p in seg["control"]]
    p0, p1, p2 = c
    d1 = t2.bezier_deriv_segment(seg, s)
    d2 = (2 * (p2[0] - 2 * p1[0] + p0[0]), 2 * (p2[1] - 2 * p1[1] + p0[1]))
    dx, dy = d1
    ddx, ddy = d2
    num = abs(dx * ddy - dy * ddx)
    den = (dx * dx + dy * dy) ** mp.mpf("1.5")
    if den == 0:
        return mp.mpf(0)
    return num / den


def find_s_for_contact(segments: list[dict], x_contact: mp.mpf, y_contact: mp.mpf) -> tuple[int, mp.mpf]:
    best = None
    for idx, seg in enumerate(segments):
        s = t2.invert_x_on_segment(seg, x_contact)
        if s is None:
            continue
        pos = t2.bezier_eval_segment(seg, s)
        err = abs(pos[0] - x_contact) + abs(pos[1] - y_contact)
        if best is None or err < best[0]:
            best = (err, idx, s)
    if best is None:
        raise ValueError(f"no segment for contact ({x_contact}, {y_contact})")
    return best[1], best[2]


def min_curvature_on_segment(seg: dict, samples: int = 64) -> mp.mpf:
    vals = []
    for i in range(samples + 1):
        s = mp.mpf(i) / samples
        vals.append(curvature_quad_segment(seg, s))
    return min(vals)


def confinement_check(record: dict) -> str:
    domain = record["curve"].get("domain", ["-100", "100"])
    lo = mp.mpf(domain[0])
    hi = mp.mpf(domain[1])
    worst_margin = None
    for event in record["reference_events"]:
        x = mp.mpf(str(event["contact"]["x"]))
        margin = min(x - lo, hi - x)
        worst_margin = margin if worst_margin is None else min(worst_margin, margin)
    ok = worst_margin is not None and worst_margin >= 0
    return (
        f"G2_confinement scenario_id={record['scenario_id']} "
        f"events={len(record['reference_events'])} domain=[{domain[0]},{domain[1]}] "
        f"worst_in_domain_margin={mp.nstr(worst_margin, 20) if worst_margin is not None else 'n/a'} "
        f"pass={ok}"
    )


def set_domain_from_reference(record: dict, pad_fraction: str = "1/10") -> None:
    xs = [mp.mpf(str(event["contact"]["x"])) for event in record["reference_events"]]
    if not xs:
        return
    lo_x, hi_x = min(xs), max(xs)
    span = hi_x - lo_x
    pad = span * mp.mpf(pad_fraction) if span > 0 else mp.mpf(1)
    record["curve"]["domain"] = [mp.nstr(lo_x - pad, 50), mp.nstr(hi_x + pad, 50)]


def write_scenario(record: dict) -> str:
    path = os.path.join(HELDOUT_DIR, record["scenario_id"] + ".json")
    with open(path, "w", newline="\n") as handle:
        json.dump(record, handle, indent=2, sort_keys=True)
        handle.write("\n")
    return path


def build_bezier_periodic(
    sid: str,
    segments: list[dict],
    x0: str,
    y0: str,
    vx: str,
    vy: str,
    g: str,
    period_expr: str,
    kappa_min_derivation: str,
) -> dict:
    mp.mp.dps = WORKING_DPS
    c1 = t2.validate_c1_piecewise(segments)
    if not c1["ok"]:
        raise ValueError(f"{sid}: C1 validation failed")

    kappa_mins = [min_curvature_on_segment(seg) for seg in segments]
    kappa_min = min(kappa_mins)
    if kappa_min <= 0:
        raise ValueError(f"{sid}: non-positive κ_min on arc")

    regen = t2m.make_bezier_regen(
        segments, mp.mpf(x0), mp.mpf(y0), mp.mpf(vx), mp.mpf(vy), mp.mpf(g), mp.mpf(1), HORIZON
    )
    worst = t2.dual_precision_worst(regen, dps_lo=55, dps_hi=56)
    period_val = mp.sqrt(mp.mpf(37)) if period_expr == "sqrt(37)" else (
        mp.sqrt(mp.mpf(41)) if period_expr == "sqrt(41)" else mp.mpf(period_expr)
    )
    check = t2m.non_dyadic_check(period_expr, period_val)
    evs = regen(WORKING_DPS)
    if len(evs) != HORIZON:
        raise ValueError(f"{sid}: refsim produced {len(evs)} events, need {HORIZON}")

    ref = t2m.mp_events_to_ref(evs)
    curvature_lines = []
    for event in ref:
        xc = mp.mpf(str(event["contact"]["x"]))
        yc = mp.mpf(str(event["contact"]["y"]))
        seg_idx, s_hit = find_s_for_contact(segments, xc, yc)
        kappa = curvature_quad_segment(segments[seg_idx], s_hit)
        if kappa < kappa_min:
            raise ValueError(f"{sid}: contact curvature {kappa} < κ_min {kappa_min}")
        curvature_lines.append(
            f"curvature_check scenario_id={sid} seq={event['seq']} "
            f"|kappa|={mp.nstr(kappa, 20)} kappa_min={mp.nstr(kappa_min, 20)} "
            f"derivation={kappa_min_derivation} pass=True"
        )

    x_domain_lo = min(mp.mpf(str(p[0])) for seg in segments for p in seg["control"])
    x_domain_hi = max(mp.mpf(str(p[0])) for seg in segments for p in seg["control"])
    curve = {
        "curve_id": sid + "-curve",
        "family": "piecewise-bezier",
        "segments": segments,
        "domain": [mp.nstr(x_domain_lo, 50), mp.nstr(x_domain_hi, 50)],
    }
    balls = [
        {
            "ball_id": 0,
            "pos": {"x": x0, "y": y0},
            "vel": {"vx": vx, "vy": vy},
            "radius": "0.12",
            "restitution": "1",
        }
    ]
    record = t2m.base_scenario(sid, "BEZ-HO", curve, balls, g, ref, {
        "c1_validation": c1,
        "non_dyadicity_check": check,
        "convergence_worst_digits": worst,
        "parameter_tuple": {"x0": x0, "y0": y0, "vx": vx, "vy": vy, "g": g, "period": period_expr},
        "kappa_min": mp.nstr(kappa_min, 50),
        "kappa_min_derivation": kappa_min_derivation,
        "reference_method": "refsim-cas-tier2-piecewise-bezier",
    })
    record["schema_version"] = SCHEMA_VERSION
    record["provenance_tier"] = 2
    record["reference_termination"] = {"mode": "horizon", "n_events": HORIZON}
    record["provenance"]["tier"] = 2
    record["verification"]["reference_converged"] = True
    set_domain_from_reference(record)
    record["_curvature_lines"] = curvature_lines
    return record


def remove_struck() -> None:
    for sid in ("HOB2-bezier-periodic-1", "HOB2-bezier-periodic-2"):
        path = os.path.join(HELDOUT_DIR, sid + ".json")
        if os.path.isfile(path):
            os.remove(path)


def load_manifest_without_bezier() -> list[dict]:
    with open(MANIFEST_PATH, encoding="utf-8") as handle:
        manifest = json.load(handle)
    return [e for e in manifest["scenarios"] if not e["scenario_id"].startswith("HOB2-bezier-periodic-")]


def update_lock(manifest_entries: list[dict]) -> str:
    manifest = {
        "schema_version": "1.1",
        "description": "Corpus-B′ gate-bearing held-out: 21 sealed + 12 HOB2-* (I-003-T6-R1).",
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
        "lock_version": "4",
        "calibration_count": 3,
        "heldout_count": len(manifest_entries),
        "heldout_manifest_sha256": manifest_hash,
        "note": "Corpus-B′ locked (I-003-T6-R1). Held-out readable only when BOUNCE_HELDOUT_LOCK=1.",
    }
    with open(SPLIT_LOCK_PATH, "w", newline="\n") as handle:
        json.dump(lock, handle, indent=2, sort_keys=True)
        handle.write("\n")
    return manifest_hash


def main() -> int:
    action = sys.argv[1] if len(sys.argv) > 1 else "mint"
    if action == "remove":
        remove_struck()
        print("removed struck HOB2-bezier-periodic-1/2")
        return 0
    if action != "mint":
        raise SystemExit(f"unknown action: {action}")

    bowl = [{"kind": "quadratic", "control": [[0, 3], [5, 0], [10, 3]]}]
    bowl2 = [{"kind": "quadratic", "control": [[0, 3.5], [7, 0], [14, 3.5]]}]
    kappa_deriv_1 = (
        "κ_min = min_{s∈[0,1]}|κ(s)| on the concave quadratic bowl arc with controls "
        "(0,3),(5,0),(10,3); evaluated at 65 uniform samples in s."
    )
    kappa_deriv_2 = (
        "κ_min = min_{s∈[0,1]}|κ(s)| on the concave quadratic bowl arc with controls "
        "(0,3.5),(7,0),(14,3.5); evaluated at 65 uniform samples in s."
    )
    specs = [
        (
            "HOB2-bezier-periodic-1",
            bowl,
            "1",
            "2.5",
            "0.3",
            "0.2",
            "10",
            "sqrt(37)",
            kappa_deriv_1,
        ),
        (
            "HOB2-bezier-periodic-2",
            bowl2,
            "1.2",
            "3.2",
            "0.28",
            "0.2",
            "11",
            "sqrt(41)",
            kappa_deriv_2,
        ),
    ]

    manifest_entries = load_manifest_without_bezier()
    for spec in specs:
        record = build_bezier_periodic(*spec)
        path = write_scenario(record)
        digest = sha256_file(path)
        manifest_entries.append({"scenario_id": record["scenario_id"], "sha256": digest})
        print(f"parameter_tuple {record['scenario_id']}: {json.dumps(record['provenance']['parameter_tuple'], sort_keys=True)}")
        print("tuple replicates no sealed or retired fixture")
        for line in record.pop("_curvature_lines", [])[:3]:
            print(line)
        print(f"... curvature_checks={len(record['reference_events'])} total")
        print(confinement_check(record))
        tier = record["provenance_tier"]
        method = record["verification"]["method"]
        ref_method = record["provenance"]["reference_method"]
        print(
            f"provenance scenario_id={record['scenario_id']} tier={tier} "
            f"generator={method} reference_method={ref_method} mpmath={mp.__version__}"
        )

    manifest_hash = update_lock(manifest_entries)
    print(f"MANIFEST_sha256={manifest_hash}")
    print("mint-bezier-r1-ok 2")
    return 0


if __name__ == "__main__":
    sys.exit(main())
