#!/usr/bin/env python3
"""I-003-T9a: mint two fresh-parameter elastic periodic replacements (v2.2 L3).

Law 1: pinned venv / refsim/CAS only — no C++ engine binary.
New ids: HOB2-flat-periodic-4, HOB2-parabola-periodic-3.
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
RETIRED_DIR = os.path.join(REPO_ROOT, "data", "scenarios", "heldout_retired_numerics")
MANIFEST_PATH = os.path.join(HELDOUT_DIR, "MANIFEST.json")
SPLIT_LOCK_PATH = os.path.join(REPO_ROOT, "data", "scenarios", "split-lock.json")
WORKING_DPS = 55
HORIZON = 200
TOL = mp.mpf("1e-9")
SCHEMA_VERSION = "1.1"

sys.path.insert(0, os.path.join(REPO_ROOT, "tools", "refsim"))
sys.path.insert(0, os.path.join(REPO_ROOT, "tools", "scenarios"))

import mint_tier1_heldout as t1  # noqa: E402
import tier2_refsim as t2  # noqa: E402

# Fresh parameters (materially distinct from retired + live periodics).
FLAT4 = {
    "h": "5",
    "g": "13",
    "vx": "17/23",
    "period_expr": "sqrt(37)",
    "radius": "0.12",
}
PARABOLA3 = {
    "coeff": "5/13",
    "x0": "0.15",
    "y0": "0.012",
    "vx": "0.43",
    "vy": "0.39",
    "g": "10",
    "radius": "0.12",
}

RETIRED_FLAT_TUPLE = {
    "coeffs": ["0"],
    "gravity": "9.0",
    "pos": ("0", "3.5"),
    "vx": "11/17",
    "radius": "0.12",
}
RETIRED_PARABOLA_TUPLE = {
    "coeffs": ["0", "0", "2/7"],
    "gravity": "12",
    "pos": ("0.14", "0.013"),
    "vel": ("0.48", "0.42"),
    "radius": "0.12",
}

LIVE_COMPARE_IDS = (
    "HOB2-flat-periodic-2",
    "HOB2-flat-periodic-3",
    "HOB2-parabola-periodic-2",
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


def g1_check(record: dict) -> str:
    evs = record["reference_events"]
    n = len(evs)
    ts = [mp.mpf(str(e["t"])) for e in evs]
    strictly = all(ts[i] < ts[i + 1] for i in range(n - 1))
    dup_free = len({mp.nstr(t, 50) for t in ts}) == n
    ok = n == HORIZON and strictly and dup_free
    return (
        f"G1_events scenario_id={record['scenario_id']} n={n} "
        f"strictly_increasing={strictly} duplicate_free={dup_free} pass={ok}"
    )


def wrap_v11(record: dict, tier: int = 1) -> dict:
    record["schema_version"] = SCHEMA_VERSION
    record["provenance_tier"] = tier
    record["reference_termination"] = {"mode": "horizon", "n_events": HORIZON}
    record["provenance"]["tier"] = tier
    return record


def body_ref_spot(record: dict, n: int = 3) -> None:
    ball = record["initial_state"][0]
    indep = t2.simulate(
        record["curve"]["coeffs"],
        ball["pos"]["x"],
        ball["pos"]["y"],
        ball["vel"]["vx"],
        ball["vel"]["vy"],
        record["physics"]["gravity"],
        ball["restitution"],
        n,
    )
    ref = record["reference_events"]
    print(f"=== {record['scenario_id']} independent recompute first {n} ===")
    for i, (t, x, y) in enumerate(indep):
        dt = abs(t - mp.mpf(ref[i]["t"]))
        dx = abs(x - mp.mpf(ref[i]["contact"]["x"]))
        dy = abs(y - mp.mpf(ref[i]["contact"]["y"]))
        ok = dt <= TOL and dx <= TOL and dy <= TOL
        print(
            f"  i={i} t={mp.nstr(t, 35)} |Δt|={mp.nstr(dt, 20)} "
            f"|Δx|={mp.nstr(dx, 20)} |Δy|={mp.nstr(dy, 20)} ok_1e-9={ok}"
        )
        if not ok:
            raise RuntimeError(f"{record['scenario_id']}: body↔ref mismatch at i={i}")


def mint_flat_periodic_4() -> dict:
    mp.mp.dps = WORKING_DPS
    h_s, g_s, vx_s = FLAT4["h"], FLAT4["g"], FLAT4["vx"]
    period_expr = FLAT4["period_expr"]
    h, g, vx = mp.mpf(h_s), mp.mpf(g_s), mp.mpf(vx_s)
    period_val = mp.sqrt(mp.mpf(period_expr.replace("sqrt(", "").rstrip(")")))
    evs, check, _ = t1.flat_periodic_events(h, g, vx, HORIZON, period_expr, period_val)
    if len(evs) != HORIZON:
        raise RuntimeError(f"flat-4: expected {HORIZON} events, got {len(evs)}")
    ref = t1.mp_events_to_ref(evs)
    sid = "HOB2-flat-periodic-4"
    balls = [
        {
            "ball_id": 0,
            "pos": {"x": "0", "y": mp.nstr(h, 50)},
            "vel": {"vx": mp.nstr(vx, 50), "vy": "0"},
            "radius": FLAT4["radius"],
            "restitution": "1",
        }
    ]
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
                "h": h_s,
                "g": g_s,
                "vx": vx_s,
                "period": period_expr,
                "n_balls": 1,
            },
        },
    )
    wrapped = wrap_v11(rec)
    set_domain_from_reference(wrapped)
    print(g1_check(wrapped))
    print(confinement_check(wrapped))
    body_ref_spot(wrapped)
    # no-reuse vs retired flat
    ball = wrapped["initial_state"][0]
    same_as_retired = (
        wrapped["curve"]["coeffs"] == RETIRED_FLAT_TUPLE["coeffs"]
        and wrapped["physics"]["gravity"] == RETIRED_FLAT_TUPLE["gravity"]
        and (ball["pos"]["x"], ball["pos"]["y"]) == RETIRED_FLAT_TUPLE["pos"]
        and ball["vel"]["vx"] == mp.nstr(mp.mpf(RETIRED_FLAT_TUPLE["vx"]), 50)
        and ball["radius"] == RETIRED_FLAT_TUPLE["radius"]
    )
    if same_as_retired:
        raise RuntimeError("flat-4 reuses retired flat-periodic-1 tuple")
    path = os.path.join(HELDOUT_DIR, sid + ".json")
    write_json(path, wrapped)
    digest = sha256_file(path)
    print(f"wrote {sid} sha256={digest}")
    return {"scenario_id": sid, "sha256": digest, "n_ref": len(ref), "path": path}


def mint_parabola_periodic_3() -> dict:
    mp.mp.dps = WORKING_DPS
    p = PARABOLA3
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
        raise RuntimeError(f"parabola-3: expected {HORIZON} events, got {len(evs)}")
    ref = t1.mp_events_to_ref(evs)
    sid = "HOB2-parabola-periodic-3"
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
    wrapped = wrap_v11(rec)
    set_domain_from_reference(wrapped)
    print(g1_check(wrapped))
    print(confinement_check(wrapped))
    body_ref_spot(wrapped)
    ball = wrapped["initial_state"][0]
    same_as_retired = (
        wrapped["curve"]["coeffs"] == RETIRED_PARABOLA_TUPLE["coeffs"]
        and wrapped["physics"]["gravity"] == RETIRED_PARABOLA_TUPLE["gravity"]
        and (ball["pos"]["x"], ball["pos"]["y"]) == RETIRED_PARABOLA_TUPLE["pos"]
        and (ball["vel"]["vx"], ball["vel"]["vy"]) == RETIRED_PARABOLA_TUPLE["vel"]
        and ball["radius"] == RETIRED_PARABOLA_TUPLE["radius"]
    )
    if same_as_retired:
        raise RuntimeError("parabola-3 reuses retired parabola-periodic-1 tuple")
    path = os.path.join(HELDOUT_DIR, sid + ".json")
    write_json(path, wrapped)
    digest = sha256_file(path)
    print(f"wrote {sid} sha256={digest}")
    return {"scenario_id": sid, "sha256": digest, "n_ref": len(ref), "path": path}


def assert_no_live_byte_match(new_paths: list[str]) -> None:
    for new_path in new_paths:
        new_bytes = open(new_path, "rb").read()
        for sid in LIVE_COMPARE_IDS:
            live_path = os.path.join(HELDOUT_DIR, sid + ".json")
            live_bytes = open(live_path, "rb").read()
            if new_bytes == live_bytes:
                raise RuntimeError(f"{new_path} byte-matches live {sid}")
        print(f"no-live-byte-match ok for {os.path.basename(new_path)}")


def update_manifest_and_lock(new_rows: list[dict]) -> str:
    manifest = load_json(MANIFEST_PATH)
    by_id = {e["scenario_id"]: e for e in manifest["scenarios"]}
    for row in new_rows:
        by_id[row["scenario_id"]] = {
            "scenario_id": row["scenario_id"],
            "sha256": row["sha256"],
        }
    # Keep stable sorted order by scenario_id.
    scenarios = [by_id[k] for k in sorted(by_id.keys())]
    # Recompute digests for every listed fixture.
    for entry in scenarios:
        path = os.path.join(HELDOUT_DIR, entry["scenario_id"] + ".json")
        actual = sha256_file(path)
        if entry["scenario_id"] in {r["scenario_id"] for r in new_rows}:
            if actual != entry["sha256"]:
                raise RuntimeError(f"digest mismatch for new {entry['scenario_id']}")
        entry["sha256"] = actual
    manifest = {
        "description": (
            "Phase-1 elastic (e=1) gate corpus after I-003-T9a: two fresh periodic "
            "replacements (flat-periodic-4, parabola-periodic-3) restoring heldout_count=10 "
            "(PREREG v2.2 L3)."
        ),
        "locked": True,
        "scenarios": scenarios,
        "schema_version": "1.1",
    }
    write_json(MANIFEST_PATH, manifest)
    if len(scenarios) != 10:
        raise RuntimeError(f"expected 10 manifest entries, got {len(scenarios)}")
    manifest_hash = sha256_file(MANIFEST_PATH)
    lock = {
        "calibration_count": 3,
        "heldout_count": 10,
        "heldout_manifest_sha256": manifest_hash,
        "lock_version": "7",
        "note": (
            "PREREG v2.2 L3 / I-003-T9a: added HOB2-flat-periodic-4 and "
            "HOB2-parabola-periodic-3 (fresh-parameter elastic periodics). "
            "Held-out readable only when BOUNCE_HELDOUT_LOCK=1."
        ),
        "schema_version": "1.1",
        "split_locked": True,
    }
    write_json(SPLIT_LOCK_PATH, lock)
    print(f"MANIFEST_sha256={manifest_hash}")
    print(f"heldout_count={len(scenarios)}")
    print(f"lock_version={lock['lock_version']}")
    return manifest_hash


def main() -> int:
    mp.mp.dps = WORKING_DPS
    print(f"mpmath={mp.__version__} dps={mp.mp.dps} python={sys.version.split()[0]}")
    print(f"venv={sys.executable}")
    print(f"git_commit={git_commit()}")
    # Confirm retired sources exist for no-reuse documentation.
    for name in ("HOB2-flat-periodic-1.json", "HOB2-parabola-periodic-1.json"):
        path = os.path.join(RETIRED_DIR, name)
        if not os.path.isfile(path):
            raise FileNotFoundError(path)
        print(f"retired_present {name} sha256={sha256_file(path)}")
    rows = [mint_flat_periodic_4(), mint_parabola_periodic_3()]
    assert_no_live_byte_match([r["path"] for r in rows])
    update_manifest_and_lock(rows)
    print("remint-t9a-periodics-ok")
    return 0


if __name__ == "__main__":
    sys.exit(main())
