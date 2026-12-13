#!/usr/bin/env python3
"""B6.1: writes Bounce's factory presets to assets/presets/*.bounce.

Each preset is a setup in the host-state format (live_playback.hpp, version 9) with a
"preset" block (name, about, order). The geometry is computed here so it can be checked and
changed; the numbers that matter are explained beside each preset. Chosen with
build/default/src/plugin/bounce-preset-explore (loops, orbits, lost balls; journal B6.1).

Rules every preset follows (found while exploring):
  * The line rises above the ball line at both ends (rims at y >= 9 for a ball line at 7-7.6):
    with elastic bounces no ball can climb higher than it started, so none leaves (D43).
  * No ball comes back down onto the point it just left, except straight down onto flat ground
    or the centre: the engine misses that contact today (B1.6). Exact closed orbits from rest
    all do it, so the loops here are vertical bounces on flat steps, or hops between walls
    placed so a hop never returns onto its own spot.
  * No domes (a hump curving downward): drops on their rising half pass through (B1.6).
  * Each was played 10 minutes headless with no ball lost (bounce-preset-explore).

Run:  python3 tools/presets/make_presets.py   (then rebuild: the plugin embeds the files)
"""
import json
import os

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
OUT = os.path.join(ROOT, "assets", "presets")


# ---- lines -------------------------------------------------------------------------------

def seg(a, b, c):
    return {"kind": "quadratic", "controls": [list(a), list(b), list(c)]}


def straight(a, b):
    """A straight piece as a quadratic (its control at the midpoint)."""
    return seg(a, ((a[0] + b[0]) / 2, (a[1] + b[1]) / 2), b)


def polyline(points):
    return [straight(points[i], points[i + 1]) for i in range(len(points) - 1)]


def terraces(floors, w, riser=0.06, wall=(6.0, 9.5)):
    """A symmetric line of flat steps: floors[i] is the height of the step under pitch zone i
    (|x| in [i w, (i + 1) w)), joined by steep risers `riser` wide at the zone edges, and a
    wall from the last step up to `wall`. A ball dropped on a step bounces straight up and
    down forever, its period set by its height above the step."""
    right = []
    n = len(floors)
    for i, y in enumerate(floors):
        a = i * w + riser / 2
        b = (i + 1) * w - (riser / 2 if i < n - 1 else 0.0)
        if i > 0:
            right.append((a, y))
        right.append((b, y))
    right.append(wall)
    left = [(-x, y) for (x, y) in reversed(right)]
    return polyline(left + right)


def box(half, floor=0.5, top=9.5):
    """A flat floor between two vertical walls at x = ±half."""
    return [straight((-half, top), (-half, floor)), straight((-half, floor), (half, floor)),
            straight((half, floor), (half, top))]


def hump(cx, cy, peak, wall=9.5):
    """Two bowls meeting at a pointed peak at the centre (both halves curve upward)."""
    return [seg((-6, wall), (-cx, cy), (0, peak)), seg((0, peak), (cx, cy), (6, wall))]


def bowl(rim=9.0, bottom=0.5):
    """The default line's parabola, its rims raised above the ball line."""
    return [seg((-6, rim), (-3, bottom), (0, bottom)), seg((0, bottom), (3, bottom), (6, rim))]


# ---- setups ------------------------------------------------------------------------------

def preset(order, name, about, curve, *, gravity=11.0, p0, p1, count, balls=None, pitch=None,
           notes=None, tempo=None, restart_bars=0, trace=True):
    d = {
        "schema": "bounce-plugin-setup",
        "version": 9,
        "preset": {"name": name, "about": about, "order": order},
        "gravity": gravity,
        "line": {"count": count, "p0": list(p0), "p1": list(p1)},
        "transport": {"follow_host": True, "restart_bars": restart_bars},
        "pitch": {"source": "position", "root": 48, "scale": "major",
                  "custom": list(range(12)), "range_octaves": 2, "transpose": 0,
                  "field_half_width": 6.0, "field_fit": True},
        "notes": {"length": "fixed", "length_ms": 100, "air_percent": 50,
                  "velocity_min": 1, "velocity_max": 127, "velocity_curve": 0.0},
        "tempo": {"lock": False, "fall_beats": 2, "bpm": 120, "quantize": "off", "swing": 50},
        "view": {"orbit_trace": trace, "scale": 1},
        "curve": {"family": "piecewise-bezier", "segments": curve},
    }
    for key, extra in (("pitch", pitch), ("notes", notes), ("tempo", tempo)):
        if extra:
            d[key].update(extra)
    if balls is not None:
        d["balls"] = balls
    return d


def at_rest(xs, y):
    return [{"ball_id": i, "x": x, "y": y, "vx": 0.0, "vy": 0.0, "restitution": 1.0}
            for i, x in enumerate(xs)]


def single(balls):
    """B7.9: balls placed (and thrown) by hand, not the ball line's (version 9)."""
    return [dict(b, single=True) for b in balls]


PRESETS = []

# 1. Pendulum: a pendulum wave. Tempo lock, a 2-beat fall: a ball h above its step bounces
#    every 2 F sqrt(h / H) beats, H = 7 (the centre drop). Ball i (on pitch zone i) gets
#    h_i = H (4 / (4 + i))^2, so it hits 4 + i times in 16 beats: they start together, spread
#    into a ripple and meet again every 4 bars. Major pentatonic on D, 2 octaves: 11 zones.
N, W = 11, 6.0
w = W / N
top, H = 7.5, 7.0
floors = [top - H * (4.0 / (4 + i)) ** 2 for i in range(8)]
PRESETS.append(preset(
    1, "Pendulum", "8 balls drift apart and meet again every 4 bars",
    terraces(floors, w), p0=(0.5 * w, top), p1=(7.5 * w, top), count=8,
    pitch={"root": 50, "scale": "pentatonic", "range_octaves": 2},
    tempo={"lock": True, "fall_beats": 2, "bpm": 96},
    notes={"length": "fixed", "length_ms": 240, "velocity_min": 20, "velocity_max": 127}))

# 2. Clockwork: 2, 3, 4, 5, 6 and 7 hits a bar, one ball each, on D dorian (one octave: 8
#    zones). A 1-beat fall: P = 4 / n beats needs h = H (2 / n)^2.
N, W = 8, 6.0
w = W / N
hits = [2, 3, 4, 5, 6, 7]
floors = [top - H * (2.0 / n) ** 2 for n in hits]
PRESETS.append(preset(
    2, "Clockwork", "2 against 3 against 4 … against 7, one bar",
    terraces(floors, w), p0=(0.5 * w, top), p1=(5.5 * w, top), count=6,
    pitch={"root": 50, "scale": "dorian", "range_octaves": 1},
    tempo={"lock": True, "fall_beats": 1, "bpm": 100},
    notes={"length": "fixed", "length_ms": 80, "velocity_min": 70, "velocity_max": 110},
    trace=False))

# 3. Mirrored run: two balls thrown sideways in a walled box. A hop lasts 2 F = 1/2 beat and
#    covers one pitch zone (ball 0) or two (ball 1): a C major scale down to the centre and up
#    again, and the same in thirds. Walls at 8 zone widths, landings 0.35 / 0.65 into a zone,
#    so a hop that meets a wall never comes back onto its own spot (B1.6). Loops every 4 s.
N, w, F = 8, 0.7, 0.25
X = N * w
x0 = -(N - 1) * w - 0.35 * w
x1 = (N - 1) * w + 0.35 * w
PRESETS.append(preset(
    3, "Mirrored run", "a scale down to the centre and up again, and in thirds",
    box(X), p0=(x0, top), p1=(x1, top), count=0,
    balls=single([{"ball_id": 0, "x": x0, "y": top, "vx": w / F, "vy": 0.0, "restitution": 1.0},
                  {"ball_id": 1, "x": x1, "y": top, "vx": -2 * w / F, "vy": 0.0,
                   "restitution": 1.0}]),
    pitch={"root": 48, "scale": "major", "range_octaves": 1, "field_half_width": X},
    tempo={"lock": True, "fall_beats": F, "bpm": 120},
    notes={"length": "fixed", "length_ms": 110, "velocity_min": 85, "velocity_max": 112}))

# 4. Figures: three balls near closed orbits of the raised bowl (dropped from y = 7 at the x
#    where their 4th, 5th, 6th contact meets the line square-on, then nudged by 0.003-0.01 so
#    they never fall back onto their own spot, B1.6): three palindromic melodies of 7, 9 and
#    11 notes that almost repeat and slowly turn.
xs = [1.1137727786960392 + 0.01, 2.3744753285506883 + 0.01, 3.1927797109672373 + 0.003]
PRESETS.append(preset(
    4, "Figures", "three melodies that almost repeat, slowly turning",
    bowl(), gravity=9.0, p0=(xs[0], 7.0), p1=(xs[-1], 7.0), count=0,
    balls=single(at_rest(xs, 7.0)),
    pitch={"root": 57, "scale": "minor", "range_octaves": 2},
    notes={"length": "next_hit", "velocity_min": 30, "velocity_max": 110}))

# 5. Weather: 16 balls over two bowls and a peak: chaos, never the same twice.
PRESETS.append(preset(
    5, "Weather", "16 balls over a peak: chaos, never the same",
    hump(3.4, -0.6, 2.4), gravity=14.0, p0=(-5.0, 7.5), p1=(5.0, 7.0), count=16,
    pitch={"root": 45, "scale": "pentatonic", "range_octaves": 3},
    notes={"length": "fixed", "length_ms": 140, "velocity_curve": -0.25}))

# 6. Groove: 7 balls in tempo, quantized to 1/16 with 62 % swing; in a host it starts again
#    every 2 bars, so the riff repeats.
PRESETS.append(preset(
    6, "Groove", "1/16, swung 62 %; in a host it restarts every 2 bars",
    hump(3.6, -0.2, 1.8), p0=(-4.7, 7.3), p1=(4.3, 6.6), count=7,
    pitch={"root": 45, "scale": "minor", "range_octaves": 1},
    tempo={"lock": True, "fall_beats": 1, "bpm": 108, "quantize": "1/16", "swing": 62},
    notes={"length": "fixed", "length_ms": 90, "velocity_min": 25, "velocity_max": 120,
           "velocity_curve": 0.25},
    restart_bars=2))

# 7. Rain: 100 balls (a ball line slightly tilted, so no two are mirror twins), short soft
#    notes on a 1/16 triplet grid.
PRESETS.append(preset(
    7, "Rain", "100 balls, short soft notes on 1/16 triplets",
    bowl(), gravity=12.0, p0=(-5.2, 7.6), p1=(4.9, 7.25), count=100,
    pitch={"root": 60, "scale": "pentatonic", "range_octaves": 3},
    tempo={"quantize": "1/16t", "bpm": 96},
    notes={"length": "fixed", "length_ms": 35, "velocity_min": 10, "velocity_max": 90,
           "velocity_curve": -0.5},
    trace=False))

# 8. Tide: three balls, low gravity, a deep bowl; each note lasts almost its whole flight.
PRESETS.append(preset(
    8, "Tide", "slow and low; each note holds through the flight",
    [seg((-6, 9.5), (-2.5, -3.0), (0, 0.3)), seg((0, 0.3), (2.5, -3.0), (6, 9.5))],
    gravity=2.25, p0=(-4.2, 7.2), p1=(3.0, 6.0), count=3,
    pitch={"root": 33, "scale": "minor", "range_octaves": 1},
    notes={"length": "air_time", "air_percent": 95, "velocity_min": 50, "velocity_max": 100}))

# 9. Chimes: Classic pitch, each ball its own note (60 + ball % 24), wherever it lands.
PRESETS.append(preset(
    9, "Chimes", "Classic pitch: each of 24 balls rings its own note",
    hump(3.4, -0.6, 2.4), gravity=6.0, p0=(-4.6, 8.0), p1=(4.4, 6.3), count=24,
    pitch={"source": "classic"},
    notes={"length": "fixed", "length_ms": 400, "velocity_curve": 0.5}))

# 10. Glass: strong gravity, a narrow steep bowl, a custom five-note scale (0 2 3 7 8) over 4
#     octaves an octave up; harder hits play softer (velocity min > max).
PRESETS.append(preset(
    10, "Glass", "fast and high; a five-note scale, harder hits softer",
    [seg((-6, 9.5), (-1.2, -2.5), (0, 0.4)), seg((0, 0.4), (1.2, -2.5), (6, 9.5))],
    gravity=25.0, p0=(-3.0, 7.4), p1=(2.6, 7.0), count=12,
    pitch={"root": 60, "scale": "custom", "custom": [0, 2, 3, 7, 8], "range_octaves": 4,
           "transpose": 12},
    notes={"length": "fixed", "length_ms": 60, "velocity_min": 100, "velocity_max": 30}))


def file_name(p):
    return f"{p['preset']['order']:02d} {p['preset']['name']}.bounce"


if __name__ == "__main__":
    os.makedirs(OUT, exist_ok=True)
    for old in os.listdir(OUT):
        if old.endswith(".bounce"):
            os.remove(os.path.join(OUT, old))
    for p in PRESETS:
        with open(os.path.join(OUT, file_name(p)), "w") as f:
            json.dump(p, f, indent=1, ensure_ascii=False)
            f.write("\n")
        print("wrote", file_name(p))
