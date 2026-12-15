// SPDX-License-Identifier: GPL-3.0-only
// B7.8: proportion helpers (see proportion_snap.hpp). D58.
#include "proportion_snap.hpp"

#include "line_edit.hpp"
#include "pitch_map.hpp"

#include <cmath>
#include <cstddef>

namespace bounce::plugin {

namespace {

using bounce::core::curve::Vec2;

double coord(Vec2 p, int axis) { return axis == 0 ? p.x : p.y; }

// Among targets, the nearest within reach wins; at the same distance the lower rank (the
// simpler: ½ before 1 : 1 with a neighbour before ⅓, ⅔).
struct Picker {
  double asked = 0.0;
  double reach = 0.0; // world units
  double lo = 0.0;    // the drag's room on this axis
  double hi = 0.0;
  ProportionSnap best{};
  int best_rank = 0;

  void consider(ProportionSnap c, int rank) {
    if (!std::isfinite(c.value) || !(c.value >= lo && c.value <= hi)) {
      return;
    }
    c.distance = std::fabs(c.value - asked);
    if (!(c.distance <= reach)) {
      return;
    }
    if (best.found()) {
      const double d = c.distance - best.distance;
      if (d > 1e-12 || (std::fabs(d) <= 1e-12 && rank >= best_rank)) {
        return;
      }
    }
    best = c;
    best_rank = rank;
  }
};

// A joint between its two neighbours A (before) and B (after): its pieces r : 1 − r along the
// line, said left to right.
void pieces(Picker& pick, int axis, Vec2 a, Vec2 b, double px, double room_px) {
  const double a0 = coord(a, axis);
  const double b0 = coord(b, axis);
  const double span = b0 - a0;
  const double span_px = std::fabs(span) * px;
  const bool before_is_left = a.x <= b.x;
  struct Share {
    int k;      // the point at a0 + span · k / d
    int d;
    int before; // the two pieces' shares, before : after
    int after;
    int rank;
  };
  static constexpr Share kShares[] = {{1, 2, 1, 1, 0}, {1, 3, 1, 2, 2}, {2, 3, 2, 1, 2}};
  for (const auto& s : kShares) {
    // The ticks (the ends, ½, and with thirds ⅓ and ⅔) at least room_px apart: span / 2 for
    // ½ alone, span / 6 (⅓ to ½) with thirds.
    if (span_px < (s.d == 2 ? 2.0 : 6.0) * room_px) {
      continue;
    }
    ProportionSnap c;
    c.kind = ProportionKind::Pieces;
    c.axis = axis;
    c.value = s.d == 2 ? a0 + 0.5 * span : a0 + (span * s.k) / 3.0;
    if (before_is_left) {
      c.first = {a0, c.value};
      c.second = {c.value, b0};
      c.a = s.before;
      c.b = s.after;
    } else {
      c.first = {b0, c.value};
      c.second = {c.value, a0};
      c.a = s.after;
      c.b = s.before;
    }
    pick.consider(c, s.rank);
  }
}

// Point p's piece before (or after) it as wide or as tall as the piece next to that one, or,
// past one piece too narrow to compare with (an upright riser across, a flat tread up), the
// one beyond: "the step before".
void repeat(Picker& pick, int axis, const bounce::core::curve::CompiledPiecewiseBezier& line,
            int p, bool before, double px, double room_px) {
  const int count = line_point_count(line);
  const int dir = before ? -1 : 1;
  const int near = p + dir;     // the moved piece's other end
  if (near < 0 || near >= count) {
    return;
  }
  const double fixed = coord(line_point(line, near), axis);
  for (int skip = 0; skip <= 1; ++skip) {
    const int i0 = near + dir * skip;       // the compared piece: from i0 to i1, away from p
    const int i1 = near + dir * (skip + 1);
    if (i1 < 0 || i1 >= count) {
      return;
    }
    const double from = coord(line_point(line, i0), axis);
    const double to = coord(line_point(line, i1), axis);
    const double len = to - from; // away from p
    if (std::fabs(len) * px < room_px) {
      continue; // too narrow to compare with: look one piece further
    }
    ProportionSnap c;
    c.kind = ProportionKind::Repeat;
    c.axis = axis;
    c.value = fixed - len; // the moved piece repeats it, towards p
    c.first = before ? AxisSpan{to, from} : AxisSpan{from, to};
    c.second = before ? AxisSpan{fixed, c.value} : AxisSpan{c.value, fixed};
    c.before = before;
    c.step = skip == 1;
    pick.consider(c, 1);
    return;
  }
}

// The middle of the note zone x lies in (not the centre's zone: the centre snap has it).
void zone_middle(Picker& pick, const LiveSetup& start, int p, double x, double px,
                 double room_px) {
  const auto& m = start.pitch;
  if (m.source != PitchSource::Position) {
    return;
  }
  const double w = m.field_half_width;
  const int n = zone_count(m);
  const int z = zone_of_x(x, w, n);
  if (z <= 0 || !(std::isfinite(w) && w > 0.0)) {
    return;
  }
  const double lo = zone_lower_bound(w, n, z);
  const double hi = z + 1 < n ? zone_lower_bound(w, n, z + 1) : w;
  if (!(hi > lo) || (hi - lo) * px < 2.0 * room_px) {
    return;
  }
  const double mid = 0.5 * (lo + hi);
  ProportionSnap c;
  c.kind = ProportionKind::ZoneMiddle;
  c.axis = 0;
  c.note = zone_pitch(m, z);
  if (x < 0.0) {
    c.value = -mid;
    c.first = {-hi, -mid};
    c.second = {-mid, -lo};
  } else {
    c.value = mid;
    c.first = {lo, mid};
    c.second = {mid, hi};
  }
  if (m.field_fit) {
    // With Fit the zones follow the line's reach: a point that moves the reach moves the
    // zone under it, and its middle would be another place.
    LiveSetup moved = start;
    auto& segs = moved.curve.segments;
    if (p > 0) {
      segs[static_cast<std::size_t>(p - 1)].control[2].x = c.value;
    }
    if (p < static_cast<int>(segs.size())) {
      segs[static_cast<std::size_t>(p)].control[0].x = c.value;
    }
    fit_zones(moved);
    if (moved.pitch.field_half_width != w) {
      return;
    }
  }
  pick.consider(c, 0);
}

} // namespace

Proportions find_proportions(const LiveSetup& start, ProportionDrag drag, double x, double y,
                             const ProportionView& view, const PaperWorld& room) {
  Proportions out;
  const auto& line = start.curve;
  const int count = line_point_count(line);
  const int pieces_n = static_cast<int>(line.segments.size());
  if (!(view.px_per_x > 0.0) || !(view.px_per_y > 0.0)) {
    return out;
  }
  Picker px_pick{x, view.catch_px / view.px_per_x, room.x_min, room.x_max};
  Picker py_pick{y, view.catch_px / view.px_per_y, room.y_min, room.y_max};
  if (drag.point >= 0 && drag.point < count) {
    const int p = drag.point;
    if (p > 0 && p < count - 1) {
      const auto a = line_point(line, p - 1);
      const auto b = line_point(line, p + 1);
      pieces(px_pick, 0, a, b, view.px_per_x, view.room_px);
      pieces(py_pick, 1, a, b, view.px_per_y, view.room_px);
    }
    for (const bool before : {true, false}) {
      repeat(px_pick, 0, line, p, before, view.px_per_x, view.room_px);
      repeat(py_pick, 1, line, p, before, view.px_per_y, view.room_px);
    }
    zone_middle(px_pick, start, p, x, view.px_per_x, view.room_px);
  } else if (drag.middle >= 0 && drag.middle < pieces_n) {
    const auto& seg = line.segments[static_cast<std::size_t>(drag.middle)];
    const double c0 = seg.control[0].x;
    const double c2 = seg.control[2].x;
    if (std::fabs(c2 - c0) * view.px_per_x >= 2.0 * view.room_px) {
      ProportionSnap c;
      c.kind = ProportionKind::PieceMiddle;
      c.axis = 0;
      c.value = 0.5 * (c0 + c2);
      const double l = std::fmin(c0, c2);
      const double r = std::fmax(c0, c2);
      c.first = {l, c.value};
      c.second = {c.value, r};
      px_pick.consider(c, 0);
    }
  }
  out.x = px_pick.best;
  out.y = py_pick.best;
  return out;
}

ProportionSnap find_height_share(double floor, double other, double y, const ProportionView& view,
                                 double y_min, double y_max) {
  const double h = other - floor; // the other ball's height over the line
  const double h_px = h * view.px_per_y;
  if (!(std::isfinite(h) && h > 0.0 && view.px_per_y > 0.0)) {
    return {};
  }
  Picker pick{y, view.catch_px / view.px_per_y, y_min, y_max};
  struct Share {
    int k; // the moved ball at k / d of the other's height
    int d;
    double room; // the other's height on screen, in room_px, for its ticks to lie apart
    int rank;
  };
  // Under: ½ alone needs h / 2 between ticks; with thirds ⅓ to ½ is h / 6; with quarters ¼ to
  // ⅓ is h / 12. Over: 2 h and 3 h lie h from their neighbours; 3/2 h lies h / 2 from them.
  static constexpr Share kShares[] = {{1, 2, 2.0, 0},  {1, 3, 6.0, 1},  {2, 3, 6.0, 1},
                                      {1, 4, 12.0, 2}, {3, 4, 12.0, 2}, {2, 1, 1.0, 0},
                                      {3, 1, 1.0, 1},  {3, 2, 2.0, 1}};
  for (const auto& s : kShares) {
    if (h_px < s.room * view.room_px) {
      continue;
    }
    ProportionSnap c;
    c.kind = ProportionKind::Height;
    c.axis = 1;
    c.value = floor + (h * s.k) / s.d;
    c.higher = s.k > s.d;
    if (c.higher) {
      c.first = {floor, other}; // the other's height : what this one rises past it
      c.second = {other, c.value};
      c.a = s.d;
      c.b = s.k - s.d;
    } else {
      c.first = {floor, c.value}; // this one's height : what the other rises past it
      c.second = {c.value, other};
      c.a = s.k;
      c.b = s.d - s.k;
    }
    pick.consider(c, s.rank);
  }
  return pick.best;
}

std::string proportion_label(const ProportionSnap& s) {
  const std::string dim = s.axis == 0 ? "wide" : "tall";
  switch (s.kind) {
  case ProportionKind::Pieces:
    return "its pieces " + std::to_string(s.a) + " : " + std::to_string(s.b) + " " + dim;
  case ProportionKind::Repeat:
    return "as " + dim + " as the " + (s.step ? "step " : "piece ") +
           (s.before ? "before" : "after");
  case ProportionKind::ZoneMiddle:
    return std::string("middle of ") + note_name(s.note).c_str();
  case ProportionKind::PieceMiddle:
    return "centred on its piece";
  case ProportionKind::Height: {
    if (!s.higher) {
      return std::to_string(s.a) + "/" + std::to_string(s.a + s.b) +
             " as high as the ball above";
    }
    const int k = s.a + s.b; // this ball at k / a of the other's height
    if (k == 2 * s.a) {
      return "twice as high as the ball below";
    }
    if (k % s.a == 0) {
      return std::to_string(k / s.a) + " times as high as the ball below";
    }
    return std::to_string(k) + "/" + std::to_string(s.a) + " as high as the ball below";
  }
  case ProportionKind::None:
    break;
  }
  return {};
}

double proportion_ratio(const ProportionSnap& s) {
  return std::fabs(s.first.to - s.first.from) / std::fabs(s.second.to - s.second.from);
}

} // namespace bounce::plugin
