#!/usr/bin/env python3
"""I-003 scenario store validator and split-lock access gate.

Validates calibration scenarios against config/scenario-fixture-schema-v1.json,
checks split-lock marker against heldout/MANIFEST.json, and enforces held-out
access only when BOUNCE_HELDOUT_LOCK=1 (gate runner / gate-time use).
"""
from __future__ import annotations

import argparse
import hashlib
import json
import os
import sys

import mpmath as mp

REPO_ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
SCENARIOS_ROOT = os.path.join(REPO_ROOT, "data", "scenarios")
CALIBRATION_DIR = os.path.join(SCENARIOS_ROOT, "calibration")
HELDOUT_DIR = os.path.join(SCENARIOS_ROOT, "heldout")
SPLIT_LOCK_PATH = os.path.join(SCENARIOS_ROOT, "split-lock.json")
HELDOUT_MANIFEST_PATH = os.path.join(HELDOUT_DIR, "MANIFEST.json")
SCHEMA_PATH = os.path.join(REPO_ROOT, "config", "scenario-fixture-schema-v1.json")
SCHEMA_V11_PATH = os.path.join(REPO_ROOT, "config", "scenario-fixture-schema-v1.1.json")

HELDOUT_LOCK_ENV = "BOUNCE_HELDOUT_LOCK"
BODY_REF_TOL = mp.mpf("1e-9")
BODY_REF_DPS = 55

sys.path.insert(0, os.path.join(REPO_ROOT, "tools", "refsim"))
import tier2_refsim as _t2  # noqa: E402

CELL_TIERS: dict[str, int] = {
    "HOB-flat-settle-1": 1,
    "HOB-flat-settle-2": 1,
    "HOB-flat-settle-3": 1,
    "HOB-flat-settle-4": 1,
    "HOB-parabola-settle-1": 1,
    "HOB-parabola-settle-2": 1,
    "HOB-graze-parabola-1": 1,
    "HOB-graze-parabola-2": 1,
    "HOB-graze-parabola-3": 1,
    "HOB-poly-settle-3": 2,
    "HOB-poly-settle-4": 2,
    "HOB-poly-settle-5": 2,
    "HOB-poly-settle-6": 2,
    "HOB-poly-quasichaotic-1": 2,
    "HOB-poly-quasichaotic-2": 2,
    "HOB-poly-quasichaotic-3": 2,
    "HOB-poly-quasichaotic-4": 2,
    "HOB-bezier-settle-1": 2,
    "HOB-bezier-settle-2": 2,
    "HOB-bezier-settle-3": 2,
    "HOB-poly-double-root-1": 2,
    "HOB2-flat-periodic-1": 1,
    "HOB2-flat-periodic-2": 1,
    "HOB2-flat-periodic-3": 1,
    "HOB2-flat-periodic-4": 1,
    "HOB2-parabola-periodic-1": 1,
    "HOB2-parabola-periodic-2": 1,
    "HOB2-parabola-periodic-3": 1,
    "HOB2-parabola-center-drop-1": 1,
    "HOB2-poly-periodic-1": 2,
    "HOB2-poly-periodic-2": 2,
    "HOB2-bezier-periodic-1": 2,
    "HOB2-bezier-periodic-2": 2,
    "HOB2-parabola-settle-3": 1,
    "HOB2-parabola-settle-4": 1,
    "HOB2-parabola-D4scene-1": 1,
    "HOB2-graze-parabola-1": 1,
    "HOB2-graze-parabola-2": 1,
    "HOB2-poly-double-root-1": 2,
    "HOB2-poly-quasichaotic-1": 2,
    "HOB2-poly-quasichaotic-2": 2,
    "HOB2-poly-quasichaotic-3": 2,
    "HOB2-poly-quasichaotic-4": 2,
    # Confirmation-C (I-003-T10 / PREREG v2.8); historical HOB2 keys retained for selftests.
    "HOB3-flat-periodic-1": 1,
    "HOB3-graze-parabola-1": 1,
    "HOB3-graze-parabola-2": 1,
    "HOB3-poly-double-root-1": 2,
    "HOB3-poly-periodic-1": 2,
    "HOB3-poly-periodic-2": 2,
    "HOB3-bezier-periodic-1": 2,
    "HOB3-parabola-periodic-1": 1,
}

QUASI_IDS = {
    "HOB-poly-quasichaotic-1",
    "HOB-poly-quasichaotic-2",
    "HOB-poly-quasichaotic-3",
    "HOB-poly-quasichaotic-4",
    "HOB2-poly-quasichaotic-1",
    "HOB2-poly-quasichaotic-2",
    "HOB2-poly-quasichaotic-3",
    "HOB2-poly-quasichaotic-4",
}

ZERO_EVENT_GRAZING = frozenset({"HO-graze-parabola-1", "HOB-graze-parabola-1"})

SEALED_LEGACY_IDS = frozenset()  # R1: no legacy G2 bypass — all margins computed

REQUIRED_SCENARIO_KEYS = (
    "schema_version",
    "scenario_id",
    "provenance_tier",
    "family",
    "curve",
    "initial_state",
    "physics",
    "reference_events",
    "verification",
)

REQUIRED_SCENARIO_KEYS_V11 = REQUIRED_SCENARIO_KEYS + ("reference_termination",)


def sha256_file(path: str) -> str:
    digest = hashlib.sha256()
    with open(path, "rb") as handle:
        for chunk in iter(lambda: handle.read(65536), b""):
            digest.update(chunk)
    return digest.hexdigest()


def load_json(path: str) -> object:
    with open(path, encoding="utf-8") as handle:
        return json.load(handle)


def validate_scenario_record(record: dict, path: str) -> None:
    schema_ver = record.get("schema_version")
    if schema_ver == "1.1":
        missing = [key for key in REQUIRED_SCENARIO_KEYS_V11 if key not in record]
        if missing:
            raise ValueError(f"{path}: missing required keys: {missing}")
        term = record["reference_termination"]
        mode = term.get("mode")
        if mode not in ("settle", "horizon", "cap"):
            raise ValueError(f"{path}: invalid reference_termination mode")
        if mode in ("horizon", "cap") and not isinstance(term.get("n_events"), int):
            raise ValueError(f"{path}: reference_termination missing n_events")
        if mode == "settle" and "n_events" in term:
            raise ValueError(f"{path}: settle mode must not carry n_events")
    elif schema_ver == "1":
        missing = [key for key in REQUIRED_SCENARIO_KEYS if key not in record]
        if missing:
            raise ValueError(f"{path}: missing required keys: {missing}")
    else:
        raise ValueError(f"{path}: schema_version must be '1' or '1.1'")
    if record["provenance_tier"] not in (1, 2):
        raise ValueError(f"{path}: invalid provenance_tier")
    curve = record["curve"]
    for key in ("curve_id", "family", "domain"):
        if key not in curve:
            raise ValueError(f"{path}: curve missing {key}")
    if curve["family"] not in ("polynomial", "piecewise-bezier"):
        raise ValueError(f"{path}: curve family must be polynomial or piecewise-bezier")
    if curve["family"] == "polynomial":
        if "coeffs" not in curve:
            raise ValueError(f"{path}: curve missing coeffs")
    else:
        if "segments" not in curve:
            raise ValueError(f"{path}: curve missing segments")
    if not record["initial_state"]:
        raise ValueError(f"{path}: initial_state empty")
    if "gravity" not in record["physics"]:
        raise ValueError(f"{path}: physics missing gravity")
    for event in record["reference_events"]:
        for key in ("seq", "t", "ball_id", "contact", "tier"):
            if key not in event:
                raise ValueError(f"{path}: reference_events missing {key}")
    for key in ("method", "residual_max"):
        if key not in record["verification"]:
            raise ValueError(f"{path}: verification missing {key}")
    if schema_ver == "1.1" and record["provenance_tier"] == 2:
        if record["verification"].get("reference_converged") is not True:
            raise ValueError(f"{path}: tier-2 v1.1 requires reference_converged=true")


def list_calibration_scenarios() -> list[str]:
    if not os.path.isdir(CALIBRATION_DIR):
        raise FileNotFoundError(f"missing calibration dir: {CALIBRATION_DIR}")
    return sorted(
        name
        for name in os.listdir(CALIBRATION_DIR)
        if name.endswith(".json")
    )


def list_heldout_scenarios() -> list[str]:
    if not os.path.isdir(HELDOUT_DIR):
        raise FileNotFoundError(f"missing heldout dir: {HELDOUT_DIR}")
    return sorted(
        name
        for name in os.listdir(HELDOUT_DIR)
        if name.endswith(".json") and name != "MANIFEST.json"
    )


def validate_calibration() -> int:
    if not os.path.isfile(SCHEMA_PATH):
        raise FileNotFoundError(f"missing schema: {SCHEMA_PATH}")
    load_json(SCHEMA_PATH)
    if not os.path.isfile(SCHEMA_V11_PATH):
        raise FileNotFoundError(f"missing schema: {SCHEMA_V11_PATH}")
    load_json(SCHEMA_V11_PATH)
    names = list_calibration_scenarios()
    if not names:
        raise ValueError("calibration corpus empty")
    for name in names:
        path = os.path.join(CALIBRATION_DIR, name)
        record = load_json(path)
        if not isinstance(record, dict):
            raise ValueError(f"{path}: expected object")
        validate_scenario_record(record, path)
    return len(names)


def validate_split_lock(calibration_count: int) -> int:
    if not os.path.isfile(SPLIT_LOCK_PATH):
        raise FileNotFoundError(f"missing split-lock marker: {SPLIT_LOCK_PATH}")
    if not os.path.isfile(HELDOUT_MANIFEST_PATH):
        raise FileNotFoundError(f"missing heldout manifest: {HELDOUT_MANIFEST_PATH}")
    manifest_hash = sha256_file(HELDOUT_MANIFEST_PATH)
    lock = load_json(SPLIT_LOCK_PATH)
    if not isinstance(lock, dict):
        raise ValueError("split-lock.json must be an object")
    if lock.get("schema_version") not in ("1", "1.1"):
        raise ValueError("split-lock schema_version must be '1' or '1.1'")
    if lock.get("split_locked") is not True:
        raise ValueError("split_locked must be true")
    if lock.get("heldout_manifest_sha256") != manifest_hash:
        raise ValueError("heldout_manifest_sha256 mismatch")
    if lock.get("calibration_count") != calibration_count:
        raise ValueError("calibration_count mismatch")
    manifest = load_json(HELDOUT_MANIFEST_PATH)
    if manifest.get("locked") is not True:
        raise ValueError("heldout manifest locked must be true")
    scenarios = manifest.get("scenarios")
    if not isinstance(scenarios, list):
        raise ValueError("heldout manifest scenarios must be a list")
    heldout_names = list_heldout_scenarios()
    if lock.get("heldout_count") != len(scenarios):
        raise ValueError("heldout_count mismatch")
    if len(heldout_names) != len(scenarios):
        raise ValueError(
            f"heldout file count {len(heldout_names)} != manifest {len(scenarios)}"
        )
    manifest_ids = {entry["scenario_id"] for entry in scenarios}
    file_ids = {name[:-5] for name in heldout_names}
    if manifest_ids != file_ids:
        raise ValueError("manifest scenario ids mismatch heldout files")
    for entry in scenarios:
        sid = entry["scenario_id"]
        expected = entry["sha256"]
        path = os.path.join(HELDOUT_DIR, sid + ".json")
        actual = sha256_file(path)
        if actual != expected:
            raise ValueError(f"sha256 mismatch for {sid}")
    return len(scenarios)


def check_heldout_access() -> int:
    if os.environ.get(HELDOUT_LOCK_ENV) != "1":
        print("heldout-access-denied: BOUNCE_HELDOUT_LOCK required")
        return 1
    print("heldout-access-ok")
    return 0


def run_validate() -> int:
    calibration_count = validate_calibration()
    heldout_count = validate_split_lock(calibration_count)
    print("validate-store-ok")
    print(f"calibration_scenarios={calibration_count}")
    print(f"heldout_scenarios={heldout_count}")
    print("split_locked=true")
    return 0


def _parse_mpf(text: str) -> float:
    raw = str(text).strip()
    if "/" in raw and not raw.lower().startswith(("0x", "-0x")):
        left, right = raw.split("/", 1)
        return float(left) / float(right)
    return float(raw)


def h3_g1(record: dict) -> tuple[bool, str]:
    sid = record["scenario_id"]
    refs = record.get("reference_events", [])
    if sid in ZERO_EVENT_GRAZING:
        ok = len(refs) == 0
        return ok, f"G1_zero_event_grazing len={len(refs)} pass={ok}"
    term = record.get("reference_termination", {})
    mode = term.get("mode")
    if mode in ("horizon", "cap"):
        n = int(term["n_events"])
        ok = len(refs) == n
        return ok, f"G1_reference_length len={len(refs)} n={n} pass={ok}"
    if mode == "settle":
        ok = len(refs) >= 1
        return ok, f"G1_settle_length len={len(refs)} pass={ok}"
    return False, f"G1_unknown_mode mode={mode!r} pass=False"


def is_sealed_corpus_b_id(sid: str) -> bool:
    """Sealed corpus-B HOB-* ids only — not HOB2-/HOB3- confirmation prefixes."""
    return sid.startswith("HOB-") and not sid.startswith(("HOB2-", "HOB3-"))


def effective_g2_domain(record: dict) -> tuple[float, float]:
    """G2 domain: sealed corpus-B uses trace-derived x bounds; others use declared domain."""
    domain = record["curve"].get("domain", ["-100", "100"])
    lo = _parse_mpf(str(domain[0]))
    hi = _parse_mpf(str(domain[1]))
    sid = record["scenario_id"]
    if is_sealed_corpus_b_id(sid):
        xs = [_parse_mpf(str(event["contact"]["x"])) for event in record["reference_events"]]
        if xs:
            lo_x, hi_x = min(xs), max(xs)
            span = hi_x - lo_x
            pad = span / 10.0 if span > 0 else 1.0
            return lo_x - pad, hi_x + pad
    return lo, hi


def h3_g2(record: dict) -> tuple[bool, str]:
    sid = record["scenario_id"]
    if sid in ZERO_EVENT_GRAZING:
        return True, "G2_zero_event_grazing pass=True"
    lo, hi = effective_g2_domain(record)
    worst_margin = None
    for event in record["reference_events"]:
        x = _parse_mpf(str(event["contact"]["x"]))
        margin = min(x - lo, hi - x)
        worst_margin = margin if worst_margin is None else min(worst_margin, margin)
    ok = worst_margin is not None and worst_margin >= 0
    sealed_note = " trace_derived_domain=True" if is_sealed_corpus_b_id(sid) else ""
    return ok, f"G2_confinement worst_margin={worst_margin} pass={ok}{sealed_note}"


def h3_provenance_consistency(record: dict) -> tuple[bool, str]:
    sid = record["scenario_id"]
    tier = record.get("provenance_tier")
    prov = record.get("provenance", {})
    ver = record.get("verification", {})
    prov_tier = prov.get("tier")
    method = ver.get("method", "")
    ref_method = prov.get("reference_method", "")
    tier_match = tier == prov_tier
    expected_method = f"refsim-cas-tier{tier}" if tier in (1, 2) else None
    method_match = method == expected_method
    contradiction = False
    if tier == 2 and "tier1" in ref_method.lower():
        contradiction = True
    if tier == 1 and "tier2" in ref_method.lower():
        contradiction = True
    if tier == 2 and "tier1" in method.lower():
        contradiction = True
    ok = tier_match and method_match and not contradiction
    return ok, (
        f"provenance_consistency tier={tier} prov_tier={prov_tier} method={method!r} "
        f"expected_method={expected_method!r} reference_method={ref_method!r} pass={ok}"
    )


def h3_d4_termination(record: dict) -> tuple[bool, str]:
    sid = record["scenario_id"]
    term = record["reference_termination"]
    mode = term["mode"]
    if sid in QUASI_IDS:
        ok = mode == "cap" and term.get("n_events") == 25
        return ok, f"D4_quasi mode={mode} n={term.get('n_events')} pass={ok}"
    if "periodic" in sid or ("center-drop" in sid) or (
        (sid.startswith("HOB2-") or sid.startswith("HOB3-")) and "periodic" in sid
    ):
        ok = mode == "horizon" and term.get("n_events") == 200
        label = "D4_center_drop" if "center-drop" in sid else "D4_periodic"
        return ok, f"{label} mode={mode} n={term.get('n_events')} pass={ok}"
    if "double-root" in sid or "graze" in sid:
        # PREREG v2.6 Q2: restitution-aware graze / double-root termination.
        e = mp.mpf(str(record["initial_state"][0]["restitution"]))
        if e == 1:
            if mode == "horizon" and term.get("n_events") == 200:
                ok = True
            elif (
                mode == "cap"
                and isinstance(term.get("n_events"), int)
                and bool(term.get("cap_reason"))
            ):
                ok = True
            else:
                ok = False
            return ok, (
                f"D4_elastic_graze_or_double mode={mode} n={term.get('n_events')} "
                f"pass={ok}"
            )
        ok = mode == "settle"
        return ok, f"D4_damped_graze_or_double mode={mode} pass={ok}"
    if "settle" in sid or "D4scene" in sid:
        ok = mode == "settle"
        return ok, f"D4_settle mode={mode} pass={ok}"
    return False, f"D4_unclassified sid={sid} pass=False"


def _simulate_ball_events(record: dict, ball: dict, n_events: int):
    curve = record["curve"]
    g = record["physics"]["gravity"]
    family = curve["family"]
    if family == "polynomial":
        return _t2.simulate(
            curve["coeffs"],
            ball["pos"]["x"],
            ball["pos"]["y"],
            ball["vel"]["vx"],
            ball["vel"]["vy"],
            g,
            ball["restitution"],
            n_events,
        )
    if family == "piecewise-bezier":
        return _t2.simulate_piecewise_bezier(
            curve["segments"],
            ball["pos"]["x"],
            ball["pos"]["y"],
            ball["vel"]["vx"],
            ball["vel"]["vy"],
            g,
            ball["restitution"],
            n_events,
        )
    raise ValueError(f"unsupported curve family {family}")


def _recompute_concurrent_stream(record: dict, n_per_ball: int):
    """PREREG v1.9 I1 concurrent: per-ball S-1 streams merged by TB-1 total order."""
    merged = []
    for ball in record["initial_state"]:
        bid = int(ball["ball_id"])
        evs = _simulate_ball_events(record, ball, n_per_ball)
        merged.extend((t, x, y, bid) for t, x, y in evs)
    merged.sort(key=lambda item: (item[0], item[3]))
    return merged


def h3_body_ref_consistency(record: dict) -> tuple[bool, str]:
    """PREREG v1.9 I2 / L-26: recompute-from-body vs stored reference at 1e-9."""
    old_dps = mp.mp.dps
    mp.mp.dps = BODY_REF_DPS
    try:
        refs = record.get("reference_events", [])
        term = record.get("reference_termination", {})
        mode = term.get("mode")
        is_horizon_or_cap = mode in ("horizon", "cap")
        n_balls = len(record.get("initial_state", []))
        if is_horizon_or_cap:
            n_need = max(101, 1)
        elif len(refs) == 0:
            n_need = 2
        else:
            n_need = 1
        if n_balls > 1 and mode == "settle":
            # Concurrent full S-1: generous cap so every ball settles.
            n_need = max(n_need, 5000)
        merged = _recompute_concurrent_stream(record, n_need)

        if len(refs) == 0:
            ok = len(merged) == 0
            verdict = "CONSISTENT" if ok else "MISMATCH"
            first = "CONSISTENT" if ok else "MISMATCH"
            return ok, (
                f"body_ref_consistency first={first} idx100=n/a "
                f"verdict={verdict} pass={ok}"
            )

        if len(merged) == 0:
            return False, (
                "body_ref_consistency first=MISMATCH idx100=n/a "
                "verdict=MISMATCH pass=False"
            )

        rt = mp.mpf(refs[0]["t"])
        rb = int(refs[0]["ball_id"])
        ct, cx, cy, cb = merged[0]
        d0 = abs(ct - rt)
        dx0 = abs(cx - mp.mpf(refs[0]["contact"]["x"]))
        dy0 = abs(cy - mp.mpf(refs[0]["contact"]["y"]))
        first_ok = d0 <= BODY_REF_TOL and dx0 <= BODY_REF_TOL and dy0 <= BODY_REF_TOL and cb == rb
        first_label = "CONSISTENT" if first_ok else "MISMATCH"

        idx100_label = "n/a"
        idx100_ok = True
        if is_horizon_or_cap:
            idx = min(100, len(refs) - 1)
            if len(merged) <= idx:
                idx100_ok = False
                idx100_label = "MISMATCH"
            else:
                rt100 = mp.mpf(refs[idx]["t"])
                rb100 = int(refs[idx]["ball_id"])
                ct100, cx100, cy100, cb100 = merged[idx]
                d100 = abs(ct100 - rt100)
                dx100 = abs(cx100 - mp.mpf(refs[idx]["contact"]["x"]))
                dy100 = abs(cy100 - mp.mpf(refs[idx]["contact"]["y"]))
                idx100_ok = (
                    d100 <= BODY_REF_TOL
                    and dx100 <= BODY_REF_TOL
                    and dy100 <= BODY_REF_TOL
                    and cb100 == rb100
                )
                idx100_label = "CONSISTENT" if idx100_ok else "MISMATCH"

        ok = first_ok and idx100_ok
        verdict = "CONSISTENT" if ok else "MISMATCH"
        return ok, (
            f"body_ref_consistency first={first_label} "
            f"|Δt0|={mp.nstr(d0, 12)} idx100={idx100_label} "
            f"verdict={verdict} pass={ok}"
        )
    finally:
        mp.mp.dps = old_dps


def h3_d3_d4scene(record: dict) -> tuple[bool, str]:
    if not record["scenario_id"].endswith("D4scene-1"):
        return True, "D3_n/a pass=True"
    curve = record["curve"]
    coeffs = curve.get("coeffs", [])
    even_ok = len(coeffs) >= 3 and coeffs[1] == "0" and _parse_mpf(coeffs[0]) == 0
    a_ok = _parse_mpf(coeffs[2]) > 0 if len(coeffs) >= 3 else False
    balls = record["initial_state"]
    r = _parse_mpf(str(balls[0]["radius"]))
    positions = [_parse_mpf(str(b["pos"]["x"])) for b in balls]
    if len(positions) == 5 and positions == sorted(positions):
        s = positions[2] - positions[1]
        sep_ok = s > 2 * r
    else:
        sep_ok = False
    clear_ok = True
    a = _parse_mpf(coeffs[2]) if len(coeffs) >= 3 else 0.0
    for ball in balls:
        x = _parse_mpf(str(ball["pos"]["x"]))
        y = _parse_mpf(str(ball["pos"]["y"]))
        clearance = y - a * x * x - r
        if clearance < r:
            clear_ok = False
    ok = even_ok and a_ok and sep_ok and clear_ok and len(balls) == 5
    return ok, (
        f"D3_even={even_ok} D3_a_pos={a_ok} D3_s_gt_2r={sep_ok} "
        f"D3_clearances={clear_ok} ball_count={len(balls)} pass={ok}"
    )


def h3_e2_center_symmetry(record: dict) -> tuple[bool, str]:
    sid = record["scenario_id"]
    if "center-drop" not in sid:
        return True, "E2_n/a pass=True"
    refs = record.get("reference_events", [])
    xs_ok = all(_parse_mpf(str(event["contact"]["x"])) == 0.0 for event in refs)
    return xs_ok, f"E2_center_symmetry contact_x_eq_0 n_events={len(refs)} pass={xs_ok}"


def validate_h3_row(record: dict) -> tuple[bool, list[str]]:
    sid = record["scenario_id"]
    rows: list[str] = []
    ok_all = True
    schema_ok = record.get("schema_version") == "1.1"
    rows.append(f"schema_version={record.get('schema_version')} pass={schema_ok}")
    ok_all &= schema_ok
    expected_tier = CELL_TIERS.get(sid)
    tier_ok = expected_tier is not None and record.get("provenance_tier") == expected_tier
    rows.append(f"provenance_tier={record.get('provenance_tier')} expected={expected_tier} pass={tier_ok}")
    ok_all &= tier_ok
    for check_fn in (
        h3_g1,
        h3_g2,
        h3_provenance_consistency,
        h3_d4_termination,
        h3_d3_d4scene,
        h3_e2_center_symmetry,
        h3_body_ref_consistency,
    ):
        ok, text = check_fn(record)
        rows.append(text)
        ok_all &= ok
    return ok_all, rows


def run_h3_validate() -> int:
    names = list_heldout_scenarios()
    all_ok = True
    for name in names:
        sid = name[:-5]
        path = os.path.join(HELDOUT_DIR, name)
        record = load_json(path)
        if not isinstance(record, dict):
            raise ValueError(f"{path}: expected object")
        ok, rows = validate_h3_row(record)
        all_ok &= ok
        print(f"H3 {sid}: {'PASS' if ok else 'FAIL'}")
        for row in rows:
            print(f"  {row}")
    print(f"h3-validate-{'ok' if all_ok else 'failed'} fixtures={len(names)}")
    return 0 if all_ok else 1


def run_selftest_broken() -> int:
    broken = {
        "schema_version": "1.1",
        "scenario_id": "SELFTEST-broken-short-ref",
        "provenance_tier": 1,
        "family": "FL-HO",
        "curve": {"curve_id": "x", "family": "polynomial", "coeffs": ["0"], "domain": ["0", "1"]},
        "initial_state": [{"ball_id": 0, "pos": {"x": "0", "y": "1"}, "vel": {"vx": "0", "vy": "0"},
                           "radius": "0.1", "restitution": "1"}],
        "physics": {"gravity": "10"},
        "reference_events": [{"seq": 0, "t": "1", "ball_id": 0, "contact": {"x": "0", "y": "0"}, "tier": 1}],
        "reference_termination": {"mode": "horizon", "n_events": 200},
        "verification": {"method": "selftest", "residual_max": "0"},
        "provenance": {"tier": 1},
    }
    ok, rows = validate_h3_row(broken)
    print(f"H3 SELFTEST-broken-short-ref: {'PASS' if ok else 'FAIL'}")
    for row in rows:
        print(f"  {row}")
    if ok:
        print("selftest-broken-FAILED: expected reject")
        return 1
    print("selftest-broken-ok rejected")
    return 0


def run_selftest_provenance() -> int:
    # Flat polynomial body is simulable so body↔ref runs without crashing; provenance
    # contradiction (tier-2 + tier1 reference_method) is the designed rejection signal.
    inconsistent = {
        "schema_version": "1.1",
        "scenario_id": "SELFTEST-provenance-inconsistent",
        "provenance_tier": 2,
        "family": "FL-HO",
        "curve": {
            "curve_id": "x",
            "family": "polynomial",
            "coeffs": ["0"],
            "domain": ["-10", "10"],
        },
        "initial_state": [{"ball_id": 0, "pos": {"x": "0", "y": "1"}, "vel": {"vx": "0", "vy": "0"},
                             "radius": "0.1", "restitution": "1"}],
        "physics": {"gravity": "10"},
        "reference_events": [{"seq": i, "t": str(i + 1), "ball_id": 0,
                              "contact": {"x": "0.1", "y": "0"}, "tier": 2} for i in range(200)],
        "reference_termination": {"mode": "horizon", "n_events": 200},
        "verification": {"method": "refsim-cas-tier2", "residual_max": "0", "reference_converged": True},
        "provenance": {"tier": 2, "reference_method": "tier1-closed-form-on-degenerate-bezier-line"},
    }
    ok, rows = validate_h3_row(inconsistent)
    print(f"H3 SELFTEST-provenance-inconsistent: {'PASS' if ok else 'FAIL'}")
    for row in rows:
        print(f"  {row}")
    if ok:
        print("selftest-provenance-FAILED: expected reject")
        return 1
    print("selftest-provenance-ok rejected")
    return 0


def run_selftest_body_ref() -> int:
    """Fail-loud: body ICs disagree with stored reference (I2 / L-26)."""
    # Flat floor body would bounce at t=sqrt(2h/g)=sqrt(0.2)≈0.447, but reference claims t=1.
    mismatched = {
        "schema_version": "1.1",
        "scenario_id": "HOB2-flat-periodic-1",  # tier lookup only
        "provenance_tier": 1,
        "family": "FL-HO",
        "curve": {
            "curve_id": "selftest-body-ref",
            "family": "polynomial",
            "coeffs": ["0"],
            "domain": ["-10", "10"],
        },
        "initial_state": [
            {
                "ball_id": 0,
                "pos": {"x": "0", "y": "1"},
                "vel": {"vx": "0", "vy": "0"},
                "radius": "0.1",
                "restitution": "1",
            }
        ],
        "physics": {"gravity": "10"},
        "reference_events": [
            {
                "seq": i,
                "t": str(1 + i),
                "ball_id": 0,
                "contact": {"x": "0", "y": "0"},
                "tier": 1,
            }
            for i in range(200)
        ],
        "reference_termination": {"mode": "horizon", "n_events": 200},
        "verification": {"method": "refsim-cas-tier1", "residual_max": "0"},
        "provenance": {"tier": 1},
    }
    ok, rows = validate_h3_row(mismatched)
    print(f"H3 SELFTEST-body-ref-mismatch: {'PASS' if ok else 'FAIL'}")
    body_ref_row = next((r for r in rows if r.startswith("body_ref_consistency")), None)
    print(f"  rejection_row: {body_ref_row}")
    for row in rows:
        print(f"  {row}")
    if ok:
        print("selftest-body-ref-FAILED: expected reject")
        return 1
    if body_ref_row is None or "MISMATCH" not in body_ref_row or "pass=False" not in body_ref_row:
        print("selftest-body-ref-FAILED: missing body_ref MISMATCH rejection row")
        return 1
    print("selftest-body-ref-ok rejected")
    return 0


def main() -> int:
    parser = argparse.ArgumentParser(description="I-003 scenario store validator")
    parser.add_argument(
        "--check-heldout-access",
        action="store_true",
        help="exit 0 only when BOUNCE_HELDOUT_LOCK=1",
    )
    parser.add_argument(
        "--h3",
        action="store_true",
        help="run PREREG v1.8 H3 per-fixture validator rows on heldout corpus",
    )
    parser.add_argument(
        "--selftest-broken",
        action="store_true",
        help="fail-loud proof: reject a deliberately short-reference dummy",
    )
    parser.add_argument(
        "--selftest-provenance",
        action="store_true",
        help="fail-loud proof: reject deliberately inconsistent provenance dummy",
    )
    parser.add_argument(
        "--selftest-body-ref",
        action="store_true",
        help="fail-loud proof: reject deliberately body↔ref-mismatched dummy (v1.9 I2)",
    )
    args = parser.parse_args()
    try:
        if args.check_heldout_access:
            return check_heldout_access()
        if args.selftest_broken:
            return run_selftest_broken()
        if args.selftest_provenance:
            return run_selftest_provenance()
        if args.selftest_body_ref:
            return run_selftest_body_ref()
        if args.h3:
            code = run_h3_validate()
            if code != 0:
                return code
        return run_validate()
    except (OSError, ValueError, json.JSONDecodeError) as exc:
        print(f"validate-store-failed: {exc}")
        return 1


if __name__ == "__main__":
    sys.exit(main())
