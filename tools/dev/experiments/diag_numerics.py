#!/usr/bin/env python3
"""DIAG-NUMERICS measurement probes for PACKET 98R.

The script is read-only for heldout fixtures: engine runs use body-only temporary JSON
copies so ACCESS_LOG is not touched. It mirrors the relevant polynomial VCA path closely
enough to test the "correct state into VCA" counterfactual without editing engine source.
"""
from __future__ import annotations

import json
import math
import os
import subprocess
import sys
import tempfile
from datetime import datetime, timezone
from dataclasses import dataclass
from decimal import Decimal, getcontext
from fractions import Fraction
from hashlib import sha256
from typing import Any

import mpmath as mp

REPO_ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", "..", ".."))
HELDOUT = os.path.join(REPO_ROOT, "data", "scenarios", "heldout")
sys.path.insert(0, os.path.join(REPO_ROOT, "tools", "refsim"))

import tier2_refsim as t2  # noqa: E402

WORKING_DPS = 55
HORIZON = 200
FLAT_ID = "HOB2-flat-periodic-1"
PARA_ID = "HOB2-parabola-periodic-1"
RUN_ID = "DIAG-NUMERICS-R1-001"
MANIFEST_PATH = os.path.join(REPO_ROOT, "reports", "manifests", RUN_ID + ".json")


@dataclass
class State:
    x: mp.mpf
    y: mp.mpf
    vx: mp.mpf
    vy: mp.mpf
    t_abs: mp.mpf


@dataclass
class DoubleState:
    x: float
    y: float
    vx: float
    vy: float
    t_abs: float


def load_fixture(scenario_id: str) -> dict[str, Any]:
    with open(os.path.join(HELDOUT, scenario_id + ".json"), encoding="utf-8") as handle:
        return json.load(handle)


def find_run_scenario() -> str:
    for path in (
        os.path.join(REPO_ROOT, "build", "default", "bounce-run-scenario"),
        os.path.join(REPO_ROOT, "build", "bounce-run-scenario"),
    ):
        if os.path.isfile(path) and os.access(path, os.X_OK):
            return path
    raise FileNotFoundError("bounce-run-scenario not found")


def file_sha256(path: str) -> str:
    h = sha256()
    with open(path, "rb") as handle:
        for chunk in iter(lambda: handle.read(1024 * 1024), b""):
            h.update(chunk)
    return h.hexdigest()


def git_value(*args: str) -> str:
    proc = subprocess.run(
        ["git", *args],
        cwd=REPO_ROOT,
        text=True,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        check=True,
    )
    return proc.stdout.strip()


def git_tracked_dirty() -> bool:
    proc = subprocess.run(
        ["git", "diff", "--quiet"],
        cwd=REPO_ROOT,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        check=False,
    )
    return proc.returncode != 0


def write_manifest(engine_bin: str) -> None:
    os.makedirs(os.path.dirname(MANIFEST_PATH), exist_ok=True)
    script_path = os.path.relpath(__file__, REPO_ROOT)
    inputs = [
        "data/scenarios/heldout/HOB2-flat-periodic-1.json",
        "data/scenarios/heldout/HOB2-parabola-periodic-1.json",
        "tools/refsim/tier2_refsim.py",
        script_path,
    ]
    manifest = {
        "run_id": RUN_ID,
        "timestamp_utc": datetime.now(timezone.utc).isoformat(),
        "git_commit": git_value("rev-parse", "HEAD"),
        "git_tracked_dirty": git_tracked_dirty(),
        "command": "tools/refsim/.venv/bin/python tools/dev/experiments/diag_numerics.py",
        "engine_bin": os.path.relpath(engine_bin, REPO_ROOT),
        "python_version": sys.version.split()[0],
        "resolved_config": {
            "working_dps": WORKING_DPS,
            "horizon": HORIZON,
            "fixtures": [FLAT_ID, PARA_ID],
            "engine_inputs": "body-only temporary JSON copies",
        },
        "input_files": [
            {"path": path, "sha256": file_sha256(os.path.join(REPO_ROOT, path))}
            for path in inputs
        ],
        "output_files": [],
    }
    with open(MANIFEST_PATH, "w", encoding="utf-8") as handle:
        json.dump(manifest, handle, indent=2, sort_keys=True)
        handle.write("\n")


def read_jsonl(path: str) -> list[dict[str, Any]]:
    rows: list[dict[str, Any]] = []
    with open(path, encoding="utf-8") as handle:
        for line in handle:
            line = line.strip()
            if line:
                row = json.loads(line)
                if "t" in row:
                    rows.append(row)
    return rows


def run_engine_body_only(fixture: dict[str, Any], max_events: int) -> list[dict[str, Any]]:
    body = dict(fixture)
    body["reference_events"] = []
    scenario_id = fixture.get("scenario_id", "scenario")
    run_bin = find_run_scenario()
    with tempfile.TemporaryDirectory(prefix="diag_numerics_") as tmp:
        body_path = os.path.join(tmp, scenario_id + ".body.json")
        out_path = os.path.join(tmp, "events.jsonl")
        with open(body_path, "w", encoding="utf-8") as handle:
            json.dump(body, handle)
        proc = subprocess.run(
            [run_bin, "--scenario", body_path, "--out", out_path, "--max-events", str(max_events)],
            cwd=REPO_ROOT,
            text=True,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            check=False,
        )
        if proc.returncode != 0:
            raise RuntimeError(f"engine rc={proc.returncode}\nstdout={proc.stdout}\nstderr={proc.stderr}")
        return read_jsonl(out_path)


def fixture_ref_events(fixture: dict[str, Any], n_events: int) -> list[tuple[mp.mpf, mp.mpf, mp.mpf]]:
    ball = fixture["initial_state"][0]
    mp.mp.dps = WORKING_DPS
    return t2.simulate(
        fixture["curve"]["coeffs"],
        ball["pos"]["x"],
        ball["pos"]["y"],
        ball["vel"]["vx"],
        ball["vel"]["vy"],
        fixture["physics"]["gravity"],
        ball["restitution"],
        n_events,
    )


def poly_eval_mp(coeffs: list[mp.mpf], x: mp.mpf) -> mp.mpf:
    acc = mp.mpf("0")
    for c in reversed(coeffs):
        acc = acc * x + c
    return acc


def poly_deriv_mp(coeffs: list[mp.mpf]) -> list[mp.mpf]:
    return [c * i for i, c in enumerate(coeffs)][1:] or [mp.mpf("0")]


def reflect_mp(coeffs: list[mp.mpf], x: mp.mpf, vx: mp.mpf, vy: mp.mpf, e: mp.mpf) -> tuple[mp.mpf, mp.mpf]:
    dp = poly_eval_mp(poly_deriv_mp(coeffs), x)
    nx = -dp
    ny = mp.mpf("1")
    length = mp.sqrt(nx * nx + ny * ny)
    nx /= length
    ny /= length
    vn = vx * nx + vy * ny
    return vx - (1 + e) * vn * nx, vy - (1 + e) * vn * ny


def ref_trace(fixture: dict[str, Any], n_events: int) -> tuple[list[tuple[mp.mpf, mp.mpf, mp.mpf]], list[State]]:
    events = fixture_ref_events(fixture, n_events)
    ball = fixture["initial_state"][0]
    coeffs = [mp.mpf(c) for c in fixture["curve"]["coeffs"]]
    g = mp.mpf(fixture["physics"]["gravity"])
    e = mp.mpf(ball["restitution"])
    state = State(
        mp.mpf(ball["pos"]["x"]),
        mp.mpf(ball["pos"]["y"]),
        mp.mpf(ball["vel"]["vx"]),
        mp.mpf(ball["vel"]["vy"]),
        mp.mpf("0"),
    )
    states_after: list[State] = []
    for t_abs, x_hit, y_hit in events:
        dt = t_abs - state.t_abs
        vy_contact = state.vy - g * dt
        vx_out, vy_out = reflect_mp(coeffs, x_hit, vy=vy_contact, vx=state.vx, e=e)
        state = State(x_hit, y_hit, vx_out, vy_out, t_abs)
        states_after.append(state)
    return events, states_after


def frac_from_float_string(value: Any) -> Fraction:
    return Fraction(str(value))


def frac_from_mpf(value: mp.mpf) -> Fraction:
    return Fraction(mp.nstr(value, 70))


def dt_dx(engine: dict[str, Any], ref: tuple[mp.mpf, mp.mpf, mp.mpf]) -> tuple[Fraction, Fraction]:
    rt, rx, _ = ref
    return abs(frac_from_float_string(engine["t"]) - frac_from_mpf(rt)), abs(
        frac_from_float_string(engine["s"]) - frac_from_mpf(rx)
    )


def print_flat_series(flat: dict[str, Any], flat_engine: list[dict[str, Any]], flat_ref: list[tuple[mp.mpf, mp.mpf, mp.mpf]]) -> None:
    print("PART C1 flat |dt| series vs independent reference (run:%s)" % RUN_ID)
    for seq in [0, 32, 63, 96, 128, 160, 199]:
        dt, dx = dt_dx(flat_engine[seq], flat_ref[seq])
        print(
            "seq=%03d dt=%.12e dx=%.12e engine_t=%.17g ref_t=%s"
            % (seq, float(dt), float(dx), float(flat_engine[seq]["t"]), mp.nstr(flat_ref[seq][0], 24))
        )


def flat_absolute_counterfactual(flat: dict[str, Any], flat_engine: list[dict[str, Any]], flat_ref: list[tuple[mp.mpf, mp.mpf, mp.mpf]]) -> None:
    ball = flat["initial_state"][0]
    x0 = float(ball["pos"]["x"])
    y0 = float(ball["pos"]["y"])
    vx = float(ball["vel"]["vx"])
    g = float(flat["physics"]["gravity"])
    first_dt = math.sqrt(2.0 * y0 / g)
    interval = 2.0 * first_dt
    worst_abs_dt = 0.0
    worst_abs_seq = -1
    worst_chain_dt = 0.0
    worst_chain_seq = -1
    for seq, ref in enumerate(flat_ref):
        t_abs = first_dt + interval * float(seq)
        x_abs = x0 + vx * t_abs
        ref_t = float(frac_from_mpf(ref[0]))
        abs_dt = abs(t_abs - ref_t)
        if abs_dt > worst_abs_dt:
            worst_abs_dt = abs_dt
            worst_abs_seq = seq
        chain_dt = float(dt_dx(flat_engine[seq], ref)[0])
        if chain_dt > worst_chain_dt:
            worst_chain_dt = chain_dt
            worst_chain_seq = seq
        if seq in (0, 199):
            print(
                "absolute_probe seq=%d t=%.17g x=%.17g ref_t=%s"
                % (seq, t_abs, x_abs, mp.nstr(ref[0], 24))
            )
    print("PART C2 actual_chained_worst_dt=%.12e seq=%d (run:%s)" % (worst_chain_dt, worst_chain_seq, RUN_ID))
    print("PART C2 absolute_from_initial_worst_dt=%.12e seq=%d (run:%s)" % (worst_abs_dt, worst_abs_seq, RUN_ID))


def poly_eval_float(coeffs: list[float], x: float) -> float:
    acc = 0.0
    for c in reversed(coeffs):
        acc = acc * x + c
    return acc


def normal_float(coeffs: list[float], x: float) -> tuple[float, float]:
    deriv = 0.0
    for k in range(len(coeffs) - 1, 0, -1):
        deriv = deriv * x + k * coeffs[k]
    nx = -deriv
    ny = 1.0
    length = math.sqrt(nx * nx + ny * ny)
    return nx / length, ny / length


def reflect_float(coeffs: list[float], x: float, vx: float, vy: float, e: float) -> tuple[float, float]:
    nx, ny = normal_float(coeffs, x)
    vn = vx * nx + vy * ny
    return vx - (1.0 + e) * vn * nx, vy - (1.0 + e) * vn * ny


def collision_poly_time_float(coeffs: list[float], state: DoubleState, g: float) -> list[float]:
    # Compose curve(x0 + vx*t) - (y0 + vy*t - 0.5*g*t*t), ascending coeffs.
    x_poly = [state.x, state.vx]
    out = [0.0]
    power = [1.0]
    for c in coeffs:
        if c != 0.0:
            if len(out) < len(power):
                out.extend([0.0] * (len(power) - len(out)))
            for i, p in enumerate(power):
                out[i] += c * p
        new_power = [0.0] * (len(power) + 1)
        for i, p in enumerate(power):
            new_power[i] += p * x_poly[0]
            new_power[i + 1] += p * x_poly[1]
        power = new_power
    if len(out) < 3:
        out.extend([0.0] * (3 - len(out)))
    out[0] -= state.y
    out[1] -= state.vy
    out[2] += 0.5 * g
    while len(out) > 1 and out[-1] == 0.0:
        out.pop()
    return out


def bisect_root_float(coeffs: list[float], lo: float, hi: float) -> float:
    fa = poly_eval_float(coeffs, lo)
    for _ in range(80):
        mid = 0.5 * (lo + hi)
        if not (lo < mid < hi):
            break
        fm = poly_eval_float(coeffs, mid)
        if fm == 0.0:
            return mid
        if fa * fm <= 0.0:
            hi = mid
        else:
            lo = mid
            fa = fm
    return 0.5 * (lo + hi)


def vca_time_probe(coeffs: list[float], state: DoubleState, g: float, e: float, x_bound: float) -> dict[str, Any]:
    q = collision_poly_time_float(coeffs, state, g)
    if abs(poly_eval_float(q, 0.0)) <= 1e-14:
        # Deflate the departure root approximately by dropping one zero root.
        q = q[1:] if len(q) > 1 else [0.0]
    t_lo = math.nextafter(0.0, math.inf)
    disc = state.vy * state.vy + 2.0 * g * state.y
    t_flight = max(0.1, (state.vy + math.sqrt(max(0.0, disc))) / g)
    scan_hi = max(t_flight * 2.0, t_flight + 1.0)
    nseg = max(32, min(4096, int(math.ceil(scan_hi / max(t_flight / 40.0, sys.float_info.epsilon)))))
    prev_t = t_lo
    prev_v = poly_eval_float(q, prev_t)
    bracket: tuple[float, float] | None = None
    for i in range(1, nseg + 1):
        t = t_lo + (scan_hi - t_lo) * i / nseg
        v = poly_eval_float(q, t)
        if v == 0.0:
            bracket = (t, t)
            break
        if prev_v * v < 0.0:
            bracket = (prev_t, t)
            break
        prev_t, prev_v = t, v
    if bracket is None:
        return {"found": False, "path": "time_scan", "nseg": nseg}
    root_t = bracket[0] if bracket[0] == bracket[1] else bisect_root_float(q, bracket[0], bracket[1])
    x_hit = state.x + state.vx * root_t
    in_domain = abs(x_hit) <= abs(x_bound) + 1e-12
    y_hit = poly_eval_float(coeffs, x_hit)
    vy_contact = state.vy - g * root_t
    vx_out, vy_out = reflect_float(coeffs, x_hit, state.vx, vy_contact, e)
    return {
        "found": bool(in_domain),
        "path": "time_scan",
        "t_rel": root_t,
        "t_abs": state.t_abs + root_t,
        "x": x_hit,
        "y": y_hit,
        "vx_out": vx_out,
        "vy_out": vy_out,
        "nseg": nseg,
        "in_domain": in_domain,
    }


def parabola_analysis(para: dict[str, Any], para_engine: list[dict[str, Any]], para_ref: list[tuple[mp.mpf, mp.mpf, mp.mpf]], para_states: list[State]) -> None:
    print("PART B1 parabola first divergence >1e-12 (run:%s)" % RUN_ID)
    first = None
    for seq in range(min(len(para_engine), len(para_ref))):
        dt, dx = dt_dx(para_engine[seq], para_ref[seq])
        if dt > Fraction(1, 10**12) or dx > Fraction(1, 10**12):
            first = (seq, dt, dx)
            break
    if first is None:
        print("first_divergence_seq=none_within_engine_events")
    else:
        seq, dt, dx = first
        print(
            "first_divergence_seq=%d dt=%.12e dx=%.12e engine_t=%.17g engine_x=%.17g ref_t=%s ref_x=%s"
            % (
                seq,
                float(dt),
                float(dx),
                float(para_engine[seq]["t"]),
                float(para_engine[seq]["s"]),
                mp.nstr(para_ref[seq][0], 24),
                mp.nstr(para_ref[seq][1], 24),
            )
        )
        print("first_divergence_context")
        for ctx in range(max(0, seq - 2), min(len(para_engine), seq + 3)):
            print(
                "engine seq=%d t=%.17g x=%.17g | ref_t=%s ref_x=%s"
                % (
                    ctx,
                    float(para_engine[ctx]["t"]),
                    float(para_engine[ctx]["s"]),
                    mp.nstr(para_ref[ctx][0], 24),
                    mp.nstr(para_ref[ctx][1], 24),
                )
            )
    print("engine_last3_before_stop")
    for row in para_engine[-3:]:
        print(
            "seq=%s t=%.17g x=%.17g vx_out=%.17g"
            % (row.get("seq"), float(row["t"]), float(row["s"]), float(row["vx"]))
        )
    print("independent seq20-22 states")
    for seq in [20, 21, 22]:
        st = para_states[seq]
        ev = para_ref[seq]
        print(
            "seq=%d t=%s x=%s y=%s vx_out=%s vy_out=%s"
            % (
                seq,
                mp.nstr(ev[0], 24),
                mp.nstr(ev[1], 24),
                mp.nstr(ev[2], 24),
                mp.nstr(st.vx, 24),
                mp.nstr(st.vy, 24),
            )
        )
    coeffs_f = [float(Fraction(c)) for c in para["curve"]["coeffs"]]
    g = float(para["physics"]["gravity"])
    e = float(para["initial_state"][0]["restitution"])
    x_bound = float(para["curve"]["domain"][1])
    correct = para_states[21]
    correct_state = DoubleState(float(correct.x), float(correct.y), float(correct.vx), float(correct.vy), float(correct.t_abs))
    probe = vca_time_probe(coeffs_f, correct_state, g, e, x_bound)
    print("PART B2 VCA time-scan probe from independent seq21 state (run:%s)" % RUN_ID)
    print(json.dumps(probe, sort_keys=True))


def timing_translation(flat: dict[str, Any], worst_dt: float) -> None:
    getcontext().prec = 50
    first_t = Decimal(flat["reference_events"][0]["t"])
    second_t = Decimal(flat["reference_events"][1]["t"])
    interval = second_t - first_t
    rate = Decimal(1) / interval
    worst = Decimal(str(worst_dt))
    sample_48k = worst * Decimal(48000)
    bpm_120_beat = Decimal("0.5")
    beat_fraction = worst / bpm_120_beat
    print("PART C3 event_interval_s=%s event_rate_hz=%s (run:%s)" % (interval, rate, RUN_ID))
    print("PART C3 worst_dt_s=%s sample_fraction_at_48k=%s beat_fraction_at_120bpm=%s" % (worst, sample_48k, beat_fraction))


def main() -> int:
    print("run_id=%s" % RUN_ID)
    print("repo=%s" % REPO_ROOT)
    print("python=%s" % sys.version.split()[0])
    engine_bin = find_run_scenario()
    print("engine_bin=%s" % engine_bin)
    write_manifest(engine_bin)
    print("manifest=%s" % os.path.relpath(MANIFEST_PATH, REPO_ROOT))
    flat = load_fixture(FLAT_ID)
    para = load_fixture(PARA_ID)
    flat_ref = fixture_ref_events(flat, HORIZON)
    para_ref, para_states = ref_trace(para, 30)
    flat_engine = run_engine_body_only(flat, HORIZON)
    para_engine = run_engine_body_only(para, HORIZON)
    print("engine_counts flat=%d parabola=%d" % (len(flat_engine), len(para_engine)))
    parabola_analysis(para, para_engine, para_ref, para_states)
    print_flat_series(flat, flat_engine, flat_ref)
    flat_absolute_counterfactual(flat, flat_engine, flat_ref)
    worst_chain = max(float(dt_dx(flat_engine[i], flat_ref[i])[0]) for i in range(len(flat_engine)))
    timing_translation(flat, worst_chain)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
