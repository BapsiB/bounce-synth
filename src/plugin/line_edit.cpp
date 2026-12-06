// SPDX-License-Identifier: GPL-3.0-only
#include "line_edit.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace bounce::plugin {

namespace curve = bounce::core::curve;
using curve::BezierKind;
using curve::CompiledBezierSegment;
using curve::CompiledPiecewiseBezier;
using curve::Vec2;

namespace {

// a + t·(b − a): where a and b share a coordinate, the result has it exactly, so a flat (or
// upright) piece splits into flat (upright) halves, not into ones tilted by a rounding (a ball
// dropped on a tilted step would leave it with a vx of 1e-14, off the exact vertical path).
Vec2 lerp(Vec2 a, Vec2 b, double t) { return {a.x + t * (b.x - a.x), a.y + t * (b.y - a.y)}; }

double dist(Vec2 a, Vec2 b) { return std::hypot(b.x - a.x, b.y - a.y); }

bool finite(Vec2 v) { return std::isfinite(v.x) && std::isfinite(v.y); }

bool all_quadratic(const CompiledPiecewiseBezier& line) {
  return std::all_of(line.segments.begin(), line.segments.end(), [](const auto& s) {
    return s.kind == BezierKind::Quadratic;
  });
}

// The quadratic from a0 to b2 whose middle control is fitted, by least squares, to points of
// the pieces `a` and `b` taken in turn, each given the parameter of its share of the chord
// length.
Vec2 fit_middle(const CompiledBezierSegment& a, const CompiledBezierSegment& b) {
  constexpr int kPer = 32;
  Vec2 pts[2 * kPer + 1];
  double len[2 * kPer + 1];
  pts[0] = a.control[0];
  len[0] = 0.0;
  for (int i = 1; i <= 2 * kPer; ++i) {
    const auto& seg = i <= kPer ? a : b;
    const double s = static_cast<double>(i <= kPer ? i : i - kPer) / kPer;
    pts[i] = curve::eval(seg, s);
    len[i] = len[i - 1] + dist(pts[i - 1], pts[i]);
  }
  const Vec2 p0 = a.control[0];
  const Vec2 p2 = b.control[2];
  const double total = len[2 * kPer];
  double sx = 0.0, sy = 0.0, sw = 0.0;
  for (int i = 1; i < 2 * kPer; ++i) {
    const double u = total > 0.0 ? len[i] / total : static_cast<double>(i) / (2 * kPer);
    const double w = 2.0 * u * (1.0 - u);
    const double e0 = (1.0 - u) * (1.0 - u);
    const double e2 = u * u;
    sx += w * (pts[i].x - e0 * p0.x - e2 * p2.x);
    sy += w * (pts[i].y - e0 * p0.y - e2 * p2.y);
    sw += w * w;
  }
  if (!(sw > 0.0)) {
    return lerp(p0, p2, 0.5);
  }
  const Vec2 out{sx / sw, sy / sw};
  return finite(out) ? out : lerp(p0, p2, 0.5);
}

} // namespace

LinePick nearest_on_line(const CompiledPiecewiseBezier& line, double wx, double wy, double kx,
                         double ky) {
  LinePick best{};
  double best_d2 = 0.0;
  const auto d2_at = [&](const CompiledBezierSegment& seg, double s) {
    const Vec2 p = curve::eval(seg, s);
    const double dx = (p.x - wx) * kx;
    const double dy = (p.y - wy) * ky;
    return dx * dx + dy * dy;
  };
  constexpr int kSamples = 64;
  for (std::size_t si = 0; si < line.segments.size(); ++si) {
    const auto& seg = line.segments[si];
    // The nearest sample, then a golden-section search between its neighbours.
    int k_best = 0;
    double d_best = d2_at(seg, 0.0);
    for (int k = 1; k <= kSamples; ++k) {
      const double d = d2_at(seg, static_cast<double>(k) / kSamples);
      if (d < d_best) {
        d_best = d;
        k_best = k;
      }
    }
    double lo = std::max(0.0, static_cast<double>(k_best - 1) / kSamples);
    double hi = std::min(1.0, static_cast<double>(k_best + 1) / kSamples);
    constexpr double kG = 0.6180339887498949;
    double m1 = hi - kG * (hi - lo);
    double m2 = lo + kG * (hi - lo);
    double f1 = d2_at(seg, m1);
    double f2 = d2_at(seg, m2);
    for (int i = 0; i < 60; ++i) {
      if (f1 < f2) {
        hi = m2;
        m2 = m1;
        f2 = f1;
        m1 = hi - kG * (hi - lo);
        f1 = d2_at(seg, m1);
      } else {
        lo = m1;
        m1 = m2;
        f1 = f2;
        m2 = lo + kG * (hi - lo);
        f2 = d2_at(seg, m2);
      }
    }
    double s = 0.5 * (lo + hi);
    double d = d2_at(seg, s);
    if (d_best < d) { // a sample at an end of the piece is nearer
      s = static_cast<double>(k_best) / kSamples;
      d = d_best;
    }
    if (best.segment < 0 || d < best_d2) {
      best.segment = static_cast<int>(si);
      best.t = s;
      best_d2 = d;
    }
  }
  best.distance_px = std::sqrt(best_d2);
  return best;
}

int line_point_count(const CompiledPiecewiseBezier& line) {
  return line.segments.empty() ? 0 : static_cast<int>(line.segments.size()) + 1;
}

Vec2 line_point(const CompiledPiecewiseBezier& line, int p) {
  const int n = static_cast<int>(line.segments.size());
  if (n == 0) {
    return {0.0, 0.0};
  }
  p = std::clamp(p, 0, n);
  return p < n ? line.segments[static_cast<std::size_t>(p)].control[0]
               : line.segments[static_cast<std::size_t>(n - 1)].control[2];
}

LineEditResult split_line_piece(CompiledPiecewiseBezier& line, int segment, double t) {
  const int n = static_cast<int>(line.segments.size());
  if (segment < 0 || segment >= n || !(t > 0.0 && t < 1.0)) {
    return LineEditResult::TooShort;
  }
  if (!all_quadratic(line)) {
    return LineEditResult::NotQuadratic;
  }
  if (n >= kMaxLinePieces) {
    return LineEditResult::TooManyPieces;
  }
  const CompiledBezierSegment seg = line.segments[static_cast<std::size_t>(segment)];
  const Vec2 p0 = seg.control[0];
  const Vec2 p1 = seg.control[1];
  const Vec2 p2 = seg.control[2];
  // de Casteljau: the two halves of the same curve.
  const Vec2 l1 = lerp(p0, p1, t);
  const Vec2 r1 = lerp(p1, p2, t);
  const Vec2 m = lerp(l1, r1, t);
  if (!finite(l1) || !finite(r1) || !finite(m) || dist(p0, m) < kMinPieceLength ||
      dist(m, p2) < kMinPieceLength) {
    return LineEditResult::TooShort;
  }
  const auto left = curve::compile_quadratic_bezier(p0, l1, m);
  const auto right = curve::compile_quadratic_bezier(m, r1, p2);
  line.segments[static_cast<std::size_t>(segment)] = left;
  line.segments.insert(line.segments.begin() + segment + 1, right);
  return LineEditResult::Done;
}

LineEditResult remove_line_joint(CompiledPiecewiseBezier& line, int p) {
  if (!is_line_joint(line, p)) {
    return LineEditResult::NotAJoint;
  }
  if (!all_quadratic(line)) {
    return LineEditResult::NotQuadratic;
  }
  const auto& a = line.segments[static_cast<std::size_t>(p - 1)];
  const auto& b = line.segments[static_cast<std::size_t>(p)];
  const Vec2 a0 = a.control[0];
  const Vec2 b2 = b.control[2];
  // The tangents at the outer ends: a0 + u·d0 and b2 − v·d1, met with u, v > 0.
  const Vec2 d0{a.control[1].x - a0.x, a.control[1].y - a0.y};
  const Vec2 d1{b2.x - b.control[1].x, b2.y - b.control[1].y};
  const Vec2 w{b2.x - a0.x, b2.y - a0.y};
  const double cross = d0.x * d1.y - d0.y * d1.x;
  const double n0 = std::hypot(d0.x, d0.y);
  const double n1 = std::hypot(d1.x, d1.y);
  // How far the pieces' control polygons reach: a meeting point beyond 16 times that is a
  // near-parallel pair, not a corner.
  const double reach = dist(a0, a.control[1]) + dist(a.control[1], a.control[2]) +
                       dist(b.control[0], b.control[1]) + dist(b.control[1], b2);
  Vec2 mid{};
  bool met = false;
  if (n0 > 0.0 && n1 > 0.0 && std::fabs(cross) > 1e-12 * n0 * n1) {
    const double u = (w.x * d1.y - w.y * d1.x) / cross;
    const double v = (d0.x * w.y - d0.y * w.x) / cross;
    mid = {a0.x + u * d0.x, a0.y + u * d0.y};
    met = u > 0.0 && v > 0.0 && finite(mid) && dist(a0, mid) <= 16.0 * reach &&
          dist(mid, b2) <= 16.0 * reach;
  }
  if (!met) {
    mid = fit_middle(a, b);
  }
  const auto one = curve::compile_quadratic_bezier(a0, mid, b2);
  line.segments[static_cast<std::size_t>(p - 1)] = one;
  line.segments.erase(line.segments.begin() + p);
  return LineEditResult::Done;
}

Vec2 chord_middle(Vec2 a, Vec2 b) { return {a.x + 0.5 * (b.x - a.x), a.y + 0.5 * (b.y - a.y)}; }

bool piece_straight(const CompiledBezierSegment& seg) {
  if (seg.kind != BezierKind::Quadratic) {
    return false;
  }
  const Vec2 m = chord_middle(seg.control[0], seg.control[2]);
  const double chord = dist(seg.control[0], seg.control[2]);
  return dist(seg.control[1], m) <= 1e-9 * std::max(chord, 1e-9);
}

LineEditResult straighten_line_piece(CompiledPiecewiseBezier& line, int segment) {
  if (segment < 0 || segment >= static_cast<int>(line.segments.size())) {
    return LineEditResult::NotAJoint;
  }
  auto& seg = line.segments[static_cast<std::size_t>(segment)];
  if (seg.kind != BezierKind::Quadratic) {
    return LineEditResult::NotQuadratic;
  }
  if (piece_straight(seg)) {
    return LineEditResult::Straight;
  }
  seg.control[1] = chord_middle(seg.control[0], seg.control[2]);
  return LineEditResult::Done;
}

void move_line_point(CompiledPiecewiseBezier& line, int p, Vec2 to) {
  const int n = static_cast<int>(line.segments.size());
  if (p < 0 || p > n || n == 0) {
    return;
  }
  // The pieces p − 1 (ending at p) and p (starting at p), where there are.
  const bool before = p > 0;
  const bool after = p < n;
  auto* a = before ? &line.segments[static_cast<std::size_t>(p - 1)] : nullptr;
  auto* b = after ? &line.segments[static_cast<std::size_t>(p)] : nullptr;
  const bool a_straight = a != nullptr && piece_straight(*a);
  const bool b_straight = b != nullptr && piece_straight(*b);
  if (a != nullptr) {
    a->control[2] = to;
    if (a_straight) {
      a->control[1] = chord_middle(a->control[0], a->control[2]);
    }
  }
  if (b != nullptr) {
    b->control[0] = to;
    if (b_straight) {
      b->control[1] = chord_middle(b->control[0], b->control[2]);
    }
  }
}

bool line_valid(const CompiledPiecewiseBezier& line) {
  const int n = static_cast<int>(line.segments.size());
  if (n < kMinLinePieces || n > kMaxLinePieces || !all_quadratic(line)) {
    return false;
  }
  for (int i = 0; i < n; ++i) {
    const auto& c = line.segments[static_cast<std::size_t>(i)].control;
    if (!finite(c[0]) || !finite(c[1]) || !finite(c[2])) {
      return false;
    }
    if (i > 0) {
      const auto& prev = line.segments[static_cast<std::size_t>(i - 1)].control[2];
      if (std::bit_cast<std::uint64_t>(prev.x) != std::bit_cast<std::uint64_t>(c[0].x) ||
          std::bit_cast<std::uint64_t>(prev.y) != std::bit_cast<std::uint64_t>(c[0].y)) {
        return false;
      }
    }
  }
  return true;
}

} // namespace bounce::plugin
