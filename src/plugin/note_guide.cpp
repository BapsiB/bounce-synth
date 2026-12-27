// SPDX-License-Identifier: GPL-3.0-only
#include "note_guide.hpp"

#include <algorithm>
#include <cmath>

namespace bounce::plugin::guide {

namespace {

using bounce::core::curve::BezierKind;
using bounce::core::curve::CompiledBezierSegment;
using bounce::core::curve::CompiledPiecewiseBezier;

// Sub-intervals each segment is cut into before its crossings are bisected (a quadratic's x
// turns at most once, a cubic's twice: 16 brackets every root apart).
constexpr int kBrackets = 16;
constexpr int kBisections = 64;

// Every place segment `seg` crosses x, its lowest y into `best` (when below it).
void segment_crossings(const CompiledBezierSegment& seg, double x, bool& found, double& best) {
  const int n = seg.kind == BezierKind::Cubic ? 4 : 3;
  double lo = seg.control[0].x, hi = lo;
  for (int i = 1; i < n; ++i) {
    lo = std::min(lo, seg.control[static_cast<std::size_t>(i)].x);
    hi = std::max(hi, seg.control[static_cast<std::size_t>(i)].x);
  }
  if (!(x >= lo && x <= hi)) {
    return; // the hull misses x
  }
  const auto take = [&](double y) {
    if (std::isfinite(y) && (!found || y < best)) {
      best = y;
      found = true;
    }
  };
  double s0 = 0.0;
  auto p0 = bounce::core::curve::eval(seg, s0);
  double f0 = p0.x - x;
  if (f0 == 0.0) {
    take(p0.y);
  }
  for (int i = 1; i <= kBrackets; ++i) {
    const double s1 = static_cast<double>(i) / kBrackets;
    const auto p1 = bounce::core::curve::eval(seg, s1);
    const double f1 = p1.x - x;
    if (f1 == 0.0) {
      take(p1.y);
    } else if (f0 != 0.0 && (f0 < 0.0) != (f1 < 0.0)) {
      double a = s0, b = s1, fa = f0;
      for (int k = 0; k < kBisections; ++k) {
        const double m = 0.5 * (a + b);
        const double fm = bounce::core::curve::eval(seg, m).x - x;
        if (fm == 0.0) {
          a = b = m;
          break;
        }
        if ((fm < 0.0) == (fa < 0.0)) {
          a = m;
          fa = fm;
        } else {
          b = m;
        }
      }
      take(bounce::core::curve::eval(seg, 0.5 * (a + b)).y);
    }
    s0 = s1;
    f0 = f1;
  }
}

} // namespace

bool lowest_crossing(const CompiledPiecewiseBezier& line, double x, double& y) {
  bool found = false;
  double best = 0.0;
  if (std::isfinite(x)) {
    for (const auto& seg : line.segments) {
      segment_crossings(seg, x, found, best);
    }
  }
  if (found) {
    y = best;
  }
  return found;
}

void build(NoteGuide& out, Look look, const PitchMap& pitch_in, const CompiledPiecewiseBezier& line,
           const ink::View& view) {
  out.keys.clear();
  out.lines.clear();
  const PitchMap m = sanitized(pitch_in);
  if (m.source != PitchSource::Position || look == Look::Off || !(view.width > 0.0) ||
      !(view.height > 0.0)) {
    out.look = Look::Off;
    out.zones = 0;
    out.band_top = view.height;
    out.band_h = 0.0;
    return;
  }
  out.look = look;
  const int n = zone_count(m);
  const int k = notes_per_octave(scale_mask(m));
  const double w = m.field_half_width;
  out.zones = n;
  out.per_octave = k;
  out.band_h = kKeysBand;
  out.band_top = view.height - 1.0 - out.band_h;

  const auto lower = [&](int z) { return zone_lower_bound(w, n, z); };
  // The top zone sounds on past the field's edge; its key ends one zone's width past its start.
  const auto upper = [&](int z) { return z + 1 < n ? lower(z + 1) : lower(z) + w / n; };

  const auto add_line = [&](int edge, double x, double foot_x, int lit_a, int lit_b,
                            bool octave) {
    Line l;
    l.edge = edge;
    l.lit_a = lit_a;
    l.lit_b = lit_b;
    l.octave = octave;
    l.x = x;
    l.foot_x = foot_x;
    l.foot_y = out.band_top;
    l.top_x = view.sx(x);
    l.meets = lowest_crossing(line, x, l.y);
    l.top_y = l.meets ? view.sy(l.y) + kTopGap : l.foot_y;
    out.lines.push_back(l);
  };

  for (int z = 0; z < n; ++z) {
    const double lo = lower(z);
    const double hi = upper(z);
    Key key;
    key.note = zone_pitch(m, z);
    key.zone = z;
    key.black = is_black(key.note);
    key.root = z % k == 0;
    key.manual = zone_note_set(m, z);
    if (z == 0) {
      key.side = 0;
      key.x0 = view.sx(-hi);
      key.x1 = view.sx(hi);
      out.keys.push_back(key);
      continue;
    }
    for (const int side : {-1, 1}) {
      key.side = side;
      key.x0 = view.sx(side > 0 ? lo : -hi);
      key.x1 = view.sx(side > 0 ? hi : -lo);
      out.keys.push_back(key);
    }
  }
  for (int e = 1; e < n; ++e) {
    for (const int side : {-1, 1}) {
      const double x = side * lower(e);
      add_line(e, x, view.sx(x), e - 1, e, e % k == 0);
    }
  }
  // B7.11: the field's outer edge, ±W (the keyboard's end, where the editor's grips are):
  // past it the top note sounds on. With Fit, W is the line's reach, so this line meets the
  // line's outermost end.
  for (const int side : {-1, 1}) {
    const double x = side * w;
    add_line(n, x, view.sx(x), n - 1, -1, n % k == 0);
  }
}

} // namespace bounce::plugin::guide
