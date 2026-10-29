// The ink buffer of the Cuicui raked-ink pages (cuicui-instruments2/website/sand.js), cut down for
// Bounce's style studies (B5.1). It is the renderer B5.2 would port to JUCE (D34 (a)):
//  - one 16-bit count per device pixel, "how much ink lies here". A grain that moves lifts itself
//    where it was and stamps itself where it lands, in whole numbers, so the two cancel exactly;
//  - more than full is a pile, drawn darker (or brighter, on dark paper) by a lookup table;
//  - only the 64 x 64 tiles that changed go to the screen.
'use strict';
const INK = (() => {
const TILE_BITS = 6, TILE = 1 << TILE_BITS, FULL = 255, LEN = FULL * 14;

// Two papers for D33. White is the house style (ink #18211b on white, accent #4c6b3c);
// dark is the same grains in light ink, for dark DAWs.
const PAPERS = {
  white: { ink: [0x18, 0x21, 0x1b], pile: [0x02, 0x05, 0x03], pileFrom: 2.2, pileSpan: 6 },
  dark:  { ink: [0xb9, 0xb3, 0x9f], pile: [0xff, 0xfc, 0xee], pileFrom: 1.6, pileSpan: 6 },
};

function lut(p) {
  const L = new Uint32Array(LEN);
  for (let d = 0; d < LEN; d++) {
    const a = Math.min(255, d), m = Math.max(0, Math.min(1, (d / FULL - p.pileFrom) / p.pileSpan));
    const c = (i) => Math.round(p.ink[i] + (p.pile[i] - p.ink[i]) * m);
    L[d] = (a << 24 | c(2) << 16 | c(1) << 8 | c(0)) >>> 0; // ImageData is RGBA in memory
  }
  return L;
}
const LUTS = { white: lut(PAPERS.white), dark: lut(PAPERS.dark) };

class Ink {
  // w, h in CSS px; the buffer is at the screen's density
  constructor(canvas, w, h) {
    this.cv = canvas; this.g = canvas.getContext('2d');
    const k = window.devicePixelRatio || 1;
    this.w = w; this.h = h; this.k = k;
    this.pw = Math.round(w * k); this.ph = Math.round(h * k);
    canvas.width = this.pw; canvas.height = this.ph;
    canvas.style.width = w + 'px'; canvas.style.height = h + 'px';
    this.tw = Math.ceil(this.pw / TILE); this.th = Math.ceil(this.ph / TILE);
    this.ink = new Uint16Array(this.pw * this.ph);
    this.dirty = new Uint8Array(this.tw * this.th); this.tiles = new Int32Array(this.tw * this.th); this.nTiles = 0;
    this.img = new ImageData(TILE, TILE); this.px = new Uint32Array(this.img.data.buffer);
    this.stamps = 0; // per frame, for #stats
    this.setPaper('white');
  }
  setPaper(name) { this.lut = LUTS[name]; this.all(); }
  all() { for (let t = 0; t < this.dirty.length; t++) if (!this.dirty[t]) { this.dirty[t] = 1; this.tiles[this.nTiles++] = t; } }

  // add (sign 1) or lift (sign -1) one square grain centred on x, y (CSS px), side s, at a share w
  // of full ink. The same call with the opposite sign undoes it exactly.
  stamp(x, y, s, sign, w = 1) {
    const k = this.k, h = s * 0.5, x0 = (x - h) * k, x1 = (x + h) * k, y0 = (y - h) * k, y1 = (y + h) * k;
    const pw = this.pw, ph = this.ph;
    if (!(x1 > 0 && y1 > 0 && x0 < pw && y0 < ph)) return; // also refuses NaN
    this.stamps++;
    const { ink, tw, dirty } = this, F = 255 * w;
    const a = Math.floor(x0), b = Math.floor(x1), c = Math.floor(y0), d = Math.floor(y1);
    const left = (a === b ? x1 - x0 : a + 1 - x0) * F, right = (x1 - b) * F;
    const ca = Math.max(0, c), da = Math.min(ph - 1, d);
    for (let py = ca; py <= da; py++) {
      const row = py * pw, wy = c === d ? y1 - y0 : py === c ? c + 1 - y0 : py === d ? y1 - d : 1;
      if (a >= 0) ink[row + a] += sign * (left * wy + 0.5 | 0);
      if (a === b) continue;
      const mid = wy * F + 0.5 | 0;
      for (let px = Math.max(a + 1, 0), pe = Math.min(b, pw); px < pe; px++) ink[row + px] += sign * mid;
      if (b < pw) ink[row + b] += sign * (right * wy + 0.5 | 0);
    }
    const tx0 = Math.max(0, a) >> TILE_BITS, tx1 = Math.min(pw - 1, b) >> TILE_BITS;
    for (let ty = ca >> TILE_BITS; ty <= da >> TILE_BITS; ty++) for (let tx = tx0; tx <= tx1; tx++) {
      const t = ty * tw + tx; if (!dirty[t]) { dirty[t] = 1; this.tiles[this.nTiles++] = t; }
    }
  }

  flush() {
    const { ink, pw, ph, tw, g, px, img } = this, L = this.lut, LAST = LEN - 1;
    const n = this.nTiles;
    for (let k = 0; k < n; k++) {
      const t = this.tiles[k], x0 = t % tw * TILE, y0 = (t / tw | 0) * TILE, xe = Math.min(TILE, pw - x0), ye = Math.min(TILE, ph - y0);
      this.dirty[t] = 0;
      for (let r = 0; r < ye; r++) for (let c = 0, o = (y0 + r) * pw + x0, p = r * TILE; c < xe; c++) { const d = ink[o + c]; px[p + c] = L[d > LAST ? LAST : d]; }
      g.putImageData(img, x0, y0, 0, 0, xe, ye);
    }
    this.nTiles = 0;
    return n;
  }
}
return { Ink, PAPERS };
})();
