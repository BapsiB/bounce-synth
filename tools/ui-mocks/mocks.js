'use strict';
// Bounce UI mocks (B5.8). A sketch to judge layout and controls, not the plugin: the balls run a
// rough Euler simulation on a parabola only so the controls have hits to react to.

const INK = '#18211b', ACC = '#4c6b3c', FAINT = '#7a827c';

// ---------------------------------------------------------------- state (the plugin's parameters)
const S = {
  playing: true, balls: 24,
  freeG: 11, lock: false, fallIdx: 3, bpm: 120,
  source: 'Position', root: 48, scale: 'Major', range: 2, transpose: 0,
  lenMode: 'Fixed', lenMs: 100, air: 50,
  vmin: 1, vmax: 127, vcurve: 0,
  grid: '1/8', triplet: false, swing: 50,
  restart: 'Off', follow: true, trace: true,
};
const FALLS = [0.25, 0.5, 1, 2, 4];
const FALL_LABELS = ['¼', '½', '1', '2', '4'];
const SCALES = {
  Major: [0, 2, 4, 5, 7, 9, 11], Minor: [0, 2, 3, 5, 7, 8, 10], Penta: [0, 2, 4, 7, 9],
  Dorian: [0, 2, 3, 5, 7, 9, 10], Chrom: [0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11],
};
const GRIDS = { '1/4': 1, '1/8': 0.5, '1/16': 0.25, '1/32': 0.125 };
const NOTE = ['C', 'C♯', 'D', 'D♯', 'E', 'F', 'F♯', 'G', 'G♯', 'A', 'A♯', 'B'];
const noteName = (m) => NOTE[((m % 12) + 12) % 12] + (Math.floor(m / 12) - 1); // C3 = 48
const clamp = (v, a, b) => Math.max(a, Math.min(b, v));
const fmtSigned = (v) => (v > 0 ? '+' : v < 0 ? '−' : '±') + Math.abs(v);

const syncers = [];
function change(key) {
  if (key === 'balls') spawn();
  if (['freeG', 'lock', 'fallIdx', 'bpm', 'balls'].includes(key)) traceGen++;
  for (const f of syncers) f();
}

function playedNotes() {
  const lo = S.root + S.transpose, out = [];
  for (let o = 0; o < S.range; o++) for (const d of SCALES[S.scale]) out.push(lo + 12 * o + d);
  out.push(lo + 12 * S.range);
  return out.filter((m) => m >= 0 && m <= 127);
}
function gridStep() { if (S.grid === 'Off') return 0; return GRIDS[S.grid] * (S.triplet ? 2 / 3 : 1); }

// ---------------------------------------------------------------- a rough simulation
const H = 6.5, HALF = 6;
const lineY = (x) => 0.18 * x * x, lineD = (x) => 0.36 * x;
let balls = [], HITS = [], clock = 0, traceGen = 0;
function fallTime() { return S.lock ? FALLS[S.fallIdx] * 60 / S.bpm : Math.sqrt(2 * H / S.freeG); }
function simG() { const T = fallTime(); return 2 * H / (T * T); }
function physG() { const T = FALLS[S.fallIdx] * 0.5; return 2 * H / (T * T); } // D36: g set by Fall
function spawn() {
  balls = [];
  const n = S.balls, pairs = Math.ceil(n / 2);
  for (let i = 0; i < n; i++) {
    const k = i >> 1, side = i & 1 ? 1 : -1;
    balls.push({ id: i, x: side * (0.25 + 4.6 * (k + 0.41) / pairs), y: H, vx: 0, vy: 0 });
  }
  traceGen++;
}
function noteFor(b) {
  if (S.source === 'Classic') return { note: 60 + (b.id % 24), zone: null };
  const ns = playedNotes(), f = Math.min(0.9999, Math.abs(b.x) / HALF), i = Math.floor(f * ns.length);
  return { note: ns[i], zone: [i / ns.length * HALF, (i + 1) / ns.length * HALF] };
}
function velFor(u) {
  return Math.round(S.vmin + (S.vmax - S.vmin) * Math.pow(u, Math.pow(4, -S.vcurve)));
}
function hit(b, speed, g) {
  const u = Math.min(1, speed / Math.sqrt(2 * g * H));
  const { note, zone } = noteFor(b);
  HITS.push({ t: clock, wall: performance.now(), x: b.x, u, note, vel: velFor(u), id: b.id, zone });
  if (HITS.length > 400) HITS.splice(0, HITS.length - 400);
}
function step(dt) {
  const g = simG(), n = Math.max(1, Math.ceil(dt * 900)), h = dt / n;
  for (let s = 0; s < n; s++) {
    clock += h;
    for (const b of balls) {
      b.vy -= g * h; b.x += b.vx * h; b.y += b.vy * h;
      if (b.x > 6.3) { b.x = 6.3; b.vx = -Math.abs(b.vx); }
      if (b.x < -6.3) { b.x = -6.3; b.vx = Math.abs(b.vx); }
      const ly = lineY(b.x);
      if (b.y < ly) {
        const d = lineD(b.x), L = Math.hypot(d, 1), nx = -d / L, ny = 1 / L;
        const vn = b.vx * nx + b.vy * ny;
        b.y = ly;
        if (vn < 0) { b.vx -= 2 * vn * nx; b.vy -= 2 * vn * ny; if (-vn > 0.4) hit(b, -vn, g); }
      }
    }
  }
}
const recent = (ms, now) => HITS.filter((h) => now - h.wall < ms);

// ---------------------------------------------------------------- the paper (canvas)
const PAPERS = [];
class Paper {
  constructor(host, pad = {}) {
    this.host = host;
    this.pad = Object.assign({ l: 24, r: 24, t: 16, b: 30 }, pad);
    this.c = document.createElement('canvas'); host.append(this.c);
    this.ctx = this.c.getContext('2d');
    this.tr = document.createElement('canvas'); this.tctx = this.tr.getContext('2d');
    this.gen = -1; PAPERS.push(this);
  }
  visible() { return this.host.offsetParent !== null; }
  X(x) { return this.cx + x * this.k; }
  Y(y) { return this.by - y * this.k; }
  fit() {
    const w = this.host.clientWidth, h = this.host.clientHeight, dpr = window.devicePixelRatio || 1;
    if (w === this.w && h === this.h && dpr === this.dpr) return;
    Object.assign(this, { w, h, dpr });
    for (const c of [this.c, this.tr]) { c.width = Math.round(w * dpr); c.height = Math.round(h * dpr); }
    this.c.style.width = w + 'px'; this.c.style.height = h + 'px';
    const p = this.pad;
    this.k = Math.min((w - p.l - p.r) / 12.6, (h - p.t - p.b) / 6.9);
    this.cx = p.l + (w - p.l - p.r) / 2; this.by = h - p.b - 4;
    this.r = Math.max(5, this.k * 0.11);
    this.buildBase(); this.gen = -1;
  }
  buildBase() {
    const b = (this.base = document.createElement('canvas'));
    b.width = this.c.width; b.height = this.c.height;
    const g = b.getContext('2d');
    g.scale(this.dpr, this.dpr);
    let seed = 7;
    const rnd = () => (seed = (seed * 16807) % 2147483647) / 2147483647;
    // centre guide and the ball line (faint)
    g.strokeStyle = INK; g.globalAlpha = 0.12; g.lineWidth = 1;
    g.beginPath(); g.moveTo(this.cx, this.pad.t); g.lineTo(this.cx, this.by); g.stroke();
    g.strokeStyle = ACC; g.globalAlpha = 0.45; g.setLineDash([3, 4]);
    g.beginPath(); g.moveTo(this.X(-5), this.Y(H)); g.lineTo(this.X(5), this.Y(H)); g.stroke();
    g.setLineDash([]);
    // the sand bank: grains under the line, thinning with depth
    g.fillStyle = INK;
    const N = Math.round(this.k * 12 * 22);
    for (let i = 0; i < N; i++) {
      const x = rnd() * 12 - 6, d = lineD(x), L = Math.hypot(d, 1);
      const far = rnd() < 0.08;
      const depth = -Math.log(1 - rnd() * 0.999) * (far ? 15 : 4.2);
      const gx = this.X(x) + (d / L) * depth, gy = this.Y(lineY(x)) + (1 / L) * depth;
      g.globalAlpha = far ? 0.3 : 0.18 + 0.6 * Math.exp(-depth / 9);
      g.fillRect(gx, gy, 0.95, 0.95);
    }
    g.globalAlpha = 1; g.lineWidth = 2.1; g.strokeStyle = INK; g.lineJoin = 'round';
    g.beginPath();
    for (let x = -6; x <= 6.0001; x += 0.02) { const px = this.X(x), py = this.Y(lineY(x)); x === -6 ? g.moveTo(px, py) : g.lineTo(px, py); }
    g.stroke();
  }
  stroke(g, a, b) { // the line from |x| = a to b, both sides
    for (const s of [-1, 1]) {
      g.beginPath();
      for (let x = a; x <= b + 1e-9; x += 0.02) { const px = this.X(s * x), py = this.Y(lineY(s * x)); x === a ? g.moveTo(px, py) : g.lineTo(px, py); }
      g.stroke();
    }
  }
  draw(now) {
    this.fit();
    const g = this.ctx, dpr = this.dpr;
    g.setTransform(1, 0, 0, 1, 0, 0);
    g.fillStyle = '#fff'; g.fillRect(0, 0, this.c.width, this.c.height);
    if (this.gen !== traceGen) { this.tctx.setTransform(1, 0, 0, 1, 0, 0); this.tctx.clearRect(0, 0, this.tr.width, this.tr.height); this.gen = traceGen; }
    const t = this.tctx;
    t.setTransform(dpr, 0, 0, dpr, 0, 0); t.fillStyle = INK; t.globalAlpha = 0.06;
    if (S.playing) for (const b of balls) t.fillRect(this.X(b.x) - 0.5, this.Y(b.y) - this.r - 0.5, 1, 1);
    if (S.trace) g.drawImage(this.tr, 0, 0);
    g.drawImage(this.base, 0, 0);
    g.setTransform(dpr, 0, 0, dpr, 0, 0);
    // the struck zone lit on the line (D33)
    g.strokeStyle = INK; g.lineCap = 'round';
    for (const h of recent(450, now)) {
      if (!h.zone) continue;
      const a = 1 - (now - h.wall) / 450;
      g.globalAlpha = 0.75 * a; g.lineWidth = 2 + 5 * a * (0.35 + 0.65 * h.u);
      this.stroke(g, h.zone[0], h.zone[1]);
    }
    // balls: stroked circles
    g.globalAlpha = 1; g.lineWidth = 1.4;
    for (const b of balls) { g.beginPath(); g.arc(this.X(b.x), this.Y(b.y) - this.r, this.r, 0, Math.PI * 2); g.stroke(); }
    // note names along the bottom
    if (S.source === 'Position') {
      const ns = playedNotes(), n = ns.length, zw = (HALF / n) * this.k;
      const stride = Math.max(1, Math.ceil(24 / zw));
      g.font = '11px "Helvetica Neue", Helvetica, sans-serif'; g.textAlign = 'center'; g.fillStyle = INK;
      for (let i = 0; i < n; i += stride) {
        const xm = ((i + 0.5) / n) * HALF, isRoot = (ns[i] - S.root - S.transpose) % 12 === 0;
        g.globalAlpha = isRoot ? 0.85 : 0.4;
        for (const s of [-1, 1]) g.fillText(noteName(ns[i]), this.X(s * xm), this.by + 19);
      }
    }
    g.globalAlpha = 1;
  }
}

// ---------------------------------------------------------------- small DOM helpers
function h(tag, attrs = {}, ...kids) {
  const e = document.createElement(tag);
  for (const [k, v] of Object.entries(attrs)) {
    if (k === 'class') e.className = v; else if (k.startsWith('on')) e[k] = v; else e.setAttribute(k, v);
  }
  for (const k of kids.flat()) if (k != null) e.append(k.nodeType ? k : document.createTextNode(k));
  return e;
}
function seg(key, options, cls = '', label = key) {
  const d = h('div', { class: 'seg ' + cls, role: 'radiogroup', 'aria-label': label });
  const bs = options.map(([v, l, title]) => {
    const b = h('button', { type: 'button', role: 'radio', title: title || '' }, l);
    b.onclick = () => { S[key] = v; change(key); };
    d.append(b); return [v, b];
  });
  d.onkeydown = (e) => {
    const i = bs.findIndex(([v]) => v === S[key]);
    const j = e.key === 'ArrowRight' ? i + 1 : e.key === 'ArrowLeft' ? i - 1 : -9;
    if (j >= 0 && j < bs.length) { S[key] = bs[j][0]; change(key); bs[j][1].focus(); e.preventDefault(); }
  };
  syncers.push(() => bs.forEach(([v, b]) => { b.setAttribute('aria-checked', String(S[key] === v)); b.tabIndex = S[key] === v ? 0 : -1; }));
  return d;
}
function num(key, { min, max, step = 1, fmt = (v) => String(v), px = 5, log = false, cls = '', label = key }) {
  const e = h('span', { class: 'num ' + cls, tabindex: 0, role: 'slider', 'aria-label': label, title: 'drag up or down · arrows · wheel' });
  const set = (v) => { v = clamp(Math.round(v / step) * step, min, max); if (v !== S[key]) { S[key] = +v.toFixed(4); change(key); } };
  const bump = (n) => set(log ? S[key] * Math.pow(1.06, n) : S[key] + n * step);
  e.onpointerdown = (ev) => {
    e.setPointerCapture(ev.pointerId); e.classList.add('dragging');
    const y0 = ev.clientY, v0 = S[key];
    e.onpointermove = (m) => { const n = Math.round((y0 - m.clientY) / px); set(log ? v0 * Math.pow(1.06, n) : v0 + n * step); };
    e.onpointerup = () => { e.onpointermove = null; e.classList.remove('dragging'); };
  };
  e.onkeydown = (ev) => {
    const big = ev.shiftKey ? 10 : 1;
    if (ev.key === 'ArrowUp' || ev.key === 'ArrowRight') { bump(big); ev.preventDefault(); }
    if (ev.key === 'ArrowDown' || ev.key === 'ArrowLeft') { bump(-big); ev.preventDefault(); }
  };
  e.onwheel = (ev) => { bump(ev.deltaY < 0 ? 1 : -1); ev.preventDefault(); };
  syncers.push(() => { e.textContent = fmt(S[key]); e.setAttribute('aria-valuenow', S[key]); e.setAttribute('aria-valuetext', fmt(S[key])); });
  return e;
}
function tog(key, label) {
  const b = h('button', { type: 'button', class: 'tog', 'aria-pressed': 'false' });
  b.onclick = () => { S[key] = !S[key]; change(key); };
  syncers.push(() => {
    b.setAttribute('aria-pressed', String(S[key]));
    b.innerHTML = `<svg width="13" height="13"><rect x="0.5" y="0.5" width="12" height="12" rx="1.5" fill="none" stroke="${INK}"/>${S[key] ? `<path d="M3 6.8 L5.6 9.4 L10.4 3.4" fill="none" stroke="${INK}" stroke-width="1.7" stroke-linecap="round" stroke-linejoin="round"/>` : ''}</svg>`;
    b.append(label);
  });
  return b;
}
function show(node, pred) { syncers.push(() => { node.style.display = pred() ? '' : 'none'; }); return node; }
function text(fn, cls = 'val') { const e = h('span', { class: cls }); syncers.push(() => { e.textContent = fn(); }); return e; }

const DRAWS = [];
function drawing(w, hgt, render, drag, { cls = '', label = '' } = {}) {
  const d = h('div', { class: 'draw ' + cls, role: 'img', 'aria-label': label });
  d.style.width = w + 'px'; d.style.height = hgt + 'px';
  const s = document.createElementNS('http://www.w3.org/2000/svg', 'svg');
  s.setAttribute('width', w); s.setAttribute('height', hgt); s.setAttribute('viewBox', `0 0 ${w} ${hgt}`);
  d.append(s);
  if (drag) {
    d.onpointerdown = (ev) => {
      d.setPointerCapture(ev.pointerId);
      const loc = (e) => { const r = d.getBoundingClientRect(); return [(e.clientX - r.left) * w / r.width, (e.clientY - r.top) * hgt / r.height]; };
      const st = drag.down(...loc(ev));
      d.onpointermove = (m) => drag.move(...loc(m), st);
      d.onpointerup = () => { d.onpointermove = null; if (drag.up) drag.up(st); };
    };
  }
  DRAWS.push({ div: d, svg: s, w, h: hgt, render, last: '' });
  return d;
}
const L = (x1, y1, x2, y2, a = 1, sw = 1, extra = '') => `<line x1="${x1}" y1="${y1}" x2="${x2}" y2="${y2}" stroke="${INK}" stroke-opacity="${a}" stroke-width="${sw}" ${extra}/>`;
const C = (cx, cy, r, { a = 1, sw = 1.2, fill = 'none', fa = 1 } = {}) => `<circle cx="${cx}" cy="${cy}" r="${r}" stroke="${INK}" stroke-opacity="${a}" stroke-width="${sw}" fill="${fill}" fill-opacity="${fa}"/>`;
const T = (x, y, s, { size = 11, a = 0.55, anchor = 'start', weight = 400 } = {}) => `<text x="${x}" y="${y}" font-size="${size}" fill="${INK}" fill-opacity="${a}" text-anchor="${anchor}" font-weight="${weight}" font-family="Helvetica Neue, Helvetica, sans-serif">${s}</text>`;
const RING = (x, y, r = 4.5) => `<circle cx="${x}" cy="${y}" r="${r}" fill="#fff" stroke="${INK}" stroke-width="1.3"/>`;

// ---------------------------------------------------------------- the parts

// Transport: one play/pause glyph and a reset, drawn in ink
function transport({ caps = false } = {}) {
  const play = h('button', { type: 'button', class: 'ib' });
  play.onclick = () => { S.playing = !S.playing; change('playing'); };
  const reset = h('button', { type: 'button', class: 'ib', 'aria-label': 'Reset', title: 'Reset: balls back on the ball line' },
    h('span', {}), caps ? h('span', { class: 'cap' }, 'Reset') : null);
  reset.firstChild.innerHTML = `<svg width="30" height="30"><circle cx="15" cy="15" r="14" fill="none" stroke="${INK}" stroke-opacity="0.25"/><path d="M20.5 11.5 A6.8 6.8 0 1 0 21.6 16.5" fill="none" stroke="${INK}" stroke-width="1.5" stroke-linecap="round"/><path d="M21.4 7.6 L20.8 11.9 L16.6 11.2" fill="none" stroke="${INK}" stroke-width="1.5" stroke-linecap="round" stroke-linejoin="round"/></svg>`;
  reset.onclick = () => { spawn(); HITS.length = 0; change('reset'); };
  syncers.push(() => {
    play.setAttribute('aria-label', S.playing ? 'Pause' : 'Play');
    play.title = S.playing ? 'Pause (space)' : 'Play (space)';
    const glyph = S.playing
      ? `<path d="M15.5 12 V24 M22.5 12 V24" stroke="${INK}" stroke-width="2" stroke-linecap="round"/>`
      : `<path d="M15 11 L25.5 18 L15 25 Z" fill="none" stroke="${INK}" stroke-width="1.7" stroke-linejoin="round"/>`;
    play.innerHTML = `<svg width="36" height="36"><circle cx="18" cy="18" r="17" fill="none" stroke="${INK}" stroke-width="1.3"/>${glyph}</svg>` + (caps ? `<span class="cap">${S.playing ? 'Pause' : 'Play'}</span>` : '');
  });
  return h('div', { class: 'row', style: 'gap:12px' }, play, reset);
}

// Balls: up to 100 small rings; drag across them to set the count; each flashes when it hits
function ballsPart(w, { rows = 2, compact = false } = {}) {
  const per = 100 / rows, hgt = rows * 9 + 4;
  const draw = drawing(w, hgt, (W, Hh, now) => {
    const sx = (W - 4) / per, r = Math.min(sx * 0.36, 3.1), lit = new Map();
    for (const x of recent(220, now)) lit.set(x.id, 1 - (now - x.wall) / 220);
    let s = '';
    for (let i = 0; i < 100; i++) {
      const row = Math.floor(i / per), col = i % per, cx = 2 + sx * (col + 0.5), cy = 2 + 4.5 + row * 9;
      const on = i < S.balls, l = lit.get(i) || 0;
      s += C(cx.toFixed(1), cy, r, { a: on ? 0.9 : 0.16, sw: on ? 1.1 : 0.8, fill: l ? INK : 'none', fa: l });
    }
    return s;
  }, {
    down(x, y) { this.move(x, y); },
    move(x, y) {
      const sx = (w - 4) / per, col = clamp(Math.floor((x - 2) / sx), 0, per - 1), row = clamp(Math.floor((y - 2) / 9), 0, rows - 1);
      const n = row * per + col + 1;
      if (n !== S.balls) { S.balls = n; change('balls'); }
    },
  }, { cls: 'ew', label: 'Ball count: drag across the rings' });
  const head = h('div', { class: 'row' }, num('balls', { min: 1, max: 100, label: 'Balls', cls: compact ? '' : '' }), h('span', { class: 'lbl' }, 'balls'));
  return h('div', {}, head, draw);
}

// Fall: a drop from the ball line to the line, its ticks bunched at the top as the ball speeds
// up; a ball drops along it in real time. Free: drag sets gravity. Tempo: ticks are ¼ beats.
function fallPart(w, hgt, { sideText = true } = {}) {
  const draw = drawing(w, hgt, (W, Hh, now) => {
    const Tf = fallTime(), x0 = 26, y0 = 12, y1 = Hh - 14;
    let s = '';
    s += `<line x1="6" y1="${y0}" x2="${x0 + 22}" y2="${y0}" stroke="${ACC}" stroke-width="1.2" stroke-dasharray="3 3"/>`;
    s += `<path d="M4 ${y1 - 7} Q ${x0} ${y1 + 7} ${x0 + 44} ${y1 - 7}" fill="none" stroke="${INK}" stroke-width="2"/>`;
    s += L(x0, y0, x0, y1, 0.3, 1, 'stroke-dasharray="1 3"');
    const unit = S.lock ? 60 / S.bpm / 4 : 0.1, major = S.lock ? 4 : 5;
    for (let k = 1; k * unit < Tf - 1e-9; k++) {
      const y = y0 + (y1 - y0) * Math.pow((k * unit) / Tf, 2), big = k % major === 0;
      s += L(x0 + 5, y.toFixed(1), x0 + (big ? 17 : 10), y.toFixed(1), big ? 0.75 : 0.35, 1);
      if (big && (y1 - y) > 8) s += T(x0 + 20, (y + 3.5).toFixed(1), S.lock ? `${k / 4}` : `${(k * unit).toFixed(1)}s`, { size: 9.5, a: 0.5 });
    }
    const per = Tf + 0.6, ph = (now / 1000) % per;
    const yb = ph < Tf ? y0 + (y1 - y0) * Math.pow(ph / Tf, 2) : y1;
    s += C(x0, Math.min(yb, y1 - 6).toFixed(1), 5.5, { sw: 1.3 });
    if (ph >= Tf && ph < Tf + 0.25) {
      const a = 1 - (ph - Tf) / 0.25;
      for (const dx of [-9, -5, 5, 9]) s += L(x0 + dx * 0.6, y1 - 4, x0 + dx, y1 - 9 - Math.abs(dx) * 0.3, 0.6 * a, 1);
    }
    if (sideText) {
      const tx = x0 + 64;
      if (S.lock) {
        s += T(tx, y0 + 18, `${FALL_LABELS[S.fallIdx]} ${FALLS[S.fallIdx] > 1 ? 'beats' : 'beat'}`, { size: 20, a: 1 });
        s += T(tx, y0 + 36, `= ${Tf.toFixed(2)} s at ${S.bpm} BPM`, { size: 11, a: 0.6 });
        s += T(tx, y0 + 51, `gravity ${physG().toFixed(1)}, set by the tempo`, { size: 11, a: 0.45 });
      } else {
        s += T(tx, y0 + 18, `g ${S.freeG.toFixed(1)}`, { size: 20, a: 1 });
        s += T(tx, y0 + 36, `the drop takes ${Tf.toFixed(2)} s`, { size: 11, a: 0.6 });
        s += T(tx, y0 + 51, 'drag ↕ heavier / lighter', { size: 11, a: 0.4 });
      }
    }
    return s;
  }, {
    down(x, y) { return { y, g: S.freeG, i: S.fallIdx }; },
    move(x, y, st) {
      if (S.lock) { const i = clamp(st.i + Math.round((y - st.y) / 26), 0, 4); if (i !== S.fallIdx) { S.fallIdx = i; change('fallIdx'); } }
      else { const g = clamp(+(st.g + (y - st.y) * 0.08).toFixed(1), 1, 30); if (g !== S.freeG) { S.freeG = g; change('freeG'); } }
    },
  }, { cls: 'ns', label: 'Fall: the drop from the ball line to the line' });
  const mode = seg('lock', [[false, 'Free'], [true, 'Tempo']], '', 'Time');
  const freeRow = show(h('span', { class: 'row', style: 'gap:6px' }, h('span', { class: 'lbl' }, 'g'), num('freeG', { min: 1, max: 30, step: 0.1, px: 3, fmt: (v) => v.toFixed(1), label: 'Gravity' })), () => !S.lock);
  const lockRow = show(h('span', { class: 'row', style: 'gap:6px' },
    seg('fallIdx', FALL_LABELS.map((l, i) => [i, l, `${FALLS[i]} beat fall`]), 'small', 'Fall in beats'), h('span', { class: 'lbl' }, 'beats'),
    num('bpm', { min: 20, max: 300, label: 'Tempo', px: 3 }), h('span', { class: 'lbl' }, 'BPM')), () => S.lock);
  return h('div', {}, h('div', { class: 'row' }, mode, freeRow, lockRow), draw);
}

// Pitch: a keyboard strip. The bracket is the played range (drag it to move the root, drag its
// right ring to set octaves); dots mark the scale; each hit lights its key.
function keysPart(w, hgt) {
  const isBlack = (m) => [1, 3, 6, 8, 10].includes(((m % 12) + 12) % 12);
  const geo = () => {
    const ns = playedNotes(), lo = ns[0], classic = S.source === 'Classic';
    const hi0 = ns[ns.length - 1], start = classic ? 48 : lo >= 36 && hi0 <= 96 ? 36 : clamp(12 * Math.floor(lo / 12), 0, 67), end = start + 60;
    const whites = []; for (let m = start; m <= end; m++) if (!isBlack(m)) whites.push(m);
    const ww = (w - 2) / whites.length, pos = new Map();
    whites.forEach((m, i) => pos.set(m, 1 + i * ww));
    for (let m = start; m <= end; m++) if (isBlack(m)) pos.set(m, pos.get(m - 1) + ww * 0.69);
    return { ns, lo, hi: ns[ns.length - 1], start, end, ww, pos, classic };
  };
  const top = 16;
  const keyAt = (x, y, G) => {
    const bw = G.ww * 0.62, kh = hgt - top - 1;
    if (y < top + kh * 0.6) for (const [m, px] of G.pos) if (isBlack(m) && x >= px && x <= px + bw) return m;
    for (const [m, px] of G.pos) if (!isBlack(m) && x >= px && x < px + G.ww) return m;
    return x < 1 ? G.start : G.end;
  };
  const draw = drawing(w, hgt, (W, Hh, now) => {
    const G = geo(), kh = Hh - top - 1, bw = G.ww * 0.62, set = new Set(G.ns), lit = new Map();
    for (const x of recent(600, now)) lit.set(x.note, Math.max(lit.get(x.note) || 0, 1 - (now - x.wall) / 600));
    const ka = G.classic ? 0.35 : 1;
    let s = '';
    for (const [m, px] of G.pos) {
      if (isBlack(m)) continue;
      const l = lit.get(m) || 0;
      s += `<rect x="${px.toFixed(1)}" y="${top}" width="${G.ww.toFixed(1)}" height="${kh}" fill="${INK}" fill-opacity="${(0.55 * l).toFixed(2)}" stroke="${INK}" stroke-opacity="${0.45 * ka}" stroke-width="0.8"/>`;
      if (!G.classic && set.has(m)) s += C((px + G.ww / 2).toFixed(1), top + kh - 5, 1.7, { a: 0, fill: l > 0.3 ? '#fff' : INK, fa: 0.85 });
      if (m % 12 === 0) s += T((px + G.ww / 2).toFixed(1), Hh + 11, noteName(m), { size: 9, a: 0.45, anchor: 'middle' });
    }
    for (const [m, px] of G.pos) {
      if (!isBlack(m)) continue;
      const l = lit.get(m) || 0;
      s += `<rect x="${px.toFixed(1)}" y="${top}" width="${bw.toFixed(1)}" height="${(kh * 0.6).toFixed(1)}" fill="${INK}" fill-opacity="${(0.85 * ka).toFixed(2)}"/>`;
      if (l) s += `<rect x="${(px + 1.2).toFixed(1)}" y="${top + 1.2}" width="${(bw - 2.4).toFixed(1)}" height="${(kh * 0.6 - 2.4).toFixed(1)}" fill="#fff" fill-opacity="${(0.8 * l).toFixed(2)}"/>`;
      if (!G.classic && set.has(m)) s += C((px + bw / 2).toFixed(1), top + kh * 0.6 - 4, 1.5, { a: 0, fill: '#fff', fa: 0.95 });
    }
    if (!G.classic) {
      const xl = G.pos.get(G.lo), xr = G.pos.get(G.hi) + (isBlack(G.hi) ? bw : G.ww), y = 7;
      s += L(xl, y, xr, y, 0.9, 1.4) + L(xl, y - 4, xl, y + 5, 0.9, 1.4);
      for (let o = 1; o < S.range; o++) { const p = G.pos.get(G.lo + 12 * o); if (p != null) s += L(p, y - 2, p, y + 2, 0.6, 1); }
      s += RING(xr, y, 4);
    } else {
      s += T(W / 2, 10, 'Classic: the note is set by the ball (C4 + ball number), not the line', { size: 10, a: 0.6, anchor: 'middle' });
    }
    return s;
  }, {
    down(x, y) {
      const G = geo();
      if (G.classic) return { mode: 'none' };
      const xr = G.pos.get(G.hi) + (isBlack(G.hi) ? G.ww * 0.62 : G.ww);
      if (Math.abs(x - xr) < 9 && y < top + 2) return { mode: 'range', G };
      const st = { mode: 'root', G }; this.move(x, y, st); return st;
    },
    move(x, y, st) {
      if (st.mode === 'range') {
        const m = keyAt(x, top + 30, st.G), r = clamp(Math.round((m - st.G.lo) / 12), 1, 4);
        if (r !== S.range) { S.range = r; change('range'); }
      } else if (st.mode === 'root') {
        const m = keyAt(x, y < top ? top + 30 : y, st.G), r = clamp(m - S.transpose, 0, 127);
        if (r !== S.root) { S.root = r; change('root'); }
      }
    },
  }, { cls: 'ptr', label: 'Pitch: the played range on a keyboard' });
  return draw;
}
function pitchPart(w, kh = 50) {
  const range = text(() => {
    const ns = playedNotes();
    return S.source === 'Classic' ? 'by ball' : `${noteName(ns[0])} – ${noteName(ns[ns.length - 1])}`;
  });
  return h('div', {},
    h('div', { class: 'row' }, seg('source', [['Position', 'Position', 'The note is set by where the ball lands'], ['Classic', 'Classic', 'The note is set by the ball']], '', 'Pitch source'), h('span', { class: 'spacer' }), range),
    h('div', { class: 'row' }, seg('scale', Object.keys(SCALES).map((k) => [k, k]), 'small', 'Scale')),
    h('div', { style: 'margin:6px 0 14px' }, keysPart(w, kh)),
    h('div', { class: 'row' },
      h('span', { class: 'lbl' }, 'root'), num('root', { min: 0, max: 127, fmt: noteName, label: 'Root' }),
      h('span', { class: 'lbl' }, '· over'), num('range', { min: 1, max: 4, px: 12, fmt: (v) => v + ' oct', label: 'Range in octaves' }),
      h('span', { class: 'lbl' }, '· shift'), num('transpose', { min: -24, max: 24, px: 6, fmt: (v) => fmtSigned(v) + ' st', label: 'Transpose' })));
}

// Velocity: the curve from impact speed (soft … hard) to velocity. Drag its ends for min and max,
// its middle to bend it; every hit lands on it as a dot.
function velPart(w, hgt) {
  const Lp = 26, Rp = w - 8, Tp = 8, Bp = hgt - 18;
  const X = (u) => Lp + u * (Rp - Lp), Y = (v) => Bp - ((v - 1) / 126) * (Bp - Tp);
  const draw = drawing(w, hgt, (W, Hh, now) => {
    let s = L(Lp, Bp, Rp, Bp, 0.35) + L(Lp, Tp, Lp, Bp, 0.35) + L(Lp, Y(64), Rp, Y(64), 0.12, 1, 'stroke-dasharray="2 3"');
    s += T(Lp - 5, Tp + 4, '127', { size: 9, anchor: 'end', a: 0.45 }) + T(Lp - 5, Bp + 3, '1', { size: 9, anchor: 'end', a: 0.45 });
    s += T(Lp, Hh - 3, 'soft hit', { size: 9.5, a: 0.45 }) + T(Rp, Hh - 3, 'hard hit', { size: 9.5, a: 0.45, anchor: 'end' });
    const e = Math.pow(4, -S.vcurve);
    let d = '';
    for (let i = 0; i <= 48; i++) { const u = i / 48, v = S.vmin + (S.vmax - S.vmin) * Math.pow(u, e); d += (i ? 'L' : 'M') + X(u).toFixed(1) + ' ' + Y(v).toFixed(1); }
    s += `<path d="${d}" fill="none" stroke="${INK}" stroke-width="1.6"/>`;
    for (const x of recent(2500, now)) {
      const a = 1 - (now - x.wall) / 2500;
      s += C(X(x.u).toFixed(1), Y(x.vel).toFixed(1), 2.3, { a: 0, fill: INK, fa: (0.75 * a).toFixed(2) });
      if (now - x.wall < 250) s += L(Lp, Y(x.vel).toFixed(1), Lp + 6, Y(x.vel).toFixed(1), 1 - (now - x.wall) / 250, 2);
    }
    s += RING(X(0), Y(S.vmin)) + RING(X(1), Y(S.vmax));
    s += RING(X(0.5), Y(S.vmin + (S.vmax - S.vmin) * Math.pow(0.5, e)), 3.5);
    return s;
  }, {
    down(x, y) { const u = (x - Lp) / (Rp - Lp); return { mode: u < 0.3 ? 'vmin' : u > 0.7 ? 'vmax' : 'curve', y, c: S.vcurve }; },
    move(x, y, st) {
      if (st.mode === 'curve') { const c = clamp(+(st.c + (st.y - y) * 0.015).toFixed(2), -1, 1); if (c !== S.vcurve) { S.vcurve = c; change('vcurve'); } return; }
      const v = clamp(Math.round(1 + ((Bp - y) / (Bp - Tp)) * 126), 1, 127);
      if (v !== S[st.mode]) { S[st.mode] = v; change(st.mode); }
    },
  }, { cls: 'grab', label: 'Velocity curve: impact speed to velocity' });
  return h('div', {},
    draw,
    h('div', { class: 'row' }, h('span', { class: 'lbl' }, 'velocity'), num('vmin', { min: 1, max: 127, px: 2, label: 'Velocity min' }), h('span', { class: 'lbl' }, 'to'),
      num('vmax', { min: 1, max: 127, px: 2, label: 'Velocity max' }), h('span', { class: 'lbl' }, '· curve'),
      num('vcurve', { min: -1, max: 1, step: 0.01, px: 2, fmt: (v) => (v >= 0 ? '+' : '−') + Math.abs(v).toFixed(2), label: 'Velocity curve' })));
}

// Length: one ball's hits on a 2-second strip and the notes they make, a playhead running over
// them. The bars change with the mode; drag a bar's end to set the length.
function lengthPart(w, hgt) {
  const span = 2, P = [0, 0.52, 0.92, 1.22, 1.46, 1.66, 1.82], Lp = 6, Rp = w - 6;
  const X = (t) => Lp + (t / span) * (Rp - Lp), tOf = (x) => ((x - Lp) / (Rp - Lp)) * span;
  const end = (i) => {
    const p = P[i], nx = i + 1 < P.length ? P[i + 1] : span + P[0];
    const e = S.lenMode === 'Fixed' ? p + S.lenMs / 1000 : S.lenMode === 'Next hit' ? nx : p + (S.air / 100) * (nx - p);
    return { e: Math.min(e, nx), cut: S.lenMode === 'Fixed' && p + S.lenMs / 1000 > nx, nx };
  };
  const draw = drawing(w, hgt, (W, Hh, now) => {
    const ph = (now / 1000) % span, yb = 20, bh = 9;
    let s = L(Lp, yb + bh + 6, Rp, yb + bh + 6, 0.15);
    for (let i = 0; i < P.length; i++) {
      const p = P[i], { e, cut } = end(i), x0 = X(p), x1 = X(Math.min(e, span));
      s += L(x0, 3, x0, yb - 3, 0.5) + C(x0, 6, 2.6, { sw: 1 });
      const on = ph >= p && ph < e;
      s += `<rect x="${x0.toFixed(1)}" y="${yb}" width="${Math.max(1.5, x1 - x0).toFixed(1)}" height="${bh}" rx="1" fill="${INK}" fill-opacity="${on ? 0.7 : 0.1}" stroke="${INK}" stroke-opacity="0.8" stroke-width="0.9"/>`;
      if (cut && e <= span) s += L(x1 + 1.5, yb - 2, x1 - 1.5, yb + bh + 2, 0.8, 1.2);
      if (i === 0 && S.lenMode !== 'Next hit') s += RING(x1, yb + bh / 2, 3.6);
    }
    s += L(X(ph).toFixed(1), 0, X(ph).toFixed(1), yb + bh + 4, 0.9, 1, `stroke="${ACC}"`).replace(`stroke="${INK}" `, '');
    s += T(Lp, Hh - 2, '0', { size: 9, a: 0.4 }) + T(X(1), Hh - 2, '1 s', { size: 9, a: 0.4, anchor: 'middle' }) + T(Rp, Hh - 2, '2 s', { size: 9, a: 0.4, anchor: 'end' });
    return s;
  }, {
    down(x, y) { this.move(x, y); },
    move(x) {
      const t = clamp(tOf(x), 0, span);
      if (S.lenMode === 'Fixed') { const v = clamp(Math.round(t * 1000), 5, 4000); if (v !== S.lenMs) { S.lenMs = v; change('lenMs'); } }
      if (S.lenMode === 'Air') { const v = clamp(Math.round((t / P[1]) * 100), 5, 100); if (v !== S.air) { S.air = v; change('air'); } }
    },
  }, { cls: 'ew', label: 'Note length: one ball’s notes over two seconds' });
  return h('div', {},
    h('div', { class: 'row' }, seg('lenMode', [['Fixed', 'Fixed'], ['Next hit', 'To next hit'], ['Air', 'Air time']], 'small', 'Note length'), h('span', { class: 'spacer' }),
      show(h('span', {}, num('lenMs', { min: 5, max: 4000, log: true, px: 3, fmt: (v) => (v >= 1000 ? (v / 1000).toFixed(2) + ' s' : v + ' ms'), label: 'Length' })), () => S.lenMode === 'Fixed'),
      show(h('span', {}, num('air', { min: 5, max: 100, px: 2, fmt: (v) => v + ' % of the flight', label: 'Air share' })), () => S.lenMode === 'Air'),
      show(h('span', { class: 'lbl' }, 'legato'), () => S.lenMode === 'Next hit')),
    draw);
}

// Rhythm: one bar of the host's grid. Each hit drops from where it fell to the grid line it waits
// for (delay only). Drag sideways to swing every second line.
function gridPart(w, hgt, { swingRow = true } = {}) {
  const Lp = 6, Rp = w - 6, X = (b) => Lp + (b / 4) * (Rp - Lp);
  const draw = drawing(w, hgt, (W, Hh, now) => {
    const st = gridStep(), yt = 8, yg = Hh - 16;
    let s = '';
    for (let b = 0; b <= 4; b++) s += L(X(b), yt - 4, X(b), yg + 4, b % 4 === 0 ? 0.6 : 0.3, 1);
    const lines = [];
    if (st) {
      for (let k = 0; k * st < 4 - 1e-9; k++) {
        const pos = k * st + (k % 2 ? st * (2 * S.swing / 100 - 1) : 0);
        lines.push(pos);
        s += L(X(pos).toFixed(1), yg - 7, X(pos).toFixed(1), yg + 3, k % 2 ? 0.95 : 0.6, k % 2 && S.swing > 50 ? 1.6 : 1);
      }
      lines.push(4);
    }
    s += L(Lp, yg + 3, Rp, yg + 3, 0.5);
    for (const x of recent(2200, now)) {
      const a = 1 - (now - x.wall) / 2200, beat = ((x.t * S.bpm) / 60) % 4;
      const q = st ? lines.find((p) => p >= beat - 1e-9) : beat;
      const rx = X(beat), qx = X(q);
      s += C(rx.toFixed(1), yt + 4, 2, { a: 0, fill: INK, fa: (0.5 * a).toFixed(2) });
      s += L(rx.toFixed(1), yt + 6, qx.toFixed(1), yg - 9, (0.25 * a).toFixed(2), 1);
      s += C(qx.toFixed(1), yg - 10, 2.4, { a: 0, fill: INK, fa: (0.85 * a).toFixed(2) });
    }
    for (let b = 0; b < 4; b++) s += T(X(b) + 3, Hh - 2, String(b + 1), { size: 9, a: 0.4 });
    return s;
  }, {
    down(x) { return { x, s: S.swing }; },
    move(x, y, st) { if (!gridStep()) return; const v = clamp(Math.round(st.s + (x - st.x) * 0.15), 50, 75); if (v !== S.swing) { S.swing = v; change('swing'); } },
  }, { cls: 'ew', label: 'Quantize: one bar of the grid, with each hit and where it lands' });
  return h('div', {},
    h('div', { class: 'row' }, h('span', { class: 'lbl' }, 'grid'), seg('grid', ['Off', '1/4', '1/8', '1/16', '1/32'].map((g) => [g, g]), 'small', 'Quantize'),
      tog('triplet', 'triplets')),
    draw,
    swingRow ? swingNum(true) : null);
}
function swingNum(hint) {
  return h('span', { class: 'row', style: 'display:inline-flex;gap:6px' }, h('span', { class: 'lbl' }, 'swing'), num('swing', { min: 50, max: 75, px: 4, fmt: (v) => v + ' %', label: 'Swing' }),
    hint ? h('span', { class: 'lbl', style: 'font-size:11px' }, '· or drag the bar sideways') : null);
}

function hostPart({ inline = false } = {}) {
  const restart = h('span', { class: 'row', style: 'display:inline-flex;gap:4px' }, h('span', { class: 'lbl' }, 'restart every'),
    seg('restart', [['Off', 'off'], ['1', '1'], ['2', '2'], ['4', '4'], ['8', '8']], 'small', 'Restart every'), h('span', { class: 'lbl' }, 'bars'));
  if (inline) return h('div', { class: 'row', style: 'gap:18px' }, tog('follow', 'Follow host'), restart);
  return h('div', {}, h('div', { class: 'row' }, tog('follow', 'Follow host')), h('div', { class: 'row' }, restart));
}

function traceButton() {
  const b = h('button', { type: 'button', class: 'ib', title: 'Orbit trace' });
  b.onclick = () => { S.trace = !S.trace; change('trace'); };
  syncers.push(() => {
    b.setAttribute('aria-pressed', String(S.trace)); b.setAttribute('aria-label', 'Orbit trace');
    b.innerHTML = `<svg width="30" height="22"><path d="M3 17 Q 9 -4 15 11 Q 21 26 27 5" fill="none" stroke="${INK}" stroke-width="1.3" stroke-dasharray="${S.trace ? '1.2 2.2' : '0'}" stroke-opacity="${S.trace ? 1 : 0.35}" stroke-linecap="round"/>${S.trace ? '' : `<path d="M5 19 L25 3" stroke="${INK}" stroke-width="1.2"/>`}</svg><span class="cap">Trace</span>`;
  });
  return b;
}
function header(center) {
  return h('div', { class: 'head' }, h('span', { class: 'word' }, 'Bounce'), h('span', { class: 'beta' }, 'beta'), h('span', { class: 'maker' }, 'Cuicui Instruments'),
    h('span', { class: 'spacer' }), center || null, center ? h('span', { class: 'spacer' }) : null, traceButton());
}
function sect(title, aside, ...kids) {
  return h('div', { class: 'sect' }, h('h3', {}, title, aside ? h('span', { class: 'aside' }, aside) : null), ...kids);
}
function status() {
  const e = h('div', { class: 'status' });
  setInterval(() => { e.textContent = `t ${clock.toFixed(1)} s · ${HITS.filter((x) => performance.now() - x.wall < 1000).length} hits/s · ${S.balls} balls`; }, 250);
  return e;
}
function place(node, css) { node.style.cssText += ';position:absolute;' + css; return node; }

// ---------------------------------------------------------------- A · the margin column
function mockA(root) {
  const f = h('div', { class: 'frame' });
  f.append(header());
  // a quiet toolbar over the paper
  f.append(place(h('div', { class: 'row', style: 'gap:22px;align-items:flex-end' }, transport(), ballsPart(330), h('span', { class: 'spacer' }), hostPart({ inline: true })), 'left:22px;top:58px;width:826px'));
  const paper = place(h('div', { class: 'paper' }), 'left:12px;top:110px;width:840px;height:584px');
  new Paper(paper, { b: 26 });
  f.append(paper);
  f.append(place(status(), 'right:384px;top:116px'));
  const col = place(h('div', {}), 'left:878px;top:66px;width:322px');
  col.append(
    sect('Motion', null, fallPart(322, 88)),
    h('div', { style: 'height:8px' }),
    sect('Pitch', null, pitchPart(322, 40)),
    h('div', { style: 'height:8px' }),
    sect('Notes', null, lengthPart(322, 42), h('div', { style: 'height:6px' }), velPart(322, 64)),
    h('div', { style: 'height:8px' }),
    sect('Rhythm', swingNum(false), gridPart(322, 46, { swingRow: false })));
  f.append(col);
  root.append(f);
}

// ---------------------------------------------------------------- B · the rack under the paper
function mockB(root) {
  const f = h('div', { class: 'frame' });
  f.append(header(transport({ caps: false })));
  const paper = place(h('div', { class: 'paper' }), 'left:12px;top:56px;width:1196px;height:370px');
  new Paper(paper, { b: 24, l: 180, r: 180 });
  f.append(paper);
  f.append(place(status(), 'left:22px;top:404px'));
  const rack = place(h('div', { style: 'display:grid;grid-template-columns:repeat(4,1fr);gap:0' }), 'left:12px;top:440px;width:1196px;height:256px;border-top:1px solid var(--rule)');
  const cell = (node) => h('div', { style: 'padding:12px 16px 0;border-left:1px solid var(--rule)' }, node);
  const W = 266;
  rack.append(
    cell(sect('Motion', null, ballsPart(W), h('div', { style: 'height:6px' }), fallPart(W, 92))),
    cell(sect('Pitch', null, pitchPart(W, 60))),
    cell(sect('Notes', null, lengthPart(W, 40), h('div', { style: 'height:4px' }), velPart(W, 82))),
    cell(sect('Rhythm', null, gridPart(W, 70), h('div', { style: 'height:14px' }), sect('Host', null, hostPart()))));
  rack.firstChild.style.borderLeft = '0';
  f.append(rack);
  root.append(f);
}

// ---------------------------------------------------------------- C · everything on the paper
function mockC(root) {
  const f = h('div', { class: 'frame' });
  f.append(header(transport()));
  const paper = place(h('div', { class: 'paper' }), 'left:0;top:56px;width:1220px;height:648px');
  new Paper(paper, { l: 230, r: 330, b: 64, t: 20 });
  f.append(paper);
  // left margin: motion, as annotations beside the ball line
  f.append(place(h('div', {}, ballsPart(196, { rows: 4 }), h('div', { style: 'height:16px' }), fallPart(196, 170)), 'left:24px;top:90px;width:196px'));
  // bottom: pitch as a sentence under the note names
  const sel = (key, opts, label) => {
    const e = h('select', { 'aria-label': label }, ...opts.map(([v, l]) => h('option', { value: v }, l)));
    e.onchange = () => { S[key] = e.value; change(key); };
    syncers.push(() => { e.value = S[key]; });
    return e;
  };
  f.append(place(h('div', { class: 'sentence' },
    'Notes follow the', sel('source', [['Position', 'place each ball lands'], ['Classic', 'ball (Classic)']], 'Pitch source'), '·',
    show(h('span', { class: 'sentence', style: 'display:inline-flex' }, num('root', { min: 0, max: 127, fmt: noteName, label: 'Root' }),
      sel('scale', Object.keys(SCALES).map((k) => [k, { Penta: 'pentatonic', Chrom: 'chromatic' }[k] || k.toLowerCase()]), 'Scale'),
      'across', num('range', { min: 1, max: 4, px: 12, label: 'Range' }), 'octaves, transposed',
      num('transpose', { min: -24, max: 24, px: 6, fmt: fmtSigned, label: 'Transpose' })), () => S.source === 'Position')),
  'left:230px;width:660px;bottom:14px'));
  // right margin: one drawer at a time
  const panels = {
    Pitch: h('div', {}, sect('Pitch', null, pitchPart(268, 52))),
    Notes: h('div', {}, sect('Length', null, lengthPart(268, 42)), h('div', { style: 'height:14px' }), sect('Velocity', null, velPart(268, 160))),
    Rhythm: h('div', {}, sect('Quantize', null, gridPart(268, 70)), h('div', { style: 'height:16px' }), sect('Host', null, hostPart())),
  };
  const drawer = place(h('div', { class: 'drawer' }), 'right:34px;top:72px;width:304px;bottom:14px');
  const tabs = place(h('div', { class: 'drawer-tabs', role: 'tablist' }), 'top:80px');
  let open = 'Notes';
  for (const [name, node] of Object.entries(panels)) {
    drawer.append(node);
    const b = h('button', { role: 'tab' }, name);
    b.onclick = () => { open = open === name ? null : name; change('drawer'); };
    syncers.push(() => { b.setAttribute('aria-selected', String(open === name)); node.style.display = open === name ? '' : 'none'; });
    tabs.append(b);
  }
  syncers.push(() => drawer.classList.toggle('closed', !open));
  f.append(drawer, tabs);
  root.append(f);
}

// ---------------------------------------------------------------- the parts sheet
function parts(root) {
  const g = h('div', { class: 'parts' });
  const card = (title, node, cap) => h('div', { class: 'card' }, sect(title, null, node), h('p', { class: 'cap', innerHTML: cap }));
  const capped = (title, node, cap) => { const c = card(title, node, ''); c.lastChild.innerHTML = cap; return c; };
  g.append(
    capped('Transport', transport({ caps: true }), '<b>Replaces</b> the Play / Pause / Reset words. One button that turns from play to pause, a reset arrow; space bar plays and pauses.'),
    capped('Balls', ballsPart(340), '<b>Replaces</b> the Balls slider. A hundred rings: drag across them, or drag the number. <b>Feedback:</b> each ring flashes when its ball hits, so you see which balls are busy.'),
    capped('Motion', fallPart(340, 130), '<b>Replaces</b> Gravity, Tempo lock, Fall and Tempo. A drop from the ball line to the line; its ticks bunch at the top as the ball speeds up. <b>Free</b>: drag the drawing to make it heavier or lighter. <b>Tempo</b>: the ticks are quarter beats, the fall is chosen in beats.'),
    capped('Pitch', pitchPart(340, 56), '<b>Replaces</b> Source, Root, Scale, Range, Transpose. The bracket is what plays: drag along the keys to move the root, drag its ring to add octaves; dots are the scale. <b>Feedback:</b> each hit lights its key.'),
    capped('Note length', lengthPart(340, 44), '<b>Replaces</b> Length, Fixed and Air share. One ball’s hits over two seconds and the notes they make, under a playhead. A slash marks a note cut by the next hit. Drag the ring to set the length.'),
    capped('Velocity', velPart(340, 110), '<b>Replaces</b> Vel min, Vel max, Vel curve. The curve from a soft hit to a hard one: drag its ends for min and max, its middle to bend it. <b>Feedback:</b> every hit lands on the curve as a dot, and ticks on the left axis.'),
    capped('Quantize', gridPart(340, 80), '<b>Replaces</b> Quantize and Swing. One bar of the grid; each hit falls from where it happened to the line it waits for (delay only). Drag sideways to swing every second line.'),
    capped('Host', hostPart(), 'Follow host and Restart every, only in a plugin host. Bars as words, not a list.'),
  );
  root.append(g);
}

// ---------------------------------------------------------------- page
const NOTES = {
  A: ['A · Margin column', [
    'The paper keeps the left two-thirds, as today; the right column holds Motion, Pitch, Notes and Rhythm, each a drawing you can drag, plus a row of words or numbers for exact values.',
    'Over the paper: play / reset, the ball count as rings, and the host settings (Follow host, Restart every).',
    'Closest to the current layout: the same places, fewer and quieter controls.',
  ]],
  B: ['B · Rack under the paper', [
    'The paper runs the full width, shorter; under it four equal panels, side by side, like a device on a rack.',
    'Play and reset sit in the header between the name and the trace switch.',
    'More room for each drawing (the fall, the keyboard, the velocity curve are larger); less height for the bank.',
  ]],
  C: ['C · On the paper', [
    'The whole window is paper. Motion is written in the left margin beside the ball line; pitch is a sentence under the note names (“C3 major across 2 octaves”); Pitch, Notes and Rhythm open one at a time in a drawer on the right.',
    'Fewest things visible at once; the bank is the largest of the three.',
    'Click a drawer’s tab again to close it.',
  ]],
  P: ['Parts', [
    'Each control on its own, with what it replaces. The same parts are used in A, B and C; they all act on the same balls.',
  ]],
};
function main() {
  const stage = document.getElementById('stage'), notes = document.getElementById('notes');
  const scaler = h('div', { class: 'scaler' });
  stage.append(scaler);
  const mocks = {};
  for (const [id, fn] of Object.entries({ A: mockA, B: mockB, C: mockC, P: parts })) {
    const m = h('div', { class: 'mock', id: 'mock-' + id }); fn(m); scaler.append(m); mocks[id] = m;
  }
  const tabs = document.getElementById('tabs');
  const pick = (id) => {
    for (const [k, m] of Object.entries(mocks)) m.classList.toggle('on', k === id);
    for (const b of tabs.children) b.setAttribute('aria-selected', String(b.dataset.id === id));
    const [title, items] = NOTES[id];
    notes.innerHTML = `<h2>${title}</h2><ul>${items.map((i) => `<li>${i}</li>`).join('')}</ul><p class="try">Try: drag the drawings, the dotted numbers (up / down), the words. Tab and arrows reach every control. Space plays and pauses.</p>`;
    location.hash = id; fit();
  };
  for (const id of Object.keys(mocks)) {
    const b = h('button', { role: 'tab', 'data-id': id }, NOTES[id][0]);
    b.onclick = () => pick(id); tabs.append(b);
  }
  const fit = () => {
    const on = document.querySelector('.mock.on');
    if (on && on.id === 'mock-P') { scaler.style.transform = ''; stage.style.height = ''; return; }
    const s = Math.min(1, (window.innerWidth - 48) / 1220);
    scaler.style.transform = `scale(${s})`; stage.style.height = 704 * s + 16 + 'px';
  };
  window.addEventListener('resize', fit);
  document.addEventListener('keydown', (e) => {
    if (e.key === ' ' && !['INPUT', 'SELECT', 'BUTTON'].includes(document.activeElement.tagName) && document.activeElement.getAttribute('role') !== 'slider') {
      S.playing = !S.playing; change('playing'); e.preventDefault();
    }
  });
  spawn(); change('init');
  pick(['A', 'B', 'C', 'P'].includes(location.hash.slice(1)) ? location.hash.slice(1) : 'A');
  let last = performance.now();
  const frame = (now) => {
    const dt = Math.min(0.05, (now - last) / 1000); last = now;
    if (S.playing) step(dt);
    for (const p of PAPERS) if (p.visible()) p.draw(now);
    for (const d of DRAWS) if (d.div.offsetParent) { const s = d.render(d.w, d.h, now); if (s !== d.last) { d.last = s; d.svg.innerHTML = s; } }
    requestAnimationFrame(frame);
  };
  requestAnimationFrame(frame);
}
main();
