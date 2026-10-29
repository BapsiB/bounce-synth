// Bounce style studies (B5.1, decision D33): the line, the balls, the hits and the orbits drawn as
// loose grains of ink, on white or dark paper. Web only, nothing here goes into the plugin.
//
// The physics is the plugin's default setup (gravity 11, ball line at y = 7 from -5 to 5, the
// symmetric line through (-6, 6), (-3, 0.5), (0, 0.5)), but simulated simply: the line is a fine
// polyline, the flights are exact parabolas. The default line is the parabola y = 0.5 + 5.5 x² / 36,
// and while it is untouched the contacts are solved on it exactly. The periodic orbit of the orbit
// study is replayed from its closed form, as the engine would keep it (zero drift).
'use strict';
const STUDY = (() => {
const { Ink } = INK;

// ---- random and noise, as in Cuicui's drawings.js ---------------------------
const rng = (s) => () => { s |= 0; s = s + 0x6D2B79F5 | 0; let t = Math.imul(s ^ s >>> 15, 1 | s); t = t + Math.imul(t ^ t >>> 7, 61 | t) ^ t; return ((t ^ t >>> 14) >>> 0) / 4294967296; };
const hash = (x, y) => { const n = Math.sin(x * 127.1 + y * 311.7) * 43758.5453; return n - Math.floor(n); };
const noise = (x, y) => { const i = Math.floor(x), j = Math.floor(y), f = x - i, g = y - j, u = f * f * (3 - 2 * f), v = g * g * (3 - 2 * g); return (hash(i, j) * (1 - u) + hash(i + 1, j) * u) * (1 - v) + (hash(i, j + 1) * (1 - u) + hash(i + 1, j + 1) * u) * v; };
const patchy = (x, y) => 0.6 * noise(x / 26, y / 26) + 0.4 * noise(x / 7, y / 7);
const R = Math.random;
const gauss = () => (R() + R() + R() - 1.5) * 2; // about unit spread

// ---- the default setup --------------------------------------------------------
const G = 11, BALL_Y = 7, HALF = 6;                    // world units, seconds
const K = 5.5 / 36, C0 = 0.5;                          // the default line: y = C0 + K x²
const ZONES = 14, ZW = HALF / ZONES;                   // C major over 2 octaves, root at the centre (D32, D38)
const MAJOR = [0, 2, 4, 5, 7, 9, 11], NAMES = ['C', 'C#', 'D', 'D#', 'E', 'F', 'F#', 'G', 'G#', 'A', 'A#', 'B'];
const zoneOf = (x) => Math.min(ZONES - 1, Math.floor(Math.abs(x) / ZW));
const noteName = (z) => { const n = 48 + 12 * Math.floor(z / 7) + MAJOR[z % 7]; return NAMES[n % 12] + (Math.floor(n / 12) - 1); };
const SHAPES = {
  bowl: { E: { x: -6, y: 6 }, B: { x: -3, y: 0.5 }, C: { x: 0, y: 0.5 } },   // the plugin's default
  hump: { E: { x: -6, y: 6 }, B: { x: -3.4, y: -0.6 }, C: { x: 0, y: 2.4 } }, // two valleys and a hump
};

class View {
  constructor(w, h, x0, x1, y0) { this.w = w; this.h = h; this.S = w / (x1 - x0); this.x0 = x0; this.y0 = y0; }
  X(x) { return (x - this.x0) * this.S; }
  Y(y) { return this.h - (y - this.y0) * this.S; }
  wx(X) { return X / this.S + this.x0; }
  wy(Y) { return (this.h - Y) / this.S + this.y0; }
}

// ---- the line: two mirrored quadratic Béziers, sampled finely -----------------
class Line {
  constructor(shape) { this.N = 400; this.shape = shape; this.reset(); }
  reset() { const s = SHAPES[this.shape]; this.E = { ...s.E }; this.B = { ...s.B }; this.C = { ...s.C }; this.build(); }
  // the exact parabola is used while the line is the default one
  get exact() { return this.shape === 'bowl' && this.E.y === 6 && this.B.x === -3 && this.B.y === 0.5 && this.C.y === 0.5; }
  set(E, B, C) {
    // keep x monotone (the control between the end and the centre) and everything under the ball line
    this.E.y = Math.max(-0.5, Math.min(6.6, E.y));
    this.B.x = Math.max(-5.85, Math.min(-0.15, B.x)); this.B.y = Math.max(-0.5, Math.min(6.6, B.y));
    this.C.y = Math.max(-0.5, Math.min(6.2, C.y));
    this.build();
  }
  build() {
    const N = this.N, n = 2 * N + 1, { E, B, C } = this;
    const X = this.X = new Float64Array(n), Y = this.Y = new Float64Array(n), TX = this.TX = new Float64Array(n), TY = this.TY = new Float64Array(n), A = this.A = new Float64Array(n);
    for (let i = 0; i <= N; i++) {
      const t = i / N, q = 1 - t;
      X[i] = q * q * E.x + 2 * q * t * B.x + t * t * C.x; Y[i] = q * q * E.y + 2 * q * t * B.y + t * t * C.y;
      TX[i] = 2 * q * (B.x - E.x) + 2 * t * (C.x - B.x); TY[i] = 2 * q * (B.y - E.y) + 2 * t * (C.y - B.y);
      const j = 2 * N - i; X[j] = -X[i]; Y[j] = Y[i]; TX[j] = TX[i]; TY[j] = -TY[i];
    }
    X[N] = 0;
    for (let i = 1; i < n; i++) A[i] = A[i - 1] + Math.hypot(X[i] - X[i - 1], Y[i] - Y[i - 1]);
  }
  seg(x) { // segment index holding x
    const X = this.X; let lo = 0, hi = X.length - 1;
    while (hi - lo > 1) { const m = (lo + hi) >> 1; if (X[m] <= x) lo = m; else hi = m; }
    return lo;
  }
  f(x) {
    const X = this.X; if (!(x >= X[0] && x <= X[X.length - 1])) return NaN;
    if (this.exact) return C0 + K * x * x;
    const i = this.seg(x), u = (x - X[i]) / (X[i + 1] - X[i]);
    return this.Y[i] + (this.Y[i + 1] - this.Y[i]) * u;
  }
  normal(x) { // unit normal pointing up
    if (this.exact) { const l = Math.hypot(2 * K * x, 1); return [-2 * K * x / l, 1 / l]; }
    const i = this.seg(x), X = this.X, u = Math.max(0, Math.min(1, (x - X[i]) / (X[i + 1] - X[i])));
    const tx = this.TX[i] + (this.TX[i + 1] - this.TX[i]) * u, ty = this.TY[i] + (this.TY[i + 1] - this.TY[i]) * u, l = Math.hypot(tx, ty);
    return [-ty / l, tx / l];
  }
  at(u) { // point and normal at a share u of the arc length, left to right
    const A = this.A, L = A[A.length - 1], a = Math.max(0, Math.min(1, u)) * L;
    let lo = 0, hi = A.length - 1;
    while (hi - lo > 1) { const m = (lo + hi) >> 1; if (A[m] <= a) lo = m; else hi = m; }
    const v = (a - A[lo]) / ((A[hi] - A[lo]) || 1), x = this.X[lo] + (this.X[hi] - this.X[lo]) * v, y = this.Y[lo] + (this.Y[hi] - this.Y[lo]) * v;
    const tx = this.TX[lo] + (this.TX[hi] - this.TX[lo]) * v, ty = this.TY[lo] + (this.TY[hi] - this.TY[lo]) * v, l = Math.hypot(tx, ty) || 1;
    return { x, y, nx: -ty / l, ny: tx / l };
  }
  // the first time > 0 a flight from (px, py) at (vx, vy) comes down through the line, or null
  nextHit(px, py, vx, vy) {
    let best = Infinity, bx = 0, by = 0;
    const ok = (t) => {
      if (!(t > 1e-6 && t < best)) return false;
      const x = px + vx * t; if (Math.abs(x) > HALF) return false;
      const n = this.normal(x); return vx * n[0] + (vy - G * t) * n[1] < 0; // still coming down onto it
    };
    if (this.exact) {
      const a = -0.5 * G - K * vx * vx, b = vy - 2 * K * px * vx, c = py - C0 - K * px * px, d = b * b - 4 * a * c;
      if (d >= 0) { const t = (-b - Math.sqrt(d)) / (2 * a); if (ok(t)) best = t; }
    } else {
      const { X, Y } = this;
      for (let i = 0; i < X.length - 1; i++) {
        const dx = X[i + 1] - X[i], dy = Y[i + 1] - Y[i], l = Math.hypot(dx, dy), nx = -dy / l, ny = dx / l;
        const a = -0.5 * G * ny, b = nx * vx + ny * vy, c = nx * (px - X[i]) + ny * (py - Y[i]), d = b * b - 4 * a * c;
        if (d < 0) continue;
        const t = (-b - Math.sqrt(d)) / (2 * a); if (!(t > 1e-6 && t < best)) continue;
        const qx = px + vx * t - X[i], qy = py + vy * t - 0.5 * G * t * t - Y[i], u = (qx * dx + qy * dy) / (l * l);
        if (u < -1e-9 || u > 1 + 1e-9) continue;
        if (ok(t)) best = t;
      }
    }
    if (best === Infinity) return null;
    bx = px + vx * best; by = py + vy * best - 0.5 * G * best * best;
    const n = this.normal(bx);
    return { t: best, x: bx, y: by, nx: n[0], ny: n[1] };
  }
}

// The periodic orbit on the default line: dropped at x = -d it bounces across to +d, straight up
// and down there, back across, up and down at -d, and so on. It needs sin 4θ = d / (7 - f(d)),
// θ the slope's angle at d (tan θ = 2 K d).
function periodicOrbit() {
  const F = (d) => Math.sin(4 * Math.atan(2 * K * d)) - d / (BALL_Y - C0 - K * d * d);
  let lo = 2, hi = 3; for (let i = 0; i < 80; i++) { const m = (lo + hi) / 2; if (F(m) > 0) lo = m; else hi = m; }
  const d = (lo + hi) / 2, y = C0 + K * d * d, u = Math.sqrt(2 * G * (BALL_Y - y)), th = Math.atan(2 * K * d);
  const vx = u * Math.sin(2 * th), vy = u * Math.cos(2 * th), across = 2 * vy / G, up = 2 * u / G;
  // each flight: start, velocity, duration; the next one starts where it ends
  const fl = [
    { x: -d, y, vx, vy, T: across, ex: d },
    { x: d, y, vx: 0, vy: u, T: up, ex: d },
    { x: d, y, vx: -vx, vy, T: across, ex: -d },
    { x: -d, y, vx: 0, vy: u, T: up, ex: -d },
  ];
  return { d, flights: fl };
}

// ---- a ball ---------------------------------------------------------------------
class Ball {
  constructor(id, x, y, orbit) { this.id = id; this.sx = x; this.sy = y; this.orbit = orbit || null; this.angle = id * 1.7; this.reset(0); }
  reset(T) { this.px = this.sx; this.py = this.sy; this.vx = 0; this.vy = 0; this.t0 = T; this.next = null; this.step = -1; }
  pos(T) { const t = T - this.t0; return [this.px + this.vx * t, this.py + this.vy * t - 0.5 * G * t * t]; }
  plan(line) {
    if (this.step >= 0) { // on the closed-form orbit
      const f = this.orbit.flights[this.step], n = line.normal(f.ex), g = this.orbit.flights[(this.step + 1) % 4];
      this.next = { T: this.t0 + f.T, x: f.ex, y: f.y, nx: n[0], ny: n[1], out: g, step: (this.step + 1) % 4 };
      return;
    }
    const h = line.nextHit(this.px, this.py, this.vx, this.vy);
    this.next = h ? { T: this.t0 + h.t, x: h.x, y: h.y, nx: h.nx, ny: h.ny } : null;
    if (h && this.orbit && Math.abs(h.x + this.orbit.d) < 1e-9 && this.vx === 0) { this.next.out = this.orbit.flights[0]; this.next.step = 0; }
  }
  // after the line changed under it: carry on from where it is
  replan(line, T) {
    const [x, y] = this.pos(T), t = T - this.t0, vy = this.vy - G * t, f = line.f(x);
    this.px = x; this.py = y; this.vy = vy; this.t0 = T; this.step = -1;
    if (f === f && y < f + 0.02) { // the sand rose under it: lift it out, moving away from the line
      this.py = f + 0.02; const n = line.normal(x), vn = this.vx * n[0] + this.vy * n[1];
      if (vn < 0) { this.vx -= 2 * vn * n[0]; this.vy -= 2 * vn * n[1]; }
    }
    this.plan(line);
  }
}

// ---- grains along the line: a sand bank or a pen stroke -------------------------
class Sand {
  constructor(sc, look) {
    this.sc = sc; this.look = look;
    const r = rng(look === 'bank' ? 7 : 19), P = [];
    if (look === 'bank') {
      for (let i = 0; i < 52000; i++) {
        const u = r(), d = -Math.log(1 - r()) * 20, s = 0.55 + r() * 0.85, end = Math.min(u, 1 - u);
        if (r() > Math.min(1, end / 0.05 + 0.04)) continue;            // thins out at the line's ends
        if (d > 4 && patchy(u * 1400, d * 1.7) < 0.42) continue;          // patchy holes, as in the drawing
        if (d > 3 && r() > 0.55) continue;
        P.push([u, d, s]);
      }
    } else {
      for (let i = 0; i < 9000; i++) {
        const u = r(), d = gaussR(r) * 0.75, s = 0.6 + r() * 0.5;
        if (patchy(u * 3000, 7) < 0.3 && r() > 0.35) continue;           // the pen skips a little
        P.push([u, d, s]);
      }
    }
    const n = this.n = P.length;
    this.u = new Float32Array(n); this.d = new Float32Array(n); this.s = new Float32Array(n); this.rate = new Float32Array(n);
    this.x = new Float32Array(n); this.y = new Float32Array(n); this.tx = new Float32Array(n); this.ty = new Float32Array(n);
    this.moving = new Int32Array(n); this.isMoving = new Uint8Array(n); this.nMoving = 0;
    for (let i = 0; i < n; i++) { this.u[i] = P[i][0]; this.d[i] = P[i][1]; this.s[i] = P[i][2]; this.rate[i] = 0.5 + r() * 1.6; }
    this.target();
    for (let i = 0; i < n; i++) { this.x[i] = this.tx[i]; this.y[i] = this.ty[i]; sc.ink.stamp(this.x[i], this.y[i], this.s[i], 1); }
  }
  target() {
    const { sc } = this, v = sc.view;
    for (let i = 0; i < this.n; i++) {
      const p = sc.line.at(this.u[i]), d = this.d[i];
      this.tx[i] = v.X(p.x) - p.nx * d; this.ty[i] = v.Y(p.y) + p.ny * d;
      if (!this.isMoving[i] && (this.tx[i] !== this.x[i] || this.ty[i] !== this.y[i])) { this.isMoving[i] = 1; this.moving[this.nMoving++] = i; }
    }
  }
  // grains ease to their new places: reshaping the line reads as raking it
  slide(dt, calm) {
    const { x, y, tx, ty, s, moving, isMoving } = this, ink = this.sc.ink;
    let k = 0, n = this.nMoving;
    while (k < n) {
      const i = moving[k], ease = calm ? 1 : 1 - Math.exp(-dt / (0.07 * this.rate[i]));
      ink.stamp(x[i], y[i], s[i], -1);
      const ox = tx[i] - x[i], oy = ty[i] - y[i];
      if (ox * ox + oy * oy < 0.05 || ease === 1) { x[i] = tx[i]; y[i] = ty[i]; isMoving[i] = 0; moving[k] = moving[--n]; }
      else { x[i] += ox * ease; y[i] += oy * ease; k++; }
      ink.stamp(x[i], y[i], s[i], 1);
    }
    this.nMoving = n;
  }
}
function gaussR(r) { return (r() + r() + r() - 1.5) * 2; }

// ---- a pebble: a patchy stippled disc that spins with its horizontal speed --------
function pebbleGrains(seed, rad, solid) {
  const r = rng(1000 + seed), ox = [], oy = [], s = [], k = 47 / rad;
  const n = Math.round(rad * rad * (solid ? 6 : 4.2));
  for (let i = 0; i < n; i++) {
    const a = r() * 6.2832, q = Math.sqrt(r()), Rr = rad * (0.94 + 0.12 * noise(Math.cos(a) * 3 + 5 + seed, Math.sin(a) * 3 + 5));
    const x = Math.cos(a) * q * Rr * 1.06, y = Math.sin(a) * q * Rr * 0.94;
    if (!solid && patchy(x * k * 1.4 + 90 + seed * 37, y * k * 1.4 + 90) < 0.31) continue;
    ox.push(x); oy.push(y); s.push(0.65 + r() * 0.6);
  }
  return { ox: Float32Array.from(ox), oy: Float32Array.from(oy), s: Float32Array.from(s) };
}

// ---- grains that come and go: a ring, oldest lifted first ---------------------------
class Ring {
  constructor(ink, cap, w) { this.ink = ink; this.cap = cap; this.w = w; this.x = new Float32Array(cap); this.y = new Float32Array(cap); this.s = new Float32Array(cap); this.e = new Float64Array(cap); this.head = 0; this.len = 0; }
  push(x, y, s, expires) {
    if (this.len === this.cap) this.pop();
    const i = (this.head + this.len) % this.cap; this.x[i] = x; this.y[i] = y; this.s[i] = s; this.e[i] = expires; this.len++;
    this.ink.stamp(x, y, s, 1, this.w);
  }
  pop() { const i = this.head; this.ink.stamp(this.x[i], this.y[i], this.s[i], -1, this.w); this.head = (i + 1) % this.cap; this.len--; }
  expire(T) { while (this.len && this.e[this.head] <= T) this.pop(); }
  clear() { while (this.len) this.pop(); }
}

// ---- tufts of grass at the zone boundaries, taller for higher notes ------------------
class Tufts {
  constructor(sc) {
    this.sc = sc; const r = rng(77); this.list = [];
    for (let k = 1; k < ZONES; k++) for (const side of [-1, 1]) {
      const blades = [], nb = k % 7 === 0 ? 5 : 3;
      for (let b = 0; b < nb; b++) {
        const h = (5 + 1.75 * k) * (0.75 + 0.5 * r()), lean = (r() - 0.5) * 9 + side * 1.5, off = (b - (nb - 1) / 2) * 2.6 + (r() - 0.5) * 1.5, g = [];
        for (let i = 0, m = Math.round(h * 1.9); i < m; i++) { const t = r(); g.push(t, (1 - t) * 0.9 + 0.45); }
        blades.push({ h, lean, off, g });
      }
      this.list.push({ k, side, x: side * k * ZW, blades, bx: 0, by: 0, sway: 0, amp: 0, t0: 0, drawn: false });
    }
    this.place();
  }
  draw(t, sign) {
    const ink = this.sc.ink;
    for (const b of t.blades) for (let i = 0; i < b.g.length; i += 2) { const q = b.g[i]; ink.stamp(t.bx + b.off + (b.lean + t.sway) * q * q, t.by - b.h * q + 1.5, b.g[i + 1], sign); }
  }
  place() { // after the line moved
    const v = this.sc.view;
    for (const t of this.list) { if (t.drawn) this.draw(t, -1); t.bx = v.X(t.x); t.by = v.Y(this.sc.line.f(t.x)); this.draw(t, 1); t.drawn = true; }
  }
  stir(zone, speed, T) { // both boundaries of the zone, on both sides of the centre
    for (const t of this.list) if (t.k === zone || t.k === zone + 1) { t.amp = (3 + 7 * speed / 12) * (t.side < 0 ? -1 : 1) * (t.amp && T - t.t0 < 0.15 ? 1.2 : 1); t.t0 = T; }
  }
  frame(T, calm) {
    let busy = false;
    for (const t of this.list) {
      if (!t.amp) continue;
      const a = T - t.t0, env = Math.exp(-a / 0.5), s = calm ? 0 : t.amp * env * Math.sin(6.2832 * 2.4 * a + 1.2);
      if (env < 0.03) t.amp = 0; else busy = true;
      const now = t.amp ? s : 0; if (now === t.sway) continue;
      this.draw(t, -1); t.sway = now; this.draw(t, 1);
    }
    return busy;
  }
}

// ---- faint stippled bands for the zones (the pen look) -------------------------------
class Bands {
  constructor(sc) {
    this.sc = sc; const r = rng(31), v = sc.view;
    this.g = []; this.flash = Array.from({ length: ZONES }, () => ({ g: [], lit: false, until: 0 }));
    for (let z = 0; z < ZONES; z++) for (const side of [-1, 1]) {
      const area = ZW * v.S * 6 * v.S;
      for (let i = 0, n = Math.round(area * (z % 2 ? 0.0 : 0.014)); i < n; i++) this.g.push([side * (z + r()) * ZW, Math.pow(r(), 1.8), 0.8 + r() * 0.4]);
      for (let i = 0, n = Math.round(area * 0.03); i < n; i++) this.flash[z].g.push([side * (z + r()) * ZW, Math.pow(r(), 1.5), 0.8 + r() * 0.4]);
      if (z % 7 === 0 && z > 0) for (let f = 0; f < 1; f += 0.011) this.g.push([side * z * ZW, f, 1.0]); // the octave's dotted rule
    }
    this.drawn = null; this.place();
  }
  pos(p) { const v = this.sc.view, f = this.sc.line.f(p[0]), y0 = v.Y(f), y1 = v.Y(BALL_Y + 0.4); return [v.X(p[0]), y0 + (y1 - y0) * p[1] - 2]; }
  place() {
    const ink = this.sc.ink;
    if (this.drawn) for (const [x, y, s] of this.drawn) ink.stamp(x, y, s, -1, 0.5);
    this.drawn = this.g.map((p) => { const [x, y] = this.pos(p); ink.stamp(x, y, p[2], 1, 0.5); return [x, y, p[2]]; });
    for (const z of this.flash) if (z.lit) { this.light(z, -1); this.light(z, 1); }
  }
  light(z, sign) {
    const ink = this.sc.ink;
    if (sign < 0) { for (const [x, y, s] of z.drawn) ink.stamp(x, y, s, -1, 0.45); z.drawn = null; return; }
    z.drawn = z.g.map((p) => { const [x, y] = this.pos(p); ink.stamp(x, y, p[2], 1, 0.45); return [x, y, p[2]]; });
  }
  stir(zone, T) { const z = this.flash[zone]; z.until = T + 0.22; if (!z.lit) { z.lit = true; this.light(z, 1); } }
  frame(T) { for (const z of this.flash) if (z.lit && T >= z.until) { z.lit = false; this.light(z, -1); } }
}

// ---- the struck zone lit on the line itself (D33, after the studies) ---------------------
// A hit thickens and darkens the stretch of the bank's surface that lies in its zone, on both
// sides of the centre, then fades: layers of grains along the surface, lifted one after another.
const GLOW_LAYERS = 3;
class Glow {
  constructor(sc) {
    this.sc = sc; const r = rng(53), v = sc.view;
    this.zones = Array.from({ length: ZONES }, (_, z) => ({ layers: Array.from({ length: GLOW_LAYERS }, () => ({ g: [], drawn: null, until: 0 })) }));
    for (let z = 0; z < ZONES; z++) for (const side of [-1, 1]) {
      const len = ZW * v.S * 1.6; // px of surface, roughly, at the zone's slope
      for (const L of this.zones[z].layers) for (let i = 0, n = Math.round(len * 5); i < n; i++) {
        const d = -2.6 + 7 * Math.pow(r(), 1.4); // a little above the surface, more below it
        L.g.push([side * (z + r()) * ZW, d, 0.7 + r() * 0.6]);
      }
    }
  }
  pos(p) { const v = this.sc.view, L = this.sc.line, f = L.f(p[0]), n = L.normal(p[0]); return [v.X(p[0]) - n[0] * p[1], v.Y(f) + n[1] * p[1]]; }
  draw(L, sign) {
    const ink = this.sc.ink;
    if (sign < 0) { for (const [x, y, s] of L.drawn) ink.stamp(x, y, s, -1); L.drawn = null; return; }
    L.drawn = L.g.map((p) => { const [x, y] = this.pos(p); ink.stamp(x, y, p[2], 1); return [x, y, p[2]]; });
  }
  stir(zone, speed, T) {
    const hold = 0.12 + 0.1 * Math.min(1, speed / 12);
    this.zones[zone].layers.forEach((L, i) => { L.until = Math.max(L.until, T + hold + i * 0.13); if (!L.drawn) this.draw(L, 1); });
  }
  place() { for (const z of this.zones) for (const L of z.layers) if (L.drawn) { this.draw(L, -1); this.draw(L, 1); } }
  frame(T) { for (const z of this.zones) for (const L of z.layers) if (L.drawn && T >= L.until) this.draw(L, -1); }
  clear() { for (const z of this.zones) for (const L of z.layers) if (L.drawn) this.draw(L, -1); }
}

// ---- one paper: the ink, the line, the balls and everything they leave --------------------
class Scene {
  constructor(host, o) {
    this.o = o; this.host = host;
    const v = this.view = new View(o.w, o.h, o.x0, o.x1, o.y0);
    host.style.width = o.w + 'px'; host.style.height = o.h + 'px';
    const cv = document.createElement('canvas'); host.appendChild(cv);
    this.ink = new Ink(cv, o.w, o.h);
    this.line = new Line(o.shape || 'bowl');
    this.T = 0; this.hits = 0;
    this.trace = new Ring(this.ink, o.traceCap || 60000, o.traceInk || 0.22);
    this.settled = new Ring(this.ink, 40000, 1);
    this.dust = []; this.pebbles = new Map();
    this.sand = new Sand(this, o.look);
    if (o.tufts) this.tufts = new Tufts(this);
    if (o.bands) this.bands = new Bands(this);
    if (o.glow) this.glow = new Glow(this);
    if (o.labels) this.labels();
    this.orbit = o.orbit ? periodicOrbit() : null;
    this.setBalls(o.balls);
    if (o.editable) this.handles();
  }
  // ---- balls ----
  ballSpots(n) {
    if (this.o.drops) return this.o.drops.map((x) => (x === 'orbit' ? { x: -this.orbit.d, orbit: this.orbit } : { x }));
    const out = []; for (let i = 0; i < n; i++) out.push({ x: n === 1 ? 0 : -5 + 10 * i / (n - 1) }); return out;
  }
  setBalls(n) {
    this.nBalls = n;
    for (const p of this.pebbles.values()) this.pebble(p, -1);
    this.pebbles.clear();
    this.balls = this.ballSpots(n).map((s, i) => { const b = new Ball(i, s.x, BALL_Y, s.orbit); b.t0 = this.T; b.plan(this.line); return b; });
    for (const b of this.balls) { const p = { b, ...pebbleGrains(b.id + (this.o.seed || 0), this.o.pebble, this.o.look === 'pen'), cx: NaN, cy: NaN, a: 0 }; this.pebbles.set(b, p); this.place(p); this.pebble(p, 1); }
  }
  place(p) { const [x, y] = p.b.pos(this.T), v = this.view; p.cx = v.X(x); p.cy = v.Y(y) - this.o.pebble; p.a = p.b.angle; }
  pebble(p, sign) {
    const c = Math.cos(p.a), s = Math.sin(p.a), ink = this.ink;
    for (let i = 0; i < p.s.length; i++) ink.stamp(p.cx + p.ox[i] * c - p.oy[i] * s, p.cy + p.ox[i] * s + p.oy[i] * c, p.s[i], sign);
  }
  // ---- the line changed ----
  lineMoved() {
    this.sand.target();
    if (this.tufts) this.tufts.place();
    if (this.bands) this.bands.place();
    if (this.glow) this.glow.place();
    for (const b of this.balls) b.replan(this.line, this.T);
    this.drawHandles && this.drawHandles();
  }
  // ---- what a hit leaves on the paper ----
  hit(b, h, speed, calm) {
    this.hits++;
    const v = this.view, X = v.X(h.x), Y = v.Y(h.y), nx = h.nx, ny = -h.ny, tx = -ny, ty = nx, sp = Math.min(1, speed / 12);
    const zone = zoneOf(h.x);
    if (this.tufts) this.tufts.stir(zone, speed, this.T);
    if (this.bands) this.bands.stir(zone, this.T);
    if (this.glow) this.glow.stir(zone, speed, this.T);
    if (this.o.piles) { // the struck spot darkens: grains packed just under the surface, relaxing in a few seconds
      const m = Math.round(this.o.piles * (0.35 + 0.65 * sp)), w = 3 + 5 * sp;
      for (let i = 0; i < m; i++) { const a = gauss() * w * 0.6, d = R() * 3.5 + 0.5; this.settled.push(X + tx * a - nx * d, Y + ty * a - ny * d, 0.8 + R() * 0.6, this.T + 5 + R() * 4); }
    }
    if (!this.o.dust) return;
    const n = Math.round(this.o.dust * (0.15 + 0.85 * sp) * (0.7 + 0.6 * R())), gpx = G * v.S;
    for (let i = 0; i < n; i++) { // a puff of dust thrown along the normal, as hard as the hit
      const ang = Math.atan2(ny, nx) + gauss() * 0.6, u = speed * v.S * (0.06 + 0.3 * Math.pow(R(), 1.6));
      const g = { x0: X + nx * 1.5, y0: Y + ny * 1.5, vx: Math.cos(ang) * u, vy: Math.sin(ang) * u, t0: this.T, s: 0.5 + R() * 0.6, x: NaN, y: NaN, tl: Infinity, lx: 0, ly: 0 };
      // where and when it lands, worked out once
      for (let t = 1 / 240; t < 3; t += 1 / 240) {
        const x = g.x0 + g.vx * t, y = g.y0 + g.vy * t + 0.5 * gpx * t * t;
        if (y > v.h + 4 || x < -4 || x > v.w + 4) { g.tl = t; g.lx = NaN; break; }
        const f = this.line.f(v.wx(x)); if (f === f && t > 0.02 && y >= v.Y(f)) { g.tl = t; g.lx = x; g.ly = v.Y(f) + R() * 2.2; break; }
      }
      if (calm) { if (g.lx === g.lx) this.settled.push(g.lx, g.ly, g.s, this.T + 3 + R() * 4); continue; }
      if (this.dust.length < 5000) this.dust.push(g);
    }
  }
  // ---- one frame ----
  frame(dtReal, dtSim, calm, traceOn) {
    const T0 = this.T, T1 = this.T = T0 + dtSim, v = this.view, ink = this.ink;
    ink.stamps = 0;
    let busy = false;
    // the balls fly; hits in order of time within the frame
    if (dtSim > 0) for (const b of this.balls) {
      const p = this.pebbles.get(b);
      let ta = T0, guard = 0;
      while (b.next && b.next.T <= T1 && guard++ < 64) {
        const h = b.next;
        if (traceOn) this.traceSpan(b, ta, h.T);
        const t = h.T - b.t0, vx = b.vx, vy = b.vy - G * t, vn = vx * h.nx + vy * h.ny;
        b.px = h.x; b.py = h.y; b.t0 = h.T;
        if (h.out) { b.vx = h.out.vx; b.vy = h.out.vy; b.step = h.step; }
        else { b.vx = vx - 2 * vn * h.nx; b.vy = vy - 2 * vn * h.ny; }
        b.plan(this.line);
        this.hit(b, h, Math.abs(vn), calm);
        ta = h.T;
      }
      if (traceOn) this.traceSpan(b, ta, T1);
      b.angle += calm ? 0 : b.vx * v.S / this.o.pebble * dtSim;
      const [x, y] = b.pos(T1);
      if (y < this.o.y0 - 1 || Math.abs(x) > 9 || guard >= 64) { b.reset(T1); b.plan(this.line); } // gone: drop it again
      this.pebble(p, -1); this.place(p); this.pebble(p, 1);
    }
    // dust in flight
    if (dtSim > 0 && this.dust.length) {
      const gpx = G * v.S; let k = 0;
      for (const g of this.dust) {
        if (g.x === g.x) ink.stamp(g.x, g.y, g.s, -1);
        const t = T1 - g.t0;
        if (t >= g.tl) { if (g.lx === g.lx) this.settled.push(g.lx, g.ly, g.s, T1 + 3 + R() * 4); continue; }
        g.x = g.x0 + g.vx * t; g.y = g.y0 + g.vy * t + 0.5 * gpx * t * t; ink.stamp(g.x, g.y, g.s, 1);
        this.dust[k++] = g;
      }
      this.dust.length = k;
    }
    this.settled.expire(T1);
    if (this.sand.nMoving) { this.sand.slide(dtReal, calm); busy = true; }
    if (this.tufts && this.tufts.frame(T1, calm)) busy = true;
    if (this.bands) this.bands.frame(T1);
    if (this.glow) this.glow.frame(T1);
    return busy;
  }
  traceSpan(b, ta, tb) { // each flight leaves a faint stipple along its arc
    if (tb <= ta) return;
    const v = this.view, r = this.o.pebble;
    const [x0, y0] = b.pos(ta), [x1, y1] = b.pos(tb), len = Math.hypot(x1 - x0, y1 - y0) * v.S, n = Math.ceil(len / (this.o.traceStep || 2.2));
    for (let i = 0; i < n; i++) {
      const t = ta + (tb - ta) * (i + R()) / n, [x, y] = b.pos(t);
      this.trace.push(v.X(x) + gauss() * 0.25, v.Y(y) - r + gauss() * 0.25, this.o.traceGrain || 0.9, Infinity);
    }
  }
  clearPaper() { this.trace.clear(); this.settled.e.fill(0); this.settled.expire(Infinity); }
  // ---- note names under the line (the pen look) ----
  labels() {
    const box = document.createElement('div'); box.className = 'labels'; box.setAttribute('aria-hidden', 'true');
    for (let z = 0; z < ZONES; z++) for (const side of [-1, 1]) {
      if (z === 0 && side > 0) continue;
      const el = document.createElement('span'); el.textContent = noteName(z);
      el.style.left = this.view.X(z === 0 ? 0 : side * (z + 0.5) * ZW) + 'px'; if (z % 7 === 0) el.className = 'root';
      box.appendChild(el);
    }
    this.host.appendChild(box);
  }
  // ---- handles: drag them, or focus one and use the arrow keys; the mirror follows ----
  handles() {
    const NS = 'http://www.w3.org/2000/svg', svg = document.createElementNS(NS, 'svg'), v = this.view, L = this.line;
    svg.setAttribute('class', 'handles'); svg.setAttribute('width', this.o.w); svg.setAttribute('height', this.o.h);
    const poly = document.createElementNS(NS, 'polyline'); poly.setAttribute('class', 'cage'); svg.appendChild(poly);
    const spots = [
      { key: 'E', label: 'line end (mirrored)', side: -1, get: () => L.E, axis: 'y' },
      { key: 'E', label: 'line end (mirrored)', side: 1, get: () => L.E, axis: 'y' },
      { key: 'B', label: 'bend (mirrored)', side: -1, get: () => L.B, axis: 'xy' },
      { key: 'B', label: 'bend (mirrored)', side: 1, get: () => L.B, axis: 'xy' },
      { key: 'C', label: 'centre', side: -1, get: () => L.C, axis: 'y' },
    ];
    for (const s of spots) {
      const c = document.createElementNS(NS, 'circle'); c.setAttribute('r', 6); c.setAttribute('tabindex', '0'); c.setAttribute('role', 'slider');
      c.setAttribute('aria-label', `${s.label}: drag, or use the arrow keys`); s.el = c; svg.appendChild(c);
      const moveTo = (x, y) => {
        const E = { ...L.E }, B = { ...L.B }, C = { ...L.C }, p = s.key === 'E' ? E : s.key === 'B' ? B : C;
        if (s.axis.includes('x')) p.x = s.side < 0 ? x : -x;
        p.y = y; L.set(E, B, C); this.lineMoved(); this.wake();
      };
      c.addEventListener('pointerdown', (e) => {
        c.setPointerCapture(e.pointerId); svg.classList.add('editing'); c.focus();
        const mv = (e) => { const r = svg.getBoundingClientRect(); moveTo(v.wx(e.clientX - r.left), v.wy(e.clientY - r.top)); };
        const up = () => { c.removeEventListener('pointermove', mv); c.removeEventListener('pointerup', up); svg.classList.remove('editing'); };
        c.addEventListener('pointermove', mv); c.addEventListener('pointerup', up);
      });
      c.addEventListener('keydown', (e) => {
        const st = e.shiftKey ? 0.5 : 0.1, p = s.get(); let x = s.side < 0 ? p.x : -p.x, y = p.y;
        if (e.key === 'ArrowUp') y += st; else if (e.key === 'ArrowDown') y -= st;
        else if (e.key === 'ArrowLeft' && s.axis.includes('x')) x -= st; else if (e.key === 'ArrowRight' && s.axis.includes('x')) x += st;
        else return;
        e.preventDefault(); moveTo(x, y);
      });
    }
    this.drawHandles = () => {
      for (const s of spots) { const p = s.get(); s.el.setAttribute('cx', v.X(s.side < 0 ? p.x : -p.x)); s.el.setAttribute('cy', v.Y(p.y)); s.el.setAttribute('aria-valuetext', `x ${(s.side < 0 ? p.x : -p.x).toFixed(1)}, y ${p.y.toFixed(1)}`); }
      poly.setAttribute('points', [[L.E.x, L.E.y], [L.B.x, L.B.y], [0, L.C.y], [-L.B.x, L.B.y], [-L.E.x, L.E.y]].map(([x, y]) => `${v.X(x)},${v.Y(y)}`).join(' '));
    };
    this.drawHandles();
    this.host.appendChild(svg);
  }
  resetLine() { this.line.reset(); this.lineMoved(); }
}

// ---- the page: controls, keys, paper, frames ---------------------------------------
function page(cfg) {
  const scenes = cfg.scenes.map(([host, o]) => new Scene(document.querySelector(host), o));
  const media = matchMedia('(prefers-reduced-motion: reduce)');
  const q = new URLSearchParams(location.search);
  const st = { run: true, paper: q.get('paper') === 'dark' ? 'dark' : 'white', trace: cfg.trace !== false, speed: 1, calm: media.matches };
  const ctl = document.querySelector('#controls'), stats = location.hash === '#stats';
  const btn = (label, fn, pressed) => { const b = document.createElement('button'); b.type = 'button'; b.textContent = label; b.addEventListener('click', fn); if (pressed !== undefined) b.setAttribute('aria-pressed', pressed); return b; };
  const group = (name, ...els) => { const g = document.createElement('span'); g.className = 'group'; g.setAttribute('role', 'group'); g.setAttribute('aria-label', name); const l = document.createElement('span'); l.className = 'name'; l.textContent = name; g.append(l, ...els); ctl.appendChild(g); return g; };

  const white = btn('White', () => paper('white'), true), dark = btn('Dark', () => paper('dark'), false);
  group('Paper', white, dark);
  const run = btn('Pause', () => { st.run = !st.run; run.textContent = st.run ? 'Pause' : 'Play'; wake(); });
  const speed = btn('×1', () => { st.speed = st.speed === 1 ? 4 : st.speed === 4 ? 16 : 1; speed.textContent = '×' + st.speed; });
  group('Time', run, speed);
  if (cfg.ballControl) {
    const out = document.createElement('output'); out.textContent = scenes[0].nBalls;
    const set = (d) => { const n = Math.max(1, Math.min(24, scenes[0].nBalls + d)); scenes.forEach((s) => s.setBalls(n)); out.textContent = n; flush(); };
    group('Balls', btn('−', () => set(-1)), out, btn('+', () => set(1)));
  }
  const trace = btn('Orbit trace', () => { st.trace = !st.trace; trace.setAttribute('aria-pressed', st.trace); }, st.trace);
  const calm = btn('Reduced motion', () => { st.calm = !st.calm; calm.setAttribute('aria-pressed', st.calm); }, st.calm);
  const clear = btn('Clear the paper', () => { scenes.forEach((s) => s.clearPaper()); flush(); });
  const extra = [trace, calm, clear];
  if (scenes.some((s) => s.o.editable)) extra.push(btn('Reset the line', () => { scenes.forEach((s) => s.o.editable && s.resetLine()); wake(); }));
  group('Show', ...extra);
  media.addEventListener('change', () => { st.calm = media.matches; calm.setAttribute('aria-pressed', st.calm); });

  function paper(p) {
    st.paper = p; document.body.dataset.paper = p; white.setAttribute('aria-pressed', p === 'white'); dark.setAttribute('aria-pressed', p === 'dark');
    scenes.forEach((s) => s.ink.setPaper(p)); flush();
    try { const u = new URL(location.href); if (p === 'dark') u.searchParams.set('paper', 'dark'); else u.searchParams.delete('paper'); history.replaceState(null, '', u); } catch { /* file:// may refuse */ }
  }
  addEventListener('keydown', (e) => {
    if (e.target instanceof Element && e.target.closest('input, textarea, [role=slider]')) return;
    if (e.key === ' ' && !(e.target instanceof HTMLButtonElement)) { e.preventDefault(); run.click(); }
    else if (e.key === 'p' || e.key === 'P') paper(st.paper === 'white' ? 'dark' : 'white');
    else if (e.key === 't' || e.key === 'T') trace.click();
  });

  const info = document.querySelector('#info'), panel = stats && document.body.appendChild(Object.assign(document.createElement('pre'), { id: 'stats' }));
  let raf = 0, before = 0, worst = 0, frames = 0, sum = 0;
  function flush() { scenes.forEach((s) => s.ink.flush()); }
  function wake() { if (!raf) { before = performance.now() - 16; raf = requestAnimationFrame(frame); } }
  scenes.forEach((s) => { s.wake = wake; });
  function frame(now) {
    const t0 = performance.now(), dt = Math.min(0.05, Math.max(0.001, (now - before) / 1000)); before = now;
    let busy = false, stamps = 0, tiles = 0;
    for (const s of scenes) { if (s.frame(dt, st.run ? dt * st.speed : 0, st.calm, st.trace)) busy = true; stamps += s.ink.stamps; tiles += s.ink.flush(); }
    const ms = performance.now() - t0; frames++; sum += ms; worst = Math.max(worst, ms);
    if (info) info.textContent = cfg.info ? cfg.info(scenes) : '';
    if (panel && frames % 10 === 0) { panel.textContent = `${ms.toFixed(2)} ms this frame, mean ${(sum / frames).toFixed(2)}, worst ${worst.toFixed(2)}\n${stamps} grain stamps, ${tiles} tiles of 64 px\n${scenes.map((s) => s.sand.n + s.trace.len + s.settled.len).reduce((a, b) => a + b, 0).toLocaleString('en')} grains on the paper`; }
    raf = st.run || busy ? requestAnimationFrame(frame) : 0;
  }
  paper(st.paper);
  wake();
  return { scenes, st };
}

return { page, noteName, zoneOf, periodicOrbit };
})();
