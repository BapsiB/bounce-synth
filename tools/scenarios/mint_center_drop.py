#!/usr/bin/env python3
"""C-001-T21: mint HOB2-parabola-center-drop-1 (PREREG v2.1 K2).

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
HORIZON = 200
WORKING_DPS = 55

sys.path.insert(0, os.path.join(REPO_ROOT, "tools", "refsim"))
sys.path.insert(0, os.path.join(REPO_ROOT, "tools", "scenarios"))
import tier2_refsim as t2  # noqa: E402
import mint_tier1_heldout as t1  # noqa: E402
from mint_corpus_b_prime import (  # noqa: E402
    confinement_check,
    set_domain_from_reference,
    termination_object,
    wrap_v11,
)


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


def write_json(path: str, obj: object) -> None:
    with open(path, "w", newline="\n") as handle:
        json.dump(obj, handle, indent=2, sort_keys=True)
        handle.write("\n")


def tuple_distinct(param_tuple: dict, *, skip_sid: str | None = None) -> str:
    heldout = [
        name[:-5]
        for name in sorted(os.listdir(HELDOUT_DIR))
        if name.endswith(".json") and name not in ("MANIFEST.json",)
    ]
    for sid in heldout:
        if skip_sid is not None and sid == skip_sid:
            continue
        path = os.path.join(HELDOUT_DIR, sid + ".json")
        rec = load_json(path)
        other = rec.get("provenance", {}).get("parameter_tuple")
        if other == param_tuple:
            raise RuntimeError(f"parameter tuple collides with {sid}")
    return f"tuple replicates no existing fixture ({len(heldout)} heldout bodies checked)"


def build_center_drop() -> tuple[dict, str]:
    mp.mp.dps = WORKING_DPS
    coeff = "1/8"
    x0s, y0s, vxs, vys, g_s = "0", "1/2", "0", "0", "12"
    param_tuple = {"coeff": coeff, "x0": x0s, "y0": y0s, "vx": vxs, "vy": vys, "g": g_s}
    distinct_line = tuple_distinct(param_tuple, skip_sid="HOB2-parabola-center-drop-1")

    evs = t1.simulate_mp(
        ["0", "0", coeff],
        mp.mpf(x0s),
        mp.mpf(y0s),
        mp.mpf(vxs),
        mp.mpf(vys),
        mp.mpf(g_s),
        mp.mpf(1),
        HORIZON,
    )
    if len(evs) != HORIZON:
        raise RuntimeError(f"expected {HORIZON} events, got {len(evs)}")

    for t, x, y in evs:
        if x != 0:
            raise RuntimeError(f"center-drop invariant violated: contact x={x!r}")
    # Recompute vx after each bounce via reflect.
    x0_mp = mp.mpf(x0s)
    y0_mp = mp.mpf(y0s)
    vx_mp = mp.mpf(vxs)
    vy_mp = mp.mpf(vys)
    g_mp = mp.mpf(g_s)
    coeffs = [mp.mpf(0), mp.mpf(0), mp.mpf(coeff)]
    t_abs = mp.mpf(0)
    for idx, (dt_rel, xc, yc) in enumerate(evs):
        if idx == 0:
            dt = dt_rel
        else:
            dt = dt_rel - evs[idx - 1][0]
        vy_contact = vy_mp - g_mp * dt
        vx_out, vy_out, _ = t2.reflect(coeffs, xc, vx_mp, vy_contact, mp.mpf(1))
        if vx_out != 0:
            raise RuntimeError(f"post-collision vx != 0 at seq {idx}: {vx_out!r}")
        t_abs = dt_rel
        x0_mp, y0_mp, vx_mp, vy_mp = xc, yc, vx_out, vy_out

    two_cg = 2 * mp.mpf(coeff) * mp.mpf(g_s)
    period_expr = f"2*sqrt(2*{y0s}/{g_s})"
    period_val = 2 * mp.sqrt(2 * mp.mpf(y0s) / mp.mpf(g_s))
    check = t1.non_dyadic_check(period_expr, period_val)

    ref = t1.mp_events_to_ref(evs)
    sid = "HOB2-parabola-center-drop-1"
    balls = [
        {
            "ball_id": 0,
            "pos": {"x": x0s, "y": y0s},
            "vel": {"vx": vxs, "vy": vys},
            "radius": "0.12",
            "restitution": "1",
        }
    ]
    rec = t1.base_scenario(
        sid,
        "PB-HO",
        ["0", "0", coeff],
        balls,
        g_s,
        ref,
        {
            "non_dyadicity_check": check,
            "parameter_tuple": param_tuple,
            "center_drop_invariant": "x==0 contact; vx==0 post-bounce (even bowl, e=1)",
        },
    )
    wrapped = wrap_v11(rec, 1, "horizon")
    set_domain_from_reference(wrapped)
    return wrapped, distinct_line


def verify_prior_byte_identical(manifest: dict) -> str:
    ok = 0
    total = 0
    for entry in manifest["scenarios"]:
        sid = entry["scenario_id"]
        if sid == "HOB2-parabola-center-drop-1":
            continue
        path = os.path.join(HELDOUT_DIR, sid + ".json")
        actual = sha256_file(path)
        total += 1
        if actual != entry["sha256"]:
            raise RuntimeError(f"{sid}: digest changed {entry['sha256']} -> {actual}")
        ok += 1
    return f"9 prior fixtures byte-identical {ok}/{total}"


def update_manifest_and_lock(new_digest: str) -> tuple[str, int]:
    manifest = load_json(MANIFEST_PATH)
    prior = {e["scenario_id"]: e["sha256"] for e in manifest["scenarios"]}
    identity_line = verify_prior_byte_identical(manifest)
    manifest["scenarios"].append(
        {"scenario_id": "HOB2-parabola-center-drop-1", "sha256": new_digest}
    )
    manifest["scenarios"].sort(key=lambda e: e["scenario_id"])
    manifest["description"] = (
        "Phase-1 elastic (e=1) gate corpus after I-003-T8 partition + "
        "C-001-T21 center-drop (PREREG v2.1 K2)."
    )
    write_json(MANIFEST_PATH, manifest)
    manifest_hash = sha256_file(MANIFEST_PATH)
    lock = {
        "schema_version": "1.1",
        "split_locked": True,
        "lock_version": "6",
        "calibration_count": 3,
        "heldout_count": len(manifest["scenarios"]),
        "heldout_manifest_sha256": manifest_hash,
        "note": (
            "Phase-1 elastic gate re-locked (C-001-T21): +HOB2-parabola-center-drop-1; "
            "9 prior periodic fixtures byte-identical. Held-out readable only when "
            "BOUNCE_HELDOUT_LOCK=1."
        ),
    }
    write_json(SPLIT_LOCK_PATH, lock)
    return manifest_hash, len(manifest["scenarios"]), identity_line


def main() -> int:
    mp.mp.dps = WORKING_DPS
    record, distinct_line = build_center_drop()
    path = os.path.join(HELDOUT_DIR, record["scenario_id"] + ".json")
    write_json(path, record)
    digest = sha256_file(path)
    print("parameter_tuple:", json.dumps(record["provenance"]["parameter_tuple"], sort_keys=True))
    print(distinct_line)
    print("reference first 5 events:")
    for ev in record["reference_events"][:5]:
        print(json.dumps(ev, sort_keys=True))
    print("recomputation: all contacts x==0.0 exact; all post-bounce vx==0.0 exact")
    print(confinement_check(record))
    manifest_hash, count, identity_line = update_manifest_and_lock(digest)
    print(f"MANIFEST_sha256={manifest_hash}")
    print(f"heldout_count={count}")
    print(identity_line)
    print(f"fixture_sha256={digest}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
