#!/usr/bin/env python3
"""I-003-T7: remint poisoned periodic refs + concurrent D4 ref; bodies unchanged.

Law 1: pinned venv / refsim/CAS only — no C++ engine binary under data/scenarios/**.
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
WORKING_DPS = 55
HORIZON = 200
TOL = mp.mpf("1e-9")

sys.path.insert(0, os.path.join(REPO_ROOT, "tools", "refsim"))
sys.path.insert(0, os.path.join(REPO_ROOT, "tools", "scenarios"))

import mint_tier1_heldout as t1  # noqa: E402
import tier2_refsim as t2  # noqa: E402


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


def body_fingerprint(record: dict) -> dict:
    """IC / geometry fields that must remain byte-identical across remint."""
    return {
        "initial_state": record["initial_state"],
        "physics": record["physics"],
        "curve_family": record["curve"]["family"],
        "curve_coeffs": record["curve"].get("coeffs"),
        "curve_segments": record["curve"].get("segments"),
        "curve_id": record["curve"]["curve_id"],
        "family": record["family"],
        "scenario_id": record["scenario_id"],
        "schema_version": record["schema_version"],
        "provenance_tier": record["provenance_tier"],
        "reference_termination": record["reference_termination"],
    }


def set_domain_from_reference(record: dict, pad_fraction: str = "1/10") -> None:
    xs = [mp.mpf(str(event["contact"]["x"])) for event in record["reference_events"]]
    if not xs:
        return
    lo_x, hi_x = min(xs), max(xs)
    span = hi_x - lo_x
    pad = span * mp.mpf(pad_fraction) if span > 0 else mp.mpf(1)
    record["curve"]["domain"] = [mp.nstr(lo_x - pad, 50), mp.nstr(hi_x + pad, 50)]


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


def remint_periodic(sid: str) -> dict:
    path = os.path.join(HELDOUT_DIR, sid + ".json")
    record = load_json(path)
    before_body = body_fingerprint(record)
    ball = record["initial_state"][0]
    coeff = record["curve"]["coeffs"][2]
    g = record["physics"]["gravity"]
    x0s, y0s = ball["pos"]["x"], ball["pos"]["y"]
    vxs, vys = ball["vel"]["vx"], ball["vel"]["vy"]
    print(f"=== {sid} body ICs ===")
    print(
        json.dumps(
            {
                "coeff": coeff,
                "x0": x0s,
                "y0": y0s,
                "vx": vxs,
                "vy": vys,
                "g": g,
                "e": ball["restitution"],
            },
            sort_keys=True,
        )
    )
    mp.mp.dps = WORKING_DPS
    evs, check, _ = t1.parabola_bowl_periodic(
        coeff, HORIZON, x0=x0s, y0=y0s, vx=vxs, vy=vys, g=g
    )
    if len(evs) != HORIZON:
        raise RuntimeError(f"{sid}: expected {HORIZON} events, got {len(evs)}")
    ref = t1.mp_events_to_ref(evs)
    record["reference_events"] = ref
    record["provenance"]["non_dyadicity_check"] = check
    record["provenance"]["generator_git_commit"] = git_commit()
    record["provenance"]["mpmath_version"] = mp.__version__
    set_domain_from_reference(record)

    # Independent recomputation confirmation (≥30 digits)
    indep = t2.simulate(
        record["curve"]["coeffs"], x0s, y0s, vxs, vys, g, ball["restitution"], 3
    )
    print(f"=== {sid} new reference first 3 ===")
    print(json.dumps(ref[:3], sort_keys=True))
    print(f"=== {sid} independent recompute first 3 t (≥30 digits) ===")
    for i, (t, x, y) in enumerate(indep):
        dt = abs(t - mp.mpf(ref[i]["t"]))
        dx = abs(x - mp.mpf(ref[i]["contact"]["x"]))
        dy = abs(y - mp.mpf(ref[i]["contact"]["y"]))
        print(
            f"  i={i} t={mp.nstr(t, 35)} |Δt|={mp.nstr(dt, 20)} "
            f"|Δx|={mp.nstr(dx, 20)} |Δy|={mp.nstr(dy, 20)} "
            f"ok_1e-9={dt <= TOL and dx <= TOL and dy <= TOL}"
        )
        if dt > TOL or dx > TOL or dy > TOL:
            raise RuntimeError(f"{sid}: independent recompute mismatch at i={i}")
    print(confinement_check(record))

    after_body = body_fingerprint(record)
    if after_body != before_body:
        raise RuntimeError(f"{sid}: body fingerprint changed unexpectedly")
    write_json(path, record)
    digest = sha256_file(path)
    print(f"wrote {sid} sha256={digest}")
    return {"scenario_id": sid, "sha256": digest, "n_ref": len(ref)}


def remint_d4_concurrent() -> dict:
    sid = "HOB2-parabola-D4scene-1"
    path = os.path.join(HELDOUT_DIR, sid + ".json")
    record = load_json(path)
    before_body = body_fingerprint(record)
    old_len = len(record["reference_events"])
    old_center_x = [
        e["contact"]["x"]
        for e in record["reference_events"]
        if int(e["ball_id"]) == 2
    ]
    old_sym = all(mp.mpf(x) == 0 for x in old_center_x)

    mp.mp.dps = WORKING_DPS
    coeffs = record["curve"]["coeffs"]
    g = record["physics"]["gravity"]
    settle_cap = 5000
    per_ball = []
    settle_counts = {}
    for ball in record["initial_state"]:
        bid = int(ball["ball_id"])
        evs = t2.simulate(
            coeffs,
            ball["pos"]["x"],
            ball["pos"]["y"],
            ball["vel"]["vx"],
            ball["vel"]["vy"],
            g,
            ball["restitution"],
            settle_cap,
        )
        settle_counts[bid] = len(evs)
        per_ball.append([(t, x, y, bid) for t, x, y in evs])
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
    record["reference_events"] = ref
    record["provenance"]["generator_git_commit"] = git_commit()
    record["provenance"]["mpmath_version"] = mp.__version__
    record["provenance"]["s1_settle_truncation"] = {
        str(k): v for k, v in sorted(settle_counts.items())
    }
    d4 = record["provenance"].setdefault("d4_scene_checks", {})
    d4["tb1_merge"] = (
        "concurrent global-clock: per-ball S-1 settle streams merged by TB-1 "
        "(t exact-compare, then ball_id); PREREG v1.9 I1"
    )

    center_events = [e for e in ref if int(e["ball_id"]) == 2]
    center_sym = all(mp.mpf(e["contact"]["x"]) == 0 for e in center_events)
    print("=== D4 concurrent remint ===")
    print(f"per_ball_settle_counts={json.dumps({str(k): v for k, v in sorted(settle_counts.items())})}")
    print(f"merged_reference_length={len(ref)}")
    print(f"old_reference_length={old_len}")
    print(f"first_5_merged={json.dumps(ref[:5], sort_keys=True)}")
    print(
        f"E2_center_symmetry contact_x_eq_0 n_center_events={len(center_events)} "
        f"pass={center_sym}"
    )
    print(f"old_vs_new length {old_len} -> {len(ref)}; old_center_sym={old_sym} new_center_sym={center_sym}")
    if not center_sym:
        raise RuntimeError("E2 center-ball symmetry FAILED under concurrent remint — BLOCKED")

    after_body = body_fingerprint(record)
    if after_body != before_body:
        raise RuntimeError(f"{sid}: body fingerprint changed unexpectedly")
    write_json(path, record)
    digest = sha256_file(path)
    print(f"wrote {sid} sha256={digest}")
    return {
        "scenario_id": sid,
        "sha256": digest,
        "n_ref": len(ref),
        "settle_counts": settle_counts,
        "old_len": old_len,
        "center_sym": center_sym,
    }


def update_manifest_and_lock(updated: dict[str, str]) -> str:
    manifest = load_json(MANIFEST_PATH)
    for entry in manifest["scenarios"]:
        sid = entry["scenario_id"]
        if sid in updated:
            entry["sha256"] = updated[sid]
    # Recompute digests for all entries to confirm; only updated ones should change.
    for entry in manifest["scenarios"]:
        path = os.path.join(HELDOUT_DIR, entry["scenario_id"] + ".json")
        actual = sha256_file(path)
        if entry["scenario_id"] in updated:
            if actual != updated[entry["scenario_id"]]:
                raise RuntimeError(f"digest mismatch for {entry['scenario_id']}")
            entry["sha256"] = actual
        elif entry["sha256"] != actual:
            raise RuntimeError(
                f"unexpected digest change for non-reminted {entry['scenario_id']}: "
                f"manifest={entry['sha256']} actual={actual}"
            )
    manifest["description"] = (
        "Corpus-B′ gate-bearing held-out: 21 sealed + 12 HOB2-* "
        "(I-003-T6; T7 oracle-fix on 2 periodics + concurrent D4)."
    )
    write_json(MANIFEST_PATH, manifest)
    manifest_hash = sha256_file(MANIFEST_PATH)
    lock = {
        "schema_version": "1.1",
        "split_locked": True,
        "lock_version": "4",
        "calibration_count": 3,
        "heldout_count": len(manifest["scenarios"]),
        "heldout_manifest_sha256": manifest_hash,
        "note": (
            "Corpus-B′ re-locked (I-003-T7). 2 periodic refs + D4 concurrent ref corrected; "
            "H3 includes v1.9 I2 body↔ref. Held-out readable only when BOUNCE_HELDOUT_LOCK=1."
        ),
    }
    write_json(SPLIT_LOCK_PATH, lock)
    print(f"MANIFEST_sha256={manifest_hash}")
    print(f"heldout_count={len(manifest['scenarios'])}")
    return manifest_hash


def main() -> int:
    mp.mp.dps = WORKING_DPS
    print(f"mpmath={mp.__version__} dps={mp.mp.dps} python={sys.version.split()[0]}")
    print(f"venv={sys.executable}")
    rows = []
    for sid in ("HOB2-parabola-periodic-1", "HOB2-parabola-periodic-2"):
        rows.append(remint_periodic(sid))
    rows.append(remint_d4_concurrent())
    updated = {r["scenario_id"]: r["sha256"] for r in rows}
    update_manifest_and_lock(updated)
    print("remint-t7-oracle-fix-ok")
    return 0


if __name__ == "__main__":
    sys.exit(main())
