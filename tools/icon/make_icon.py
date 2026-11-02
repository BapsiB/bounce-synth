#!/usr/bin/env python3
"""Draws Bounce's app icon in grains of ink, after the drawing of a pebble over a grassy sand bank.

The grains are the style studies' (tools/style-studies/study.js): the same rng, value noise and
patchy holes; a stippled pebble; a sand bank of grains falling off below the line; tufts of grass
whose blades taper from root to tip. Each grain is a small square split over the pixels it covers,
and ink that piles up past ~2 coats darkens, as in ink.js.

    python3 tools/icon/make_icon.py        (needs numpy and Pillow)

writes, in assets/icon/:
    bounce_icon_1024.png   ICON_BIG for the plug-in and the Standalone (JUCE makes the .icns)
    bounce_icon_small.png  ICON_SMALL, the plainer drawing JUCE uses at 16 and 32 px
    Bounce.icns            the full set, for a disk image or anything outside JUCE (macOS iconutil)

Deterministic: the same script gives the same pixels.
"""
import math
import os
import shutil
import subprocess
import sys
import tempfile

import numpy as np
from PIL import Image, ImageDraw, ImageFilter

HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(HERE, "..", "..", "assets", "icon")

INK = np.array([0x18, 0x21, 0x1B], float)   # the house ink (ink.js, white paper)
PILE = np.array([0x02, 0x05, 0x03], float)  # where grains pile up
PILE_FROM, PILE_SPAN = 2.2, 6.0


# ---- random and noise, as in study.js / Cuicui's drawings.js -----------------------------------
def rng(seed):
    s = [seed & 0xFFFFFFFF]

    def imul(a, b):
        return (a * b) & 0xFFFFFFFF

    def r():
        s[0] = (s[0] + 0x6D2B79F5) & 0xFFFFFFFF
        v = s[0]
        t = imul(v ^ (v >> 15), 1 | v)
        t = ((t + imul(t ^ (t >> 7), 61 | t)) & 0xFFFFFFFF) ^ t
        return ((t ^ (t >> 14)) & 0xFFFFFFFF) / 4294967296.0

    return r


def _hash(x, y):
    n = math.sin(x * 127.1 + y * 311.7) * 43758.5453
    return n - math.floor(n)


def noise(x, y):
    i, j = math.floor(x), math.floor(y)
    f, g = x - i, y - j
    u, v = f * f * (3 - 2 * f), g * g * (3 - 2 * g)
    return ((_hash(i, j) * (1 - u) + _hash(i + 1, j) * u) * (1 - v)
            + (_hash(i, j + 1) * (1 - u) + _hash(i + 1, j + 1) * u) * v)


def patchy(x, y):
    return 0.6 * noise(x / 26, y / 26) + 0.4 * noise(x / 7, y / 7)


# ---- the ink buffer ----------------------------------------------------------------------------
class Ink:
    """Coats of ink per pixel (1.0 = full). Grains are collected, then stamped all at once."""

    def __init__(self, size):
        self.n = size
        self.xs, self.ys, self.ss, self.ws = [], [], [], []

    def grain(self, x, y, s, w=1.0):
        self.xs.append(x); self.ys.append(y); self.ss.append(s); self.ws.append(w)

    def render(self):
        n = self.n
        x = np.array(self.xs); y = np.array(self.ys); s = np.array(self.ss); w = np.array(self.ws)
        x0, x1, y0, y1 = x - s / 2, x + s / 2, y - s / 2, y + s / 2
        span = int(math.ceil(s.max())) + 2
        ax = np.floor(x0).astype(int)[:, None] + np.arange(span)[None, :]
        ay = np.floor(y0).astype(int)[:, None] + np.arange(span)[None, :]
        # how much of each pixel column / row the square covers
        wx = np.clip(np.minimum(ax + 1, x1[:, None]) - np.maximum(ax, x0[:, None]), 0, 1)
        wy = np.clip(np.minimum(ay + 1, y1[:, None]) - np.maximum(ay, y0[:, None]), 0, 1)
        cov = wy[:, :, None] * wx[:, None, :] * w[:, None, None]
        X = np.broadcast_to(ax[:, None, :], cov.shape)
        Y = np.broadcast_to(ay[:, :, None], cov.shape)
        ok = (cov > 0) & (X >= 0) & (X < n) & (Y >= 0) & (Y < n)
        buf = np.zeros(n * n)
        np.add.at(buf, Y[ok] * n + X[ok], cov[ok])
        return buf.reshape(n, n)


def inked(paper_rgb, coats):
    """ink.js's lookup: alpha grows to full at one coat, the colour darkens past PILE_FROM coats."""
    a = np.clip(coats, 0, 1)[..., None]
    m = np.clip((coats - PILE_FROM) / PILE_SPAN, 0, 1)[..., None]
    ink = INK + (PILE - INK) * m
    return paper_rgb * (1 - a) + ink * a


# ---- the drawing -------------------------------------------------------------------------------
def catmull_rom(pts, per=80):
    """A smooth curve through pts, as a dense polyline."""
    P = [pts[0]] + list(pts) + [pts[-1]]
    out = []
    for i in range(1, len(P) - 2):
        p0, p1, p2, p3 = (np.array(P[k], float) for k in (i - 1, i, i + 1, i + 2))
        for t in np.linspace(0, 1, per, endpoint=False):
            t2, t3 = t * t, t * t * t
            out.append(0.5 * (2 * p1 + (-p0 + p2) * t + (2 * p0 - 5 * p1 + 4 * p2 - p3) * t2
                              + (-p0 + 3 * p1 - 3 * p2 + p3) * t3))
    out.append(np.array(pts[-1], float))
    return np.array(out)


class Line:
    """The bank's top edge: points and downward normals by arc length."""

    def __init__(self, pts):
        self.p = catmull_rom(pts)
        seg = np.linalg.norm(np.diff(self.p, axis=0), axis=1)
        self.s = np.concatenate([[0], np.cumsum(seg)])
        self.length = self.s[-1]

    def at(self, u):
        d = u * self.length
        i = min(max(int(np.searchsorted(self.s, d)) - 1, 0), len(self.p) - 2)
        f = (d - self.s[i]) / max(self.s[i + 1] - self.s[i], 1e-9)
        a, b = self.p[i], self.p[i + 1]
        t = (b - a) / max(np.linalg.norm(b - a), 1e-9)
        n = np.array([-t[1], t[0]])        # screen y points down: this normal points into the bank
        if n[1] < 0:
            n = -n
        return a + (b - a) * f, n


def bank(ink, line, U, seed, count, fall, end_fade=0.05, patch=1.6, holes=True):
    """study.js's sand bank: grains fall off below the line, thinning at the ends, patchy deep down."""
    r = rng(seed)
    for _ in range(count):
        u = r()
        d = -math.log(1 - r()) * fall
        s = 0.55 + r() * 0.85
        end = min(u, 1 - u)
        if r() > min(1.0, end / end_fade + 0.04):
            continue
        dn = d / fall * 20                  # the study's depth scale, whatever the fall-off
        p, n = line.at(u)
        x, y = p[0] + n[0] * d * U, p[1] + n[1] * d * U
        # patchy holes deep down, round blotches in the plane (the study's run along the line)
        if holes and dn > 4 and patchy(x / U * patch, y / U * patch + 300) < 0.42:
            continue
        if dn > 3 and r() > 0.55:
            continue
        ink.grain(x, y, s * U)


def crest(ink, line, U, seed, count):
    """The pen's stroke along the top edge, so the line reads as a line at icon sizes."""
    r = rng(seed)
    for _ in range(count):
        u = r()
        d = (r() + r() + r() - 1.5) * 2 * 0.75
        if patchy(u * 3000, 7) < 0.3 and r() > 0.35:
            continue
        p, n = line.at(u)
        ink.grain(p[0] + n[0] * d * U, p[1] + n[1] * d * U, (0.6 + r() * 0.5) * U)


def pebble(ink, cx, cy, rad, U, seed, density=4.2, holes=True):
    """study.js's pebble: a patchy stippled disc. rad in pixels, grains in units U."""
    r = rng(1000 + seed)
    R = rad / U                             # in grain units, so the holes keep their scale
    k = 47 / R
    n = round(R * R * density)
    for _ in range(n):
        a = r() * 6.2832
        q = math.sqrt(r())
        Rr = R * (0.94 + 0.12 * noise(math.cos(a) * 3 + 5 + seed, math.sin(a) * 3 + 5))
        x, y = math.cos(a) * q * Rr * 1.06, math.sin(a) * q * Rr * 0.94
        if holes and patchy(x * k * 1.4 + 90 + seed * 37, y * k * 1.4 + 90) < 0.27:
            continue
        ink.grain(cx + x * U, cy + y * U, (0.65 + r() * 0.6) * U)


def grass(ink, line, U, seed, spots, blades_per=(3, 6), height=(12, 24), lean=6.0, width=1.0):
    """Tufts along the top edge: each blade a row of grains, thick at the root, thin at the tip,
    bending more towards the tip."""
    r = rng(seed)
    for u0 in spots:
        nb = blades_per[0] + int(r() * (blades_per[1] - blades_per[0] + 1))
        side = 1 if r() < 0.5 else -1
        for b in range(nb):
            u = min(max(u0 + (r() - 0.5) * 0.03, 0.0), 1.0)
            p, n = line.at(u)
            h = height[0] + r() * (height[1] - height[0])
            le = ((r() - 0.5) * 2 * lean + side * lean * 0.4)
            bx, by = p[0] + n[0] * 1.0 * U, p[1] + n[1] * 1.0 * U
            m = round(h * 3.2)
            for _ in range(m):
                t = r()
                ink.grain(bx + le * t * t * U, by - h * t * U, ((1 - t) * 0.75 + 0.3) * width * U)


# ---- the tile ----------------------------------------------------------------------------------
def tile_mask(size, box, radius, ss=4):
    big = Image.new("L", (size * ss, size * ss), 0)
    ImageDraw.Draw(big).rounded_rectangle([c * ss for c in box], radius * ss, fill=255)
    return big.resize((size, size), Image.LANCZOS)


def paper(size, box):
    """White paper with the faintest warm fall-off to the corners, so the tile is not flat."""
    yy, xx = np.mgrid[0:size, 0:size].astype(float)
    cx, cy = (box[0] + box[2]) / 2, (box[1] + box[3]) * 0.45
    d = np.hypot(xx - cx, yy - cy) / ((box[2] - box[0]) * 0.75)
    t = np.clip(d, 0, 1)[..., None] ** 2
    return np.array([255, 255, 253], float) * (1 - t) + np.array([236, 235, 228], float) * t


def compose(size, box, radius, coats, shadow=True):
    rgb = inked(paper(size, box), coats)
    mask = tile_mask(size, box, radius)
    art = Image.fromarray(np.clip(rgb + 0.5, 0, 255).astype(np.uint8), "RGB").convert("RGBA")
    art.putalpha(mask)
    out = Image.new("RGBA", (size, size), (0, 0, 0, 0))
    if shadow:
        sh = Image.new("L", (size, size), 0)
        sh.paste(mask, (0, round(size * 0.012)))
        sh = sh.filter(ImageFilter.GaussianBlur(size * 0.014))
        sh = sh.point(lambda v: int(v * 0.30))
        black = Image.new("RGBA", (size, size), (0, 0, 0, 255))
        out = Image.composite(black, out, sh)
        # a hairline, so the white tile holds its edge on a white desktop
        rim = Image.new("L", (size, size), 0)
        rim.paste(mask)
        rim = Image.fromarray(np.clip(np.asarray(rim, float) - np.asarray(
            tile_mask(size, [box[0] + 2, box[1] + 2, box[2] - 2, box[3] - 2], radius - 2), float), 0, 255).astype(np.uint8))
        rim = rim.point(lambda v: int(v * 0.18))
        out = Image.composite(black, out, rim)
    return Image.alpha_composite(out, art)


def big_icon():
    N = 1024
    box = [100, 100, 924, 924]               # Apple's grid: an 824 px tile in a 1024 canvas
    U = 3.3                                  # one grain unit in pixels: grains of 1.8–4.6 px
    ink = Ink(N)
    line = Line([(150, 598), (235, 588), (320, 628), (440, 680), (545, 722),
                 (640, 782), (700, 790), (760, 752), (830, 690), (885, 668)])
    bank(ink, line, U, seed=7, count=30000, fall=15, end_fade=0.09)
    crest(ink, line, U, seed=19, count=2600)
    spots = [0.06, 0.10, 0.15, 0.20, 0.25, 0.30, 0.355, 0.41, 0.46, 0.51, 0.56,
             0.62, 0.70, 0.76, 0.80, 0.85, 0.90, 0.94]
    grass(ink, line, U, seed=77, spots=spots)
    pebble(ink, 392, 322, 100, U, seed=5, density=5.6)
    coats = ink.render()
    return compose(N, box, 185, coats)


def small_icon():
    """For 16 and 32 px: the same picture, plainer: a solid pebble, a dark wedge of sand under a
    thick edge, no grass."""
    N = 256
    box = [25, 25, 231, 231]
    U = 2.0
    ink = Ink(N)
    line = Line([(36, 150), (59, 147), (80, 157), (110, 170), (136, 181),
                 (160, 196), (175, 198), (190, 188), (208, 172), (222, 167)])
    bank(ink, line, U, seed=7, count=16000, fall=9, end_fade=0.06, holes=False)
    crest(ink, line, U, seed=19, count=5000)
    pebble(ink, 98, 82, 28, U, seed=5, density=9, holes=False)
    coats = ink.render() * 1.6
    return compose(N, box, 46, coats, shadow=True)


def main():
    os.makedirs(OUT, exist_ok=True)
    big = big_icon()
    small = small_icon()
    big.save(os.path.join(OUT, "bounce_icon_1024.png"))
    small.save(os.path.join(OUT, "bounce_icon_small.png"))

    if shutil.which("iconutil"):
        tmp = tempfile.mkdtemp()
        iset = os.path.join(tmp, "Bounce.iconset")
        os.makedirs(iset)
        for s in (16, 32, 128, 256, 512):
            for scale in (1, 2):
                px = s * scale
                src = small if px <= 32 else big
                name = f"icon_{s}x{s}{'@2x' if scale == 2 else ''}.png"
                src.resize((px, px), Image.LANCZOS).save(os.path.join(iset, name))
        subprocess.run(["iconutil", "-c", "icns", iset, "-o", os.path.join(OUT, "Bounce.icns")], check=True)
        shutil.rmtree(tmp)
    print("icon:", os.path.normpath(OUT))


if __name__ == "__main__":
    sys.exit(main())
