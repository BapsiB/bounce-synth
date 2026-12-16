// SPDX-License-Identifier: GPL-3.0-only
#include "curve_roll.hpp"

#include <algorithm>
#include <cmath>

namespace bounce::plugin {

using bounce::core::curve::Vec2;

bool is_skim(double impact_speed, double ny, double g) {
  // The hop lasts 2 v / (g ny): the normal speed against gravity's part along the normal.
  return ny > 0.0 && g > 0.0 && std::isfinite(impact_speed) &&
         2.0 * impact_speed < kSkimHopSeconds * g * ny;
}

double skim_speed(double vx_out, double normal_speed, double nx, double ny) {
  // Along the tangent (ny, −nx): vx = v_t ny + v_n nx.
  if (!(ny > 1e-6)) {
    return normal_speed; // upright: the x says nothing of the speed along the line
  }
  const double along = (vx_out - normal_speed * nx) / ny;
  return std::hypot(along, normal_speed);
}

namespace {
double distance_sq(Vec2 a, Vec2 b) {
  const double dx = a.x - b.x;
  const double dy = a.y - b.y;
  return dx * dx + dy * dy;
}
} // namespace

CurvePoint nearest_curve_point(const bounce::core::curve::CompiledPiecewiseBezier& line, Vec2 p) {
  using bounce::core::curve::deriv;
  using bounce::core::curve::eval;
  constexpr int kSamples = 64;
  CurvePoint best;
  double best_d2 = std::numeric_limits<double>::infinity();
  for (std::size_t si = 0; si < line.segments.size(); ++si) {
    const auto& seg = line.segments[si];
    // The nearest of evenly spread points, then, on either side of it, where the distance
    // stops falling: (B(s) − p) · B'(s) turns from negative to positive, found by halves.
    int k_best = 0;
    double d_best = std::numeric_limits<double>::infinity();
    for (int k = 0; k <= kSamples; ++k) {
      const double d = distance_sq(eval(seg, static_cast<double>(k) / kSamples), p);
      if (d < d_best) {
        d_best = d;
        k_best = k;
      }
    }
    const auto slope = [&](double u) {
      const Vec2 b = eval(seg, u);
      const Vec2 d = deriv(seg, u);
      return (b.x - p.x) * d.x + (b.y - p.y) * d.y;
    };
    double s = static_cast<double>(k_best) / kSamples;
    for (const int side : {-1, 1}) {
      double lo = static_cast<double>(k_best + std::min(side, 0)) / kSamples;
      double hi = static_cast<double>(k_best + std::max(side, 0)) / kSamples;
      if (lo < 0.0 || hi > 1.0 || !(slope(lo) < 0.0) || !(slope(hi) > 0.0)) {
        continue;
      }
      for (int i = 0; i < 80 && hi - lo > 1e-16; ++i) {
        const double m = 0.5 * (lo + hi);
        if (slope(m) < 0.0) {
          lo = m;
        } else {
          hi = m;
        }
      }
      const double m = 0.5 * (lo + hi);
      if (distance_sq(eval(seg, m), p) <= distance_sq(eval(seg, s), p)) {
        s = m;
      }
    }
    const Vec2 at = eval(seg, s);
    const double d2 = distance_sq(at, p);
    if (d2 < best_d2) {
      best_d2 = d2;
      best.found = true;
      best.segment = static_cast<int>(si);
      best.s = s;
      best.at = at;
      best.distance = std::sqrt(d2);
      const Vec2 d = deriv(seg, s);
      const double len = std::hypot(d.x, d.y);
      best.tangent = len > 0.0 ? Vec2{d.x / len, d.y / len} : Vec2{1.0, 0.0};
    }
  }
  return best;
}

CurvePoint curve_point_at_x(const bounce::core::curve::CompiledPiecewiseBezier& line, double x,
                            double near_y) {
  using bounce::core::curve::deriv;
  using bounce::core::curve::eval;
  constexpr int kSamples = 64;
  const auto zero = [](double v) { return !(v < 0.0) && !(v > 0.0); }; // -Wfloat-equal
  CurvePoint best;
  const auto take = [&](int si, double s) {
    const auto& seg = line.segments[static_cast<std::size_t>(si)];
    const Vec2 at{x, eval(seg, s).y};
    const double d = std::fabs(at.y - near_y);
    if (!best.found || d < best.distance) {
      best.found = true;
      best.segment = si;
      best.s = s;
      best.at = at;
      best.distance = d;
      const Vec2 v = deriv(seg, s);
      const double len = std::hypot(v.x, v.y);
      best.tangent = len > 0.0 ? Vec2{v.x / len, v.y / len} : Vec2{1.0, 0.0};
    }
  };
  for (std::size_t si = 0; si < line.segments.size(); ++si) {
    const auto& seg = line.segments[si];
    // Each stretch between samples where x passes `x`, narrowed down by halves.
    double s0 = 0.0;
    double f0 = eval(seg, 0.0).x - x;
    for (int k = 1; k <= kSamples; ++k) {
      const double s1 = static_cast<double>(k) / kSamples;
      const double f1 = eval(seg, s1).x - x;
      if (zero(f0)) {
        take(static_cast<int>(si), s0);
      } else if ((f0 < 0.0) != (f1 < 0.0) && !zero(f1)) {
        double lo = s0, hi = s1;
        const bool rising = f0 < 0.0;
        for (int i = 0; i < 80 && hi - lo > 1e-16; ++i) {
          const double m = 0.5 * (lo + hi);
          if ((eval(seg, m).x - x < 0.0) == rising) {
            lo = m;
          } else {
            hi = m;
          }
        }
        take(static_cast<int>(si), 0.5 * (lo + hi));
      }
      s0 = s1;
      f0 = f1;
    }
    if (zero(f0)) {
      take(static_cast<int>(si), 1.0);
    }
  }
  return best;
}

bool can_sit(const CurvePoint& point) {
  // Steeper than about 84 degrees counts as upright.
  return point.found && std::fabs(point.tangent.x) >= 0.1;
}

Vec2 along_tangent(Vec2 v, Vec2 tangent) {
  const double along = v.x * tangent.x + v.y * tangent.y;
  return {along * tangent.x, along * tangent.y};
}

} // namespace bounce::plugin
