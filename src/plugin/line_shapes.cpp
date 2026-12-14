// SPDX-License-Identifier: GPL-3.0-only
#include "line_shapes.hpp"

#include "line_edit.hpp"
#include "pitch_map.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <vector>

namespace bounce::plugin {

namespace curve = bounce::core::curve;
using curve::BezierKind;
using curve::CompiledBezierSegment;
using curve::CompiledPiecewiseBezier;
using curve::Vec2;

std::string_view line_shape_name(LineShape s) {
  switch (s) {
  case LineShape::Bowl:
    return "Bowl";
  case LineShape::Parabola:
    return "Parabola";
  case LineShape::Ramp:
    return "Ramp";
  case LineShape::Hump:
    return "Hump";
  case LineShape::Box:
    return "Box";
  case LineShape::Steps:
    return "Steps";
  case LineShape::StepsInTime:
    return "Steps in time";
  }
  return "Shape";
}

void line_heights_at(const CompiledPiecewiseBezier& line, double x, std::vector<double>& out) {
  out.clear();
  for (const auto& seg : line.segments) {
    if (seg.kind != BezierKind::Quadratic) {
      continue;
    }
    const double x0 = seg.control[0].x - x;
    const double x1 = seg.control[1].x - x;
    const double x2 = seg.control[2].x - x;
    // x(s) − x = (x0 − 2·x1 + x2)·s² + 2·(x1 − x0)·s + x0
    const double qa = x0 - 2.0 * x1 + x2;
    const double qb = 2.0 * (x1 - x0);
    const double qc = x0;
    double roots[2];
    int nr = 0;
    if (std::fabs(qa) < 1e-14) {
      if (qb != 0.0) {
        roots[nr++] = -qc / qb;
      }
    } else {
      const double disc = qb * qb - 4.0 * qa * qc;
      if (disc >= 0.0) {
        const double r = std::sqrt(disc);
        roots[nr++] = (-qb - r) / (2.0 * qa);
        roots[nr++] = (-qb + r) / (2.0 * qa);
      }
    }
    for (int i = 0; i < nr; ++i) {
      const double s = roots[i];
      if (s >= 0.0 && s <= 1.0) {
        out.push_back(curve::eval(seg, s).y);
      }
    }
  }
}

namespace {

CompiledBezierSegment quad(Vec2 a, Vec2 c, Vec2 b) {
  CompiledBezierSegment s{};
  s.kind = BezierKind::Quadratic;
  s.control[0] = a;
  s.control[1] = c;
  s.control[2] = b;
  return s;
}

// A straight piece: its control halfway, so a flat (upright) piece is exactly flat (upright).
// B7.12: the same middle a deleted handle goes to (line_edit.hpp).
CompiledBezierSegment straight(Vec2 a, Vec2 b) { return quad(a, chord_middle(a, b), b); }

void polyline(const std::vector<Vec2>& pts, std::vector<CompiledBezierSegment>& out) {
  for (std::size_t i = 1; i < pts.size(); ++i) {
    out.push_back(straight(pts[i - 1], pts[i]));
  }
}

// The right half's points (x > 0, outward), mirrored to the left and joined: a symmetric
// polyline whose first right point is joined to its mirror by the centre's piece.
std::vector<Vec2> mirrored(const std::vector<Vec2>& right) {
  std::vector<Vec2> all;
  all.reserve(2 * right.size());
  for (auto it = right.rbegin(); it != right.rend(); ++it) {
    all.push_back({-it->x, it->y});
  }
  all.insert(all.end(), right.begin(), right.end());
  return all;
}

// What the shapes are fitted around.
struct Room {
  double reach = 0.0; // the balls' furthest |x|
  double low = 7.0;   // the lowest ball
  double high = 7.0;  // the highest ball
  double rim = 9.0;   // where the rims end
  double floor = 0.5; // the line's lowest level
};

Room room_of(const LiveSetup& s) {
  Room r{};
  double ke = 0.0;
  const double g = std::isfinite(s.gravity) && s.gravity > 0.1 ? s.gravity : 11.0;
  if (s.balls.empty()) {
    r.reach = std::max(std::fabs(s.line_p0.x), std::fabs(s.line_p1.x));
    r.low = std::min(s.line_p0.y, s.line_p1.y);
    r.high = std::max(s.line_p0.y, s.line_p1.y);
  } else {
    r.low = r.high = s.balls.front().init.y0;
    for (const auto& b : s.balls) {
      r.reach = std::max(r.reach, std::fabs(b.init.x0));
      r.low = std::min(r.low, b.init.y0);
      r.high = std::max(r.high, b.init.y0);
      ke = std::max(ke, (b.init.vx * b.init.vx + b.init.vy * b.init.vy) / (2.0 * g));
    }
  }
  if (!std::isfinite(r.reach) || !std::isfinite(r.low) || !std::isfinite(r.high)) {
    r = Room{};
    r.reach = 5.0;
  }
  r.floor = std::min(0.5, r.low - 2.0);
  r.rim = r.high + kShapeRimRise + std::min(ke, 20.0);
  return r;
}

// The zones across: edge(k) is the k-th zone edge from the centre, exactly where the audio
// thread changes note (zone_lower_bound), the field's edge at k = n, and k·W/n past it.
struct Zones {
  double half_width = 6.0;
  int n = 1;
  double edge(int k) const {
    if (k <= 0) {
      return 0.0;
    }
    if (k < n) {
      return zone_lower_bound(half_width, n, k);
    }
    if (k == n) {
      return half_width;
    }
    return static_cast<double>(k) * half_width / static_cast<double>(n);
  }
};

// The step edges E_1 … E_{N−1} (E_0 = 0, E_N = X = edge(m)): on zone edges, evenly, when
// there are at least as many zones as steps; else evenly in between.
std::vector<double> step_edges(const Zones& z, int m, int steps, bool whole_zones_each) {
  std::vector<double> e(static_cast<std::size_t>(steps) + 1);
  const double X = z.edge(m);
  for (int i = 0; i <= steps; ++i) {
    double x = 0.0;
    if (i == steps) {
      x = X;
    } else if (m >= steps) {
      // Steps: as even as whole zones allow. Steps in time: k whole zones each, the last
      // step reaching the wall.
      const int k = whole_zones_each ? std::max(1, m / steps)
                                     : static_cast<int>(std::lround(static_cast<double>(i) * m / steps));
      x = z.edge(whole_zones_each ? i * k : k);
    } else {
      x = static_cast<double>(i) * X / steps;
    }
    e[static_cast<std::size_t>(i)] = x;
  }
  return e;
}

// Terraces: floors[i] the height of step i (|x| in [E_i, E_{i+1}]), upright risers on the
// edges, an upright wall at ±X up to the rim. Upright, because a sloping riser loses balls
// today: 10 min, 100 balls, 4 and 8 steps: risers 0.06, 0.15, 0.3 wide lost 1–15 balls at the
// corner atop a riser, upright ones none (B7.5, L-80; B1.6).
void terraces(const std::vector<double>& e, const std::vector<double>& floors, double rim,
              std::vector<CompiledBezierSegment>& out) {
  const std::size_t n = floors.size();
  std::vector<Vec2> right;
  for (std::size_t i = 0; i < n; ++i) {
    if (i > 0) {
      right.push_back({e[i], floors[i]});
    }
    right.push_back({e[i + 1], floors[i]});
  }
  right.push_back({e[n], rim});
  polyline(mirrored(right), out);
}

// The ball line's height over the centre (as tempo_lock_reference reads it).
double centre_height(const LiveSetup& s) {
  const Vec2 a = s.line_p0;
  const Vec2 b = s.line_p1;
  if (a.x == b.x) {
    return 0.5 * (a.y + b.y);
  }
  const double u = (0.0 - a.x) / (b.x - a.x);
  return (1.0 - u) * a.y + u * b.y;
}

// The Parabola's focal length: the ball line's drop at the centre, `focus` down to the floor, and
// longer when a ball off the centre would not clear the curve, y = focus − f + x² / (4 f).
double focal_length(const LiveSetup& s, const Room& r, double focus) {
  double f = std::max(2.0, focus - r.floor);
  for (const auto& b : s.balls) {
    // focus − f + x² / (4 f) = the ball's height − the clearance
    const double d = focus - b.init.y0 + kShapeClearance;
    f = std::max(f, 0.5 * (d + std::hypot(d, b.init.x0)) + 1e-9);
  }
  return f;
}

// Builds the shape over the half width X. Steps in time's ball line is set in `s`.
void build(LiveSetup& s, LineShape shape, int steps, const Room& r, const Zones& z, int m,
           std::vector<CompiledBezierSegment>& out) {
  out.clear();
  const double X = z.edge(m);
  const double fl = r.floor;
  const double under = r.low - kShapeClearance; // the highest the line may come under a ball
  switch (shape) {
  case LineShape::Bowl:
    out.push_back(quad({-X, r.rim}, {-0.5 * X, fl}, {0.0, fl}));
    out.push_back(quad({0.0, fl}, {0.5 * X, fl}, {X, r.rim}));
    break;
  case LineShape::Parabola: {
    double focus = centre_height(s);
    if (!std::isfinite(focus)) {
      focus = r.low;
    }
    const double f = focal_length(s, r, focus);
    const double foot = focus - f;
    const double edge = foot + X * X / (4.0 * f);
    if (edge < r.rim) {
      out.push_back(straight({-X, r.rim}, {-X, edge}));
    }
    out.push_back(quad({-X, edge}, {-0.5 * X, foot}, {0.0, foot}));
    out.push_back(quad({0.0, foot}, {0.5 * X, foot}, {X, edge}));
    if (edge < r.rim) {
      out.push_back(straight({X, edge}, {X, r.rim}));
    }
    break;
  }
  case LineShape::Ramp: {
    const double hi = fl + 0.8 * (under - fl);
    const double d = 0.3 * X;
    out.push_back(straight({-X, r.rim}, {-X, hi}));
    out.push_back(straight({-X, hi}, {X - d, fl}));
    out.push_back(quad({X - d, fl}, {X, fl}, {X, r.rim}));
    break;
  }
  case LineShape::Hump: {
    // Pointed: both halves curve upward (L-75: no domes), and low: a ball still passes
    // through near a pointed tip today, the more often the steeper it is (10 min, 100 balls:
    // the peak at 0.3 of the drop lost 4, at 0.5 lost 59, at 0.1–0.15 none at gravity 4, 11
    // and 25; L-80, B1.6).
    const double peak = fl + 0.15 * (under - fl);
    const double cy = fl - (peak - fl);
    out.push_back(quad({-X, r.rim}, {-0.57 * X, cy}, {0.0, peak}));
    out.push_back(quad({0.0, peak}, {0.57 * X, cy}, {X, r.rim}));
    break;
  }
  case LineShape::Box:
    out.push_back(straight({-X, r.rim}, {-X, fl}));
    out.push_back(straight({-X, fl}, {X, fl}));
    out.push_back(straight({X, fl}, {X, r.rim}));
    break;
  case LineShape::Steps: {
    const auto e = step_edges(z, m, steps, false);
    std::vector<double> floors(static_cast<std::size_t>(steps));
    const double rise = (under - fl) / steps;
    for (int i = 0; i < steps; ++i) {
      floors[static_cast<std::size_t>(i)] = fl + i * rise;
    }
    terraces(e, floors, r.rim, out);
    break;
  }
  case LineShape::StepsInTime: {
    const auto e = step_edges(z, m, steps, true);
    // The ball line, level over the centre, one ball over the middle of each step's first
    // E_1 (the steps are E_1 wide but the last, which reaches the wall).
    const double top = r.low; // set level by apply_line_shape before the room was measured
    const double H = top - fl;
    std::vector<double> floors(static_cast<std::size_t>(steps));
    for (int i = 0; i < steps; ++i) {
      const double k = steps_in_time_ratio(i);
      floors[static_cast<std::size_t>(i)] = top - H / (k * k);
    }
    terraces(e, floors, r.rim, out);
    const double w = e[1];
    s.line_p0 = {0.5 * w, top};
    s.line_p1 = {0.5 * w + (steps - 1) * w, top};
    s.line_count = steps;
    regenerate_line_balls(s);
    break;
  }
  }
}

// Every ball above the line at its x by `clear` (and a line under it); for Steps in time,
// each ball over a flat stretch (its step, not a riser).
bool balls_clear(const LiveSetup& s, double clear, bool on_flat) {
  std::vector<double> hs, hl, hr;
  for (const auto& b : s.balls) {
    line_heights_at(s.curve, b.init.x0, hs);
    if (hs.empty()) {
      return false;
    }
    for (const double y : hs) {
      if (!(y <= b.init.y0 - clear)) {
        return false;
      }
    }
    if (on_flat) {
      line_heights_at(s.curve, b.init.x0 - 0.02, hl);
      line_heights_at(s.curve, b.init.x0 + 0.02, hr);
      // (The piece's evaluation rounds; a riser beside it would differ by far more.)
      if (hl.size() != 1 || hr.size() != 1 || hs.size() != 1 ||
          std::fabs(hl[0] - hs[0]) > 1e-9 || std::fabs(hr[0] - hs[0]) > 1e-9) {
        return false;
      }
    }
  }
  return true;
}

} // namespace

ShapeResult apply_line_shape(LiveSetup& setup, LineShape shape, int steps) {
  steps = std::clamp(steps, kMinShapeSteps, kMaxShapeSteps);
  LiveSetup s = setup;
  if (shape == LineShape::StepsInTime) {
    // Level the ball line first, so the room is measured at its new height.
    double top = centre_height(s);
    if (!std::isfinite(top)) {
      top = 7.0;
    }
    top = std::clamp(top, 1.5, 7.75);
    s.line_p0 = {0.0, top};
    s.line_p1 = {0.0, top};
    s.extra_lines.clear();
    s.spare_singles.clear();
    s.balls.clear(); // placed by build()
  }
  Room r = room_of(s);
  if (shape == LineShape::StepsInTime) {
    r.reach = 0.0; // the balls are placed on the steps, wherever they fall
  }
  Zones z{};
  z.n = std::max(1, zone_count(s.pitch));
  const double need = r.reach + 0.6;
  const bool fit = s.pitch.field_fit;
  z.half_width = std::isfinite(s.pitch.field_half_width) && s.pitch.field_half_width > 0.0
                     ? s.pitch.field_half_width
                     : kDefaultFieldHalfWidth;
  int m = z.n;
  if (fit) {
    z.half_width = std::max(z.half_width, need); // the line reaches the field's edge, ±W
  } else {
    while (z.edge(m) < need) {
      ++m;
    }
  }
  const bool timed = shape == LineShape::StepsInTime;
  for (int attempt = 0; attempt < 40; ++attempt) {
    LiveSetup t = s;
    build(t, shape, steps, r, z, m, t.curve.segments);
    const double clear = timed ? 1e-3 : kShapeClearance;
    if (line_valid(t.curve) && balls_clear(t, clear, timed)) {
      recompute_domain(t);
      fit_zones(t);
      setup = std::move(t);
      return ShapeResult::Done;
    }
    // Wider, so the rims rise beyond the balls.
    if (fit) {
      z.half_width *= 1.1;
    } else {
      m += std::max(1, m / 10);
    }
  }
  return ShapeResult::NoRoom;
}

} // namespace bounce::plugin
