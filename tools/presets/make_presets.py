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
Two more, found with presets 11-21:
  * No damped balls (restitution < 1): they fall through the line as they come to rest.
  * No overhangs: the line goes left to right, or straight up.

Run:  python3 tools/presets/make_presets.py   (then rebuild: the plugin embeds the files)
"""
import json
import math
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


def right_angle(half=7.0, bottom=-0.5):
    """Two walls at 45 degrees. See "The right-angled V" below."""
    return [straight((-half, half + bottom), (0, bottom)),
            straight((0, bottom), (half, half + bottom))]


def parabola(focal, x0, left, right, bottom=0.0):
    """The parabola of focal length `focal`, its lowest point at x0, as two pieces."""
    def y(x):
        return bottom + (x - x0) ** 2 / (4 * focal)

    def piece(a, b):
        return seg((a, y(a)), ((a + b) / 2, y(a) + (a - x0) * (b - a) / (4 * focal)), (b, y(b)))
    return [piece(left, x0), piece(x0, right)]


def walled(line, top=9.5):
    """The line with an upright wall at each end."""
    a, b = line[0]["controls"][0], line[-1]["controls"][2]
    return [straight((a[0], top), a)] + line + [straight(b, (b[0], top))]


def landscape(points):
    """Smooth hills: each inner point pulls the line towards it (joints at the midpoints)."""
    mids = [((a[0] + b[0]) / 2, (a[1] + b[1]) / 2) for a, b in zip(points, points[1:])]
    mids[0], mids[-1] = points[0], points[-1]
    return [seg(mids[i], points[i + 1], mids[i + 1]) for i in range(len(mids) - 1)]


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

# ---- 11-21: new corners --------------------------------------------------------------------
# These use what the first ten leave alone: throws, time shifts, a ball's own gravity,
# off-centre lines, and three facts of geometry checked against the engine.

PHI = (1 + math.sqrt(5)) / 2
BEAT = 0.5  # one beat in physics seconds under the Tempo lock (120 BPM, tempo.hpp)


def thrown(i, x, y, vx=0.0, vy=0.0, **motion):
    """A single ball; motion: shift_beats (later: > 0) and gravity (its own)."""
    return dict(ball_id=i, x=x, y=y, vx=vx, vy=vy, restitution=1.0, single=True, **motion)


def locked_gravity(height, fall_beats):
    """tempo.hpp's lock_gravity: a fall of `height` lasts `fall_beats` beats."""
    return 2 * height / (fall_beats * BEAT) ** 2


# The right-angled V. Measure a ball by its distance u from the left wall and v from the right.
# With the walls at right angles each hit turns one of them round and leaves the other alone, so
# u and v bounce as two separate balls, each under g / sqrt 2. One ball plays two steady pulses,
# left and right, of periods 2 sqrt(2 u_max sqrt 2 / g) and the same for v. Dropped from rest at
# (x, y) over the corner the two are p : q when x : y = p^2 - q^2 : p^2 + q^2, the short leg and
# the hypotenuse of a Pythagorean triangle (3:2 at 5 : 13). Such a ball falls back onto its own
# spot (B1.6), so the closed figures here start part of the way round instead.
CORNER = -0.5


def two_pulses(i, left, right, at_left, at_right, g):
    """A ball in the V hitting the left wall every `left` beats and the right every `right`;
    at_left, at_right: how far into each it starts (0 … 1, 0 a hit)."""
    k = g / math.sqrt(2)
    tu, tv = left * BEAT, right * BEAT
    su, sv = at_left * tu, at_right * tv
    u, v = k / 2 * su * (tu - su), k / 2 * sv * (tv - sv)
    du, dv = k / 2 * (tu - 2 * su), k / 2 * (tv - 2 * sv)
    r = math.sqrt(0.5)
    return thrown(i, (u - v) * r, (u + v) * r + CORNER, (du - dv) * r, (du + dv) * r)


def v_height(reach, left, right, fall_beats):
    """The ball line's height over the corner that lets a ball with these pulses climb to
    `reach` over the corner."""
    g = reach * 16 / ((left * left + right * right) * BEAT ** 2)
    return g * (fall_beats * BEAT) ** 2 / 2


# 11. Golden thread: the pulses 2 and 2 phi beats. The order of left and right is the Fibonacci
#     word (sLsLssLs...), which never repeats, and the path fills its rectangle like cloth.
H = v_height(6.4, 2 * PHI, 2, 1)
PRESETS.append(preset(
    11, "Golden thread", "one ball weaving: left and right in the golden ratio",
    right_angle(), p0=(-0.6, CORNER + H), p1=(0.6, CORNER + H), count=0,
    balls=[two_pulses(0, 2 * PHI, 2, 0.5, 0.5, locked_gravity(H, 1))],
    pitch={"root": 50, "scale": "pentatonic", "range_octaves": 3},
    tempo={"lock": True, "fall_beats": 1, "bpm": 138},
    notes={"length": "next_hit", "velocity_min": 30, "velocity_max": 112}))

# 12. Intervals: one ball each for the octave (2 against 4 beats), the fifth (2 against 3) and the
#     fourth (4 against 3). Every hit is on a 1/16; the three figures close together in 12 beats.
H = v_height(6.5, 4, 3, 1)
G = locked_gravity(H, 1)
PRESETS.append(preset(
    12, "Intervals", "octave, fifth and fourth as rhythms, closed in 12 beats",
    right_angle(), p0=(-0.6, CORNER + H), p1=(0.6, CORNER + H), count=0,
    balls=[two_pulses(0, 2, 4, 7 / 8, 0, G), two_pulses(1, 2, 3, 5 / 8, 5 / 6, G),
           two_pulses(2, 4, 3, 3 / 4, 7 / 12, G)],
    pitch={"root": 45, "scale": "dorian", "range_octaves": 2},
    tempo={"lock": True, "fall_beats": 1, "bpm": 112},
    notes={"length": "fixed", "length_ms": 320, "velocity_min": 30, "velocity_max": 118}))

# 13. Sunflower: in a parabola of focal length f, a ball thrown level from the axis at a height
#     f above where it lands meets the line square on and flies the same arch back. Every such
#     arch, narrow or wide, takes sqrt(8 f / g): 2 F beats with the ball line f above the line at
#     the centre. The 13 arches start a golden angle apart: no two notes fall together, and the
#     gaps between them have only two sizes, 0.22 and 0.36 beat. The bowl stands one note zone
#     (0.45) off the centre, so an arch's two feet play notes two steps apart, each landing well
#     inside its zone.
F_, OFF, X = 2.5, 0.45, 7.2
ARCH = 2 * 2  # beats
seeds = []
for k in range(13):
    a = 1.05 + 5.55 * k / 12
    seeds.append(thrown(k, OFF, F_ + a * a / (4 * F_), (1 if k % 2 else -1) * 2 * a / (ARCH * BEAT),
                        shift_beats=-((k / PHI) % 1) * ARCH))
PRESETS.append(preset(
    13, "Sunflower", "13 arches, all the same length in time, a golden angle apart",
    walled(parabola(F_, OFF, -X, X)), p0=(OFF - 0.6, F_ + OFF ** 2 / (4 * F_)),
    p1=(OFF + 0.6, F_ + OFF ** 2 / (4 * F_)), count=0, balls=seeds,
    pitch={"root": 50, "scale": "pentatonic", "range_octaves": 3},
    tempo={"lock": True, "fall_beats": 2, "bpm": 88},
    notes={"length": "fixed", "length_ms": 420, "velocity_min": 20, "velocity_max": 120}))

# 14. Dandelion: 34 balls thrown every way from the parabola's focus. A flight through the focus
#     goes through it again after every bounce, and each bounce leaves it nearer the upright: the
#     34 gather into one line and strike as one. Started 0.0005 to the side they miss the focus by
#     a hair, so the line bursts open again, about every 12 s at first.
F_, G = 1.9, 9.0
SPEED = math.sqrt(2 * G * 4.6)  # up to 4.6 above the focus
PRESETS.append(preset(
    14, "Dandelion", "34 seeds from one point gather into a line, then bloom again",
    walled(parabola(F_, 0.0, -X, X)), gravity=G, p0=(-0.6, F_), p1=(0.6, F_), count=0,
    balls=[thrown(i, 0.0005, F_, SPEED * math.cos(2 * math.pi * (i + 0.5) / 34 + 0.013),
                  SPEED * math.sin(2 * math.pi * (i + 0.5) / 34 + 0.013)) for i in range(34)],
    pitch={"root": 57, "scale": "pentatonic", "range_octaves": 3},
    notes={"length": "fixed", "length_ms": 220, "velocity_min": 10, "velocity_max": 100,
           "velocity_curve": -0.2}))

# 15. Nautilus: squares of side 13, 8, 5, 3, 2, 1, 1 (in world units) from left to right under one
#     level. The ball in the square of side n strikes every n beats (its own gravity: a fall of n in
#     n / 2 beats), hanging at the golden section of its square. All strike together at the
#     start; the last 1 half a beat later, so the two make 1/8 notes.
UNIT, TOP = 14.0 / 33, 7.0
x, line, shells = -7.0, [(-7.0, 9.5)], []
for i, n in enumerate([13, 8, 5, 3, 2, 1, 1]):
    side = n * UNIT
    line += [q for q in ((x, TOP - side), (x + side, TOP - side)) if q != line[-1]]
    shells.append(thrown(i, x + side * (1 / PHI if i == 0 else 1 - 1 / PHI), TOP,
                         gravity=locked_gravity(side, n / 2), shift_beats=-n / 2 + (0.5 if i == 6 else 0.0)))
    x += side
PRESETS.append(preset(
    15, "Nautilus", "Fibonacci squares, 13 8 5 3 2 1 1: each strikes as often as it is wide",
    polyline(line + [(7.0, 9.5)]), p0=(-0.6, TOP), p1=(0.6, TOP), count=0, balls=shells,
    pitch={"root": 50, "scale": "pentatonic", "range_octaves": 3},
    tempo={"lock": True, "fall_beats": 2, "bpm": 132},
    notes={"length": "fixed", "length_ms": 300, "velocity_min": 70, "velocity_max": 110}))

# 16. Cicadas: five burrows dug to depths in the ratio of the squares of 5, 7, 11, 13 and 17, so one
#     ball line and one gravity give periods of so many beats. The balls come up over the
#     ground (0.44 of it, 4 beats' worth: the Tempo lock's reference, at the centre) together once
#     in 5 × 7 × 11 × 13 × 17 = 85 085 beats, 11 h 49 min at 120 BPM.
TOP, HALF = 7.5, 0.42
DEPTH = 7.9 / 17 ** 2
GROUND = TOP - DEPTH * 4 ** 2
line = [(-6.6, 9.5), (-6.6, GROUND)]
for i, n in enumerate([5, 11, 17, 13, 7]):
    x, y = -5.8 + 2.6 * i, TOP - DEPTH * n * n
    line += [(x - HALF, GROUND), (x - HALF, y), (x + HALF, y), (x + HALF, GROUND)]
PRESETS.append(preset(
    16, "Cicadas", "5, 7, 11, 13, 17 beats: together again after 85,085",
    polyline(line + [(6.6, GROUND), (6.6, 9.5)]), p0=(-5.8, TOP), p1=(-5.8 + 2.6 * 4, TOP), count=5,
    pitch={"root": 38, "scale": "minor", "range_octaves": 2},
    tempo={"lock": True, "fall_beats": 2, "bpm": 96},
    notes={"length": "next_hit", "velocity_min": 60, "velocity_max": 115}))

# 17. Nine worlds: one jump (4.8 m/s up, a world unit a metre, real seconds) under the surface
#     gravity of the eight planets and the Moon, in m/s². Outward from the centre in the Sun's
#     order, left and right in turn; the Moon stands across from the Earth, on the same note.
#     Mercury and Mars (3.70 and 3.71) start as one and part by a sixth of a second a minute.
JUMP, X = 4.8, 6.5
worlds = [(3.70, 1), (8.87, -2), (9.81, 3), (1.62, -3), (3.71, 4), (24.79, -5), (10.44, 6),
          (8.69, -7), (11.15, 8)]
PRESETS.append(preset(
    17, "Nine worlds", "the same jump on eight planets and the Moon",
    box(X, floor=0.0), gravity=9.81, p0=(-0.6, 7.0), p1=(0.6, 7.0), count=0,
    balls=[thrown(i, math.copysign(abs(z) + 0.5, z) * X / 11, 0.004, 0.0,
                  math.sqrt(JUMP ** 2 - 2 * g * 0.004), gravity=g) for i, (g, z) in enumerate(worlds)],
    pitch={"root": 45, "scale": "pentatonic", "range_octaves": 2},
    notes={"length": "air_time", "air_percent": 60, "velocity_min": 70, "velocity_max": 110}))

# 18. Phase: the major scale's steps (0 2 4 5 7 9 11 of 12) three times over: in pitch, in the
#     height of the stairs, and in time, each note struck that many twelfths into the bar. In
#     time the scale is the bell pattern of Ewe drumming. The right hand is 49/48 as fast:
#     it slips a twelfth every 4 bars and is home after 48.
w, H, FASTER = 0.8, 4.9, 49 / 48
scale = [0, 2, 4, 5, 7, 9, 11]
stairs = [0.2 * s for s in scale + [12]]
PRESETS.append(preset(
    18, "Phase", "a scale in its own rhythm; the right hand slips ahead, home in 48 bars",
    terraces(stairs, w, riser=0.05, wall=(6.9, 9.5)), p0=(-0.5 * w, H), p1=(0.5 * w, H), count=0,
    balls=[thrown(i, -(i + 0.5) * w, stairs[i] + H, shift_beats=s / 3 - 2)
           for i, s in enumerate(scale)] +
          [thrown(7 + i, (i + 0.5) * w, stairs[i] + H, shift_beats=(s / 3 - 2) / FASTER,
                  gravity=locked_gravity(H, 2) * FASTER ** 2) for i, s in enumerate(scale)],
    pitch={"root": 48, "scale": "major", "range_octaves": 1},
    tempo={"lock": True, "fall_beats": 2, "bpm": 126},
    notes={"length": "fixed", "length_ms": 170, "velocity_min": 20, "velocity_max": 110}))

# 19. Ducklings: five balls dropped from one spot over uneven hills, 3/16 apart. The path is chaotic,
#     yet each ball takes it bit for bit as the first did: a canon by exactness alone.
PRESETS.append(preset(
    19, "Ducklings", "five in a file: each repeats the first, three 1/16 later",
    landscape([(-6.8, 9.5), (-5.6, -0.6), (-3.0, 1.2), (-1.3, 3.6), (0.6, 0.0), (2.4, -0.4),
               (3.6, 2.2), (5.0, 0.6), (6.8, 9.5)]),
    p0=(-0.6, 7.0), p1=(0.6, 7.0), count=0,
    balls=[thrown(i, -4.2, 7.2, shift_beats=0.75 * i) for i in range(5)],
    pitch={"root": 48, "scale": "pentatonic", "range_octaves": 2},
    tempo={"lock": True, "fall_beats": 2, "bpm": 112, "quantize": "1/16"},
    notes={"length": "fixed", "length_ms": 130, "velocity_min": 20, "velocity_max": 115}))

# 20. Three ages: a drop's path does not depend on gravity, only its speed does (as sqrt g). Three
#     balls from one spot under g = 1.5, 6 and 24 sing one melody at speeds 1 : 2 : 4. A lone
#     parabola keeps them together (they part by 3e-11 in 10 minutes; over hills, after 40 notes).
#     It stands off the centre, so the tune folds where it crosses x = 0.
PRESETS.append(preset(
    20, "Three ages", "one song at three speeds, 1 : 2 : 4",
    parabola(1.25, -0.9, -7.2, 6.0, bottom=0.1), gravity=6.0, p0=(-0.6, 7.0), p1=(0.6, 7.0), count=0,
    balls=[thrown(0, 1.9, 7.2, gravity=1.5), thrown(1, 1.9, 7.2), thrown(2, 1.9, 7.2, gravity=24.0)],
    pitch={"root": 45, "scale": "dorian", "range_octaves": 2},
    notes={"length": "next_hit", "velocity_min": 40, "velocity_max": 110, "velocity_curve": 0.3}))

# 21. Murmuration: 24 balls placed a billionth of a unit apart. They fall as one for about 16 s
#     while the hill multiplies the difference, then scatter. (Single balls: a ball line that
#     short has its two handles on one spot, and only one can be grabbed.)
PRESETS.append(preset(
    21, "Murmuration", "24 balls fall as one, until a billionth of a difference tells",
    landscape([(-6.6, 9.5), (-5.9, -0.8), (-3.2, -0.3), (-1.0, 2.9), (0.7, 3.4), (2.0, 0.2),
               (4.4, -0.9), (6.6, 9.5)]),
    gravity=8.0, p0=(-0.6, 7.0), p1=(0.6, 7.0), count=0,
    balls=[thrown(i, 1.5 + i * 1e-9, 7.3) for i in range(24)],
    pitch={"root": 50, "scale": "pentatonic", "range_octaves": 3},
    notes={"length": "fixed", "length_ms": 120, "velocity_min": 10, "velocity_max": 100,
           "velocity_curve": -0.2}))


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
