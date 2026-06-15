#!/usr/bin/env python3
"""I-003-T9b-R1: mint seven fresh elastic (e=1) K1 held-out fixtures (PREREG v2.6/v2.7).

Law 1: pinned venv / refsim/CAS only — no C++ engine binary.
Ids: HOB2-graze-parabola-1/2 (1.0×, 2.0×), HOB2-poly-double-root-1,
     HOB2-poly-quasichaotic-1..4. 0.5× graze DEFERRED — not minted.
"""
from __future__ import annotations

import hashlib
import json
import os
import sys

import mpmath as mp

REPO_ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
HELDOUT_DIR = os.path.join(REPO_ROOT, "data", "scenarios", "heldout")
DAMPING_DIR = os.path.join(REPO_ROOT, "data", "scenarios", "heldout_damping")
MANIFEST_PATH = os.path.join(HELDOUT_DIR, "MANIFEST.json")
SPLIT_LOCK_PATH = os.path.join(REPO_ROOT, "data", "scenarios", "split-lock.json")
WORKING_DPS = 55
HORIZON = 200
CAP_QUASI = 25
TOL = mp.mpf("1e-9")
SCHEMA_VERSION = "1.1"
PREFIX = "HOB2-"

sys.path.insert(0, os.path.join(REPO_ROOT, "tools", "refsim"))
sys.path.insert(0, os.path.join(REPO_ROOT, "tools", "scenarios"))

import mint_tier1_heldout as t1  # noqa: E402
import mint_tier2_heldout as t2m  # noqa: E402
import tier2_refsim as t2  # noqa: E402

# Fresh graze coeffs (≠ archived HOB 1/6,1/5 and ≠ HO 1,1/2).
# 2.0× uses 1/4: dual-precision ≥45 digits at horizon-200 (2/11 was 44.77).
GRAZE_SPECS = [
    ("HOB2-graze-parabola-1", mp.mpf("1"), "1/7"),
    ("HOB2-graze-parabola-2", mp.mpf("2"), "1/4"),
]

# Fresh double-root (≠ archived 1/180,1/3 and ≠ HO 1/200,1/4 ICs).
# ICs chosen so dual-precision ≥45 digits at horizon-200.
DOUBLE_ROOT = {
    "coeffs": ["0", "0", "0", "1/190", "1/4"],
    "h": "0.03",
    "vx": "4.0",
    "vy": "0.05",
    "g": "10",
}

# Fresh quasi polys (≠ archived 1/20,1/40,1/8000).
QUASI_SPECS = [
    (
        "HOB2-poly-quasichaotic-1",
        t2m.poly_coeffs(4, "1/17"),
        "vy",
        [("7", "0.36", "1.08"), ("6", "0.4", "1.0"), ("8", "0.3", "1.2")],
    ),
    (
        "HOB2-poly-quasichaotic-2",
        ["0", "0", "0", "0", "1/17", "1/9000"],
        "vy",
        [("7", "0.36", "1.08"), ("6", "0.4", "1.0")],
    ),
    (
        "HOB2-poly-quasichaotic-3",
        t2m.poly_coeffs(6, "1/37"),
        "vy",
        [("5", "0.33", "1.12"), ("6", "0.35", "1.0"), ("4", "0.4", "1.1")],
    ),
    (
        "HOB2-poly-quasichaotic-4",
        t2m.poly_coeffs(6, "1/41"),
        "vy",
        [("5", "0.32", "1.15"), ("6", "0.38", "1.05"), ("3", "0.35", "1.0")],
    ),
]


def sha256_file(path: str) -> str:
    digest = hashlib.sha256()
    with open(path, "rb") as handle:
        for chunk in iter(lambda: handle.read(65536), b""):
            digest.update(chunk)
    return digest.hexdigest()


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


def wrap_cap(record: dict, tier: int, n_events: int, cap_reason: str | None = None) -> dict:
    record["schema_version"] = SCHEMA_VERSION
    record["provenance_tier"] = tier
    term = {"mode": "cap", "n_events": n_events}
    if cap_reason is not None:
        term["cap_reason"] = cap_reason
    record["reference_termination"] = term
    record["provenance"]["tier"] = tier
    return record


def first_amp_event(cert: dict, threshold: mp.mpf = mp.mpf("1e6")) -> int:
    eps = mp.mpf(cert["perturbation_primary"])
    for row in cert["table_at_1e-30"]:
        amp = mp.mpf(row["divergence"]) / eps
        if amp >= threshold:
            return int(row["event"])
    raise RuntimeError("A≥1e6 never reached within certificate table")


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

    # Boundary (1.0×): collision poly is near-singular; mint_tier1 uses closed-form
    # for ratio==1 (simulate fails R4 dual-precision even at n=1). Residual = closed
    # vs sim first contact. Above-threshold (2.0×): require dual-precision ≥45 digits.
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
    wrapped = wrap_horizon(rec, 1, HORIZON)
    set_domain_from_reference(wrapped)
    path = os.path.join(HELDOUT_DIR, sid + ".json")
    write_json(path, wrapped)
    digest = sha256_file(path)
    print(
        f"GRAZE {sid}: ratio={mp.nstr(ratio, 10)} coeff={coeff} "
        f"g1={graze['g1_class']} vn={mp.nstr(graze['vn'], 20)} "
        f"achieved={mp.nstr(achieved, 20)} n={len(ref)} "
        f"term=horizon-200 resid0={mp.nstr(resid0, 20)} "
        f"dual_digits={worst} sha256={digest}"
    )
    return {
        "scenario_id": sid,
        "sha256": digest,
        "path": path,
        "n_ref": len(ref),
        "tier": 1,
        "method": "refsim-cas-tier1",
        "first": ref[0],
        "last": ref[-1],
        "cert": {
            "v_graze": mp.nstr(v_graze, 50),
            "vn": mp.nstr(graze["vn"], 50),
            "ratio": mp.nstr(achieved, 35),
            "g1_class": graze["g1_class"],
            "contact_seq": 0,
            "termination": wrapped["reference_termination"],
        },
    }


def mint_double_root() -> dict:
    mp.mp.dps = WORKING_DPS
    sid = "HOB2-poly-double-root-1"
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
    wrapped = wrap_horizon(rec, 2, HORIZON)
    set_domain_from_reference(wrapped)
    path = os.path.join(HELDOUT_DIR, sid + ".json")
    write_json(path, wrapped)
    digest = sha256_file(path)
    print(
        f"DOUBLE-ROOT {sid}: |Δ|={mp.nstr(abs_disc, 20)} n={len(ref)} "
        f"term=horizon-200 dual_digits={worst} sha256={digest}"
    )
    return {
        "scenario_id": sid,
        "sha256": digest,
        "path": path,
        "n_ref": len(ref),
        "tier": 2,
        "method": "refsim-cas-tier2",
        "first": ref[0],
        "last": ref[-1],
        "cert": {
            "abs_disc": mp.nstr(abs_disc, 50),
            "contact_seq": 0,
            "termination": wrapped["reference_termination"],
            "reference_converged": True,
        },
    }


def mint_quasi(sid: str, coeffs: list[str], component: str, candidates: list) -> dict:
    mp.mp.dps = WORKING_DPS
    y0, vx, vy, cert = t2m.find_quasi_chaotic_params(
        coeffs, component, candidates, search=True
    )
    if not cert["admitted"]:
        raise RuntimeError(f"{sid}: quasi not admitted")
    amp30 = mp.mpf(cert["amplification_at_1e-30"])
    if amp30 < mp.mpf("1e6"):
        raise RuntimeError(f"{sid}: A={amp30} < 1e6")
    lin = mp.mpf(cert["linearity_ratio"])
    if not (mp.mpf("0.1") <= lin <= mp.mpf("10")):
        raise RuntimeError(f"{sid}: linearity ratio {lin} outside factor 10")
    idx = first_amp_event(cert)
    g = mp.mpf(10)  # matches certify_quasi_chaotic_mpmath
    e = mp.mpf(1)

    def regen(dps: int):
        mp.mp.dps = dps
        return t2.simulate(coeffs, 0, y0, vx, vy, g, e, CAP_QUASI)

    # Chaotic orbits lose digits under the default 50/100 dual check; at working
    # dps 55 vs 110 they retain ≥45-digit agreement (Tier-2 convergence).
    def dual_working() -> float:
        ev_lo = regen(WORKING_DPS)
        ev_hi = regen(WORKING_DPS * 2)
        if len(ev_lo) != len(ev_hi):
            raise RuntimeError(
                f"{sid}: dual event count mismatch {len(ev_lo)} vs {len(ev_hi)}"
            )
        worst = 100.0
        for row_lo, row_hi in zip(ev_lo, ev_hi):
            for a, b in zip(row_lo, row_hi):
                if a == b:
                    continue
                scale = max(abs(a), abs(b), mp.mpf(1))
                dig = float(-mp.log10(abs(a - b) / scale))
                worst = min(worst, dig)
        if worst < 45:
            raise RuntimeError(f"{sid}: dual-precision failed worst={worst}")
        return worst

    worst = dual_working()
    evs = regen(WORKING_DPS)
    if len(evs) != CAP_QUASI:
        raise RuntimeError(f"{sid}: expected {CAP_QUASI} events, got {len(evs)}")
    ref = t2m.mp_events_to_ref(evs)
    cert_store = {
        k: v
        for k, v in cert.items()
        if k not in ("table_at_1e-30", "table_at_1e-20")
    }
    cert_store["first_event_A_ge_1e6"] = idx
    cert_store["dual_precision_worst_digits"] = worst
    curve = {
        "curve_id": sid + "-curve",
        "family": "polynomial",
        "coeffs": coeffs,
        "domain": ["0", "100"],
    }
    balls = [
        {
            "ball_id": 0,
            "pos": {"x": "0", "y": str(y0)},
            "vel": {"vx": str(vx), "vy": str(vy)},
            "radius": "0.12",
            "restitution": "1",
        }
    ]
    rec = t2m.base_scenario(
        sid, "POLY-HO", curve, balls, "10", ref, {"sensitivity_certificate": cert_store}
    )
    wrapped = wrap_cap(rec, 2, CAP_QUASI)
    set_domain_from_reference(wrapped)
    path = os.path.join(HELDOUT_DIR, sid + ".json")
    write_json(path, wrapped)
    digest = sha256_file(path)
    print(
        f"QUASI {sid}: A_1e-30={cert['amplification_at_1e-30']} "
        f"A_1e-20={cert['amplification_at_1e-20']} lin={cert['linearity_ratio']} "
        f"first_A_ge_1e6@={idx} n={len(ref)} term=cap-25 sha256={digest}"
    )
    return {
        "scenario_id": sid,
        "sha256": digest,
        "path": path,
        "n_ref": len(ref),
        "tier": 2,
        "method": "refsim-cas-tier2",
        "first": ref[0],
        "last": ref[-1],
        "cert": {
            "A_1e-30": cert["amplification_at_1e-30"],
            "A_1e-20": cert["amplification_at_1e-20"],
            "linearity_ratio": cert["linearity_ratio"],
            "first_event_A_ge_1e6": idx,
            "termination": wrapped["reference_termination"],
            "reference_converged": True,
            "y0": str(y0),
            "vx": str(vx),
            "vy": str(vy),
            "coeffs": coeffs,
        },
    }


def assert_no_byte_match(new_paths: list[str]) -> None:
    compare_dirs = [HELDOUT_DIR, DAMPING_DIR]
    for new_path in new_paths:
        new_bytes = open(new_path, "rb").read()
        new_name = os.path.basename(new_path)
        for d in compare_dirs:
            if not os.path.isdir(d):
                continue
            for name in os.listdir(d):
                if not name.endswith(".json") or name == "MANIFEST.json":
                    continue
                if name == new_name and os.path.abspath(os.path.join(d, name)) == os.path.abspath(
                    new_path
                ):
                    continue
                other = os.path.join(d, name)
                if open(other, "rb").read() == new_bytes:
                    raise RuntimeError(f"{new_path} byte-matches {other}")
        print(f"no-byte-match ok for {new_name}")


def update_manifest_and_lock(new_rows: list[dict]) -> str:
    manifest = load_json(MANIFEST_PATH)
    by_id = {e["scenario_id"]: e for e in manifest["scenarios"]}
    for row in new_rows:
        by_id[row["scenario_id"]] = {
            "scenario_id": row["scenario_id"],
            "sha256": row["sha256"],
        }
    entries = [by_id[k] for k in sorted(by_id)]
    if len(entries) != 17:
        raise RuntimeError(f"expected 17 manifest entries, got {len(entries)}")
    manifest = {
        "schema_version": "1.1",
        "description": (
            "Phase-1 elastic (e=1) gate corpus after I-003-T9b-R1: K1 restoration "
            "(2 graze + 1 double-root + 4 quasi) → heldout_count=17 (PREREG v2.6/v2.7; "
            "0.5× graze deferred)."
        ),
        "locked": True,
        "scenarios": entries,
    }
    write_json(MANIFEST_PATH, manifest)
    manifest_hash = sha256_file(MANIFEST_PATH)
    lock = {
        "schema_version": "1.1",
        "split_locked": True,
        "lock_version": "8",
        "calibration_count": 3,
        "heldout_count": 17,
        "heldout_manifest_sha256": manifest_hash,
        "note": (
            "PREREG v2.6/v2.7 / I-003-T9b-R1: added 2 graze + 1 double-root + 4 quasi "
            "(elastic K1; 0.5× deferred). Held-out readable only when BOUNCE_HELDOUT_LOCK=1."
        ),
    }
    write_json(SPLIT_LOCK_PATH, lock)
    print(f"MANIFEST sha256={manifest_hash} heldout_count=17 lock_version=8")
    return manifest_hash


def concentration(ids: list[str]) -> dict[str, str]:
    counts = {"flat": 0, "parabola": 0, "deg3-6": 0, "bezier": 0}
    for sid in ids:
        if "-flat-" in sid:
            counts["flat"] += 1
        elif "-graze-parabola-" in sid or "-parabola-" in sid:
            counts["parabola"] += 1
        elif "-poly-" in sid:
            counts["deg3-6"] += 1
        elif "-bezier-" in sid:
            counts["bezier"] += 1
    total = len(ids)
    return {k: f"{v}/{total} ({100.0 * v / total:.4f}%)" for k, v in counts.items()}


def main() -> int:
    mp.mp.dps = WORKING_DPS
    v_graze, contact_version, v_graze_hex = t1.read_v_graze()
    print(
        f"v_graze_mpf={mp.nstr(v_graze, 50)} hex={v_graze_hex} version={contact_version}"
    )
    rows: list[dict] = []
    for sid, ratio, coeff in GRAZE_SPECS:
        rows.append(mint_graze(sid, ratio, coeff, v_graze, contact_version, v_graze_hex))
    rows.append(mint_double_root())
    for sid, coeffs, comp, cands in QUASI_SPECS:
        rows.append(mint_quasi(sid, coeffs, comp, cands))
    paths = [r["path"] for r in rows]
    assert_no_byte_match(paths)
    update_manifest_and_lock(rows)
    manifest = load_json(MANIFEST_PATH)
    ids = [e["scenario_id"] for e in manifest["scenarios"]]
    print("concentration:", concentration(ids))
    print("MINT_OK fixtures=7")
    # Emit machine-readable cert summary for the TR
    summary_path = os.path.join(REPO_ROOT, "tmp_t9b_r1_mint_summary.json")
    write_json(
        summary_path,
        {
            "rows": [
                {
                    "scenario_id": r["scenario_id"],
                    "sha256": r["sha256"],
                    "n_ref": r["n_ref"],
                    "tier": r["tier"],
                    "method": r["method"],
                    "first": r["first"],
                    "last": r["last"],
                    "cert": r["cert"],
                }
                for r in rows
            ]
        },
    )
    print(f"wrote summary {summary_path}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
