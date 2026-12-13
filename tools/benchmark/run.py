#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Run the unchanged core, live playback and block processor, entirely headless."""
import argparse
import hashlib
import json
import math
import platform
import struct
import subprocess
import sys
from decimal import Decimal as D, getcontext
from pathlib import Path

from cases import BOWL, cases, references

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
BUILD = ROOT / "build/session1"
EVENT = struct.Struct("<9d")
STATE = struct.Struct("<2d")
getcontext().prec = 60


def check(ok, message):
    if not ok:
        raise ValueError(message)


def probe(c, mode, audit=False):
    data = c.get("coefficients") or c["segments"]
    args = [mode, c["limit"], c.get("balls", 1), c.get("block", 0), c.get("rate", 0),
            *c["state"], c["restitution"], c["xmax"], len(data),
            *(data if mode == "poly" else sum(data, []))]
    if mode == "spread":
        args.extend(sum(c["line"], []))
    command = [BUILD / "probe"] + (["audit"] if audit else [])
    return subprocess.check_output(command, input=" ".join(map(str, args)).encode(), timeout=180)


def capture(c, mode):
    first = probe(c, mode)
    replay = probe(c, mode, True)
    us, count = STATE.unpack_from(first)
    size = int(count)*EVENT.size
    check(len(first) == 16+size and STATE.unpack_from(replay)[1] == count, "bad count")
    stream = first[16:]
    states = replay[16+size:]
    check(len(states) == (0 if mode == "bezier" else count*STATE.size), "bad audit")
    return stream, states, dict(events=int(count), replay_equal=stream == replay[16:16+size],
                                event_sha256=hashlib.sha256(stream).hexdigest(),
                                cpu_us_per_event=us/count if count else None)


def measure(c, stream, states, trace):
    ref, info = references(c)
    n = len(stream)//EVENT.size
    limit = info["hits"] if info["method"] == "analytical probe" else c["limit"]
    result = dict(reference=info, count_delta=n-limit, non_increasing=0,
                  duplicate_contacts=0, near_rehits=0, bad_ids=0, first_sequence_change=None)
    _, y0, vx0, vy0, g = c["state"]
    energy0 = (vx0**2 + vy0**2)/2 + g*y0
    worst_energy = 0
    previous_t, previous_x, previous_error = 0, None, D(0)
    worst_t = worst_x = worst_interval = 0
    checkpoints = {}
    period = info.get("hits_per_period")
    end = 1 + 10000*period if period else None
    samples = {1, 10, 100, 1000, 10000, 20000, 50000, end, min(info["hits"], n)}
    first_large = None
    for i, event in enumerate(EVENT.iter_unpack(stream), 1):
        t, x, speed, nx, ny, vx, ball, seq, schema = event
        check(all(map(math.isfinite, event)), "non-finite event")
        bad = (seq != i-1 or ball != 0 or schema != 1)
        result["bad_ids"] += bad
        result["non_increasing"] += t <= previous_t
        result["duplicate_contacts"] += t == previous_t and x == previous_x
        near = i > 1 and 0 < t-previous_t <= 1e-9 and abs(x-previous_x) <= 1e-9
        result["near_rehits"] += near
        changed = bad or t <= previous_t or near or i > limit
        if states:
            y, vy = STATE.unpack_from(states, (i-1)*STATE.size)
            energy = (vx*vx + vy*vy)/2 + g*y
            check(math.isfinite(energy), "non-finite energy")
            worst_energy = max(worst_energy, abs(energy/energy0-1))
        if i <= info["hits"]:
            rt, rx = next(ref)
            signed = D(t) - rt
            dt, dx = float(signed), float(D(x)-rx)
            interval = float(signed - previous_error)
            previous_error = signed
            worst_t = max(worst_t, abs(dt))
            worst_x = max(worst_x, abs(dx))
            if i > 1:
                worst_interval = max(worst_interval, abs(interval))
            if first_large is None and max(abs(dt), abs(dx)) > 1e-6:
                first_large = i
            if c["reference"] in ("symmetric", "wedge"):
                changed |= (x > 0) != (rx > 0) or x == 0
            if period:
                # A shift of half an expected spacing changes the nearest beat.
                changed |= abs(signed) >= rt/(2*i-1)
            if trace:
                trace.write(struct.pack("<ddd", dt, interval, dx))
            if i in samples:
                checkpoints[i] = dt
            if i == end:
                result["through_10000_periods"] = dict(hit=i, peak_s=worst_t,
                                                       peak_x=worst_x, peak_interval_s=worst_interval)
        if changed and result["first_sequence_change"] is None:
            result["first_sequence_change"] = i
        previous_t, previous_x = t, x
    if n < limit and result["first_sequence_change"] is None:
        result["first_sequence_change"] = n+1
    if n:
        result.update(last_t=previous_t, last_x=previous_x)
    if states:
        result["peak_relative_energy"] = worst_energy
    if checkpoints:
        result.update(signed_s=checkpoints, peak_s=worst_t, peak_x=worst_x,
                      peak_interval_s=worst_interval if len(checkpoints) > 1 else None,
                      first_over_1e_6=first_large)
    return result


def trajectories(c):
    modes = ["poly"] if c["coefficients"] else ["live"]
    if c["segments"] and not c.get("playback_only"):
        modes.append("bezier")
    row = dict(input=c)
    for mode in modes:
        stream, states, row[mode] = capture(c, mode)
        if mode == modes[0]:
            primary = stream
            trace = BUILD / (c["name"] + ".f64")
            with trace.open("wb") as file:
                row["metrics"] = measure(c, stream, states, file)
        else:
            row["core_live_equal"] = primary == stream
            if primary != stream:
                row["core_metrics"] = measure(c, stream, states, None)
    m = row["metrics"]
    delta = m["count_delta"]
    peak = f'{m["peak_s"]:.3g} s' if "peak_s" in m else "n/a"
    print(f'{c["name"]:17} {row[modes[0]]["events"]:6} hits  count delta {delta:+d}  '
          f'peak time error {peak}  first sequence change {m["first_sequence_change"]}', flush=True)
    return row


def block_cases():
    for frames in (32, 128, 512):
        for mode in ("spread", "blocks"):
            # 12 seconds, exactly divisible by all three block sizes.
            c = dict(mode=mode, block=frames, rate=48000, limit=576000//frames,
                     balls=100, restitution=1)
            if mode == "blocks":
                c.update(segments=BOWL, state=[0, 1, 8, 0, 64], xmax=2)
            else:
                c.update(segments=[[-6, 9, -3, .5, 0, .5], [0, .5, 3, .5, 6, 9]],
                         state=[0, 7, 0, 0, 11], line=[[-5, 7], [5, 7]], xmax=6)
            yield c


def timing(values, budget):
    values = sorted(values)
    return dict(mean_us=sum(values)/len(values), p99_us=values[math.ceil(.99*len(values))-1],
                max_us=values[-1], over_budget=sum(v > budget for v in values))


def process(c):
    data = probe(c, c["mode"])
    cursor = hits = notes = largest = bad = 0
    digest = hashlib.sha256()
    cpu, wall, bursts, burst_wall = [], [], [], []
    budget = 1e6*c["block"]/c["rate"]
    samples = []
    for i in range(c["limit"]):
        us, elapsed, n, m = struct.unpack_from("<4d", data, cursor)
        cpu.append(us)
        wall.append(elapsed)
        n, m = int(n), int(m)
        largest = max(largest, n)
        start = cursor + 16  # include the two counts and everything except clocks
        cursor += 32
        if n == 100:
            bursts.append(us)
            burst_wall.append(elapsed)
        for _ in range(n):
            t, x, y, nx, ny, speed, ball, seq = struct.unpack_from("<8d", data, cursor)
            cursor += 64
            bad += seq != hits or (c["mode"] == "blocks" and
                                  (ball != hits % 100 or t != .125 + .25*(hits//100)))
            hits += 1
        for _ in range(m):
            kind, pitch, velocity, channel, offset, ball, t = struct.unpack_from("<7d", data, cursor)
            cursor += 56
            if kind == 0:
                samples.append(i*c["block"] + int(offset))
                notes += 1
        digest.update(data[start:cursor])
    check(cursor == len(data), "misaligned block stream")
    row = dict(input=c, hits=hits, note_ons=notes, max_hits_per_block=largest, bad_hits=bad,
               stream_sha256=digest.hexdigest(), budget_us=budget, cpu=timing(cpu, budget),
               wall=timing(wall, budget), bursts_100=len(bursts))
    if bursts:
        row["burst_cpu"] = timing(bursts, budget)
        row["burst_wall"] = timing(burst_wall, budget)
    if c["mode"] == "blocks":
        row["expected_hits"] = 4800
        row["on_samples_equal"] = samples == list(range(6000, 576000, 12000))
    return row


def blocks(c):
    row = process(c)
    row["replay_equal"] = row["stream_sha256"] == process(c)["stream_sha256"]
    print(c["mode"], c["block"], row["hits"], "hits, max CPU us", row["cpu"]["max_us"], flush=True)
    return row


def environment():
    def git(*args):
        return subprocess.check_output(["git", *args], cwd=ROOT, text=True).strip()
    compiler, flags, fp = (BUILD/"compiler.txt").read_text().splitlines()
    return dict(revision=git("rev-parse", "HEAD"),
                production_changes=git("status", "--short", "--", "src", "config"),
                system=platform.platform(), kernel=platform.version(),
                python=platform.python_version(), compiler=compiler, flags=flags.strip(),
                fp_flags=fp.split(";"), clock="CLOCK_THREAD_CPUTIME_ID",
                driver_sha256={f: hashlib.sha256((HERE/f).read_bytes()).hexdigest()
                               for f in ("run.py", "probe.cpp", "cases.py", "CMakeLists.txt")})


def stable(obj):
    # Timing noise and provenance are not equivalence failures.
    if isinstance(obj, dict):
        return {k: stable(v) for k, v in obj.items()
                if k not in ("environment", "cpu_us_per_event", "cpu", "wall", "burst_cpu", "burst_wall")}
    if isinstance(obj, list):
        return [stable(v) for v in obj]
    return obj


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--check", action="store_true", help="compare deterministic results to baseline.json")
    args = parser.parse_args()
    subprocess.run(["cmake", "-S", HERE, "-B", BUILD, "-DCMAKE_BUILD_TYPE=Release"], check=True)
    subprocess.run(["cmake", "--build", BUILD, "--target", "probe", "--parallel", "4"], check=True)
    result = dict(schema=1, environment=environment(),
                  trajectories={c["name"]: trajectories(c) for c in cases()},
                  blocks=[blocks(c) for c in block_cases()])
    output = BUILD/"results.json"
    output.write_text(json.dumps(result, indent=2, allow_nan=False) + "\n")
    print(output)
    runs = [r[mode] for r in result["trajectories"].values()
            for mode in ("poly", "live", "bezier") if mode in r]
    ok = all(v["replay_equal"] for v in runs + result["blocks"])
    if not ok:
        print("Replay differs", file=sys.stderr)
    if args.check:
        expected = stable(json.loads((HERE/"baseline.json").read_text()))
        actual = stable(json.loads(output.read_text()))
        for key in expected.keys() | actual.keys():
            if expected.get(key) != actual.get(key):
                print("Baseline differs:", key, file=sys.stderr)
                ok = False
        if ok:
            print("Deterministic results match the recorded baseline, including known limitations.")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
