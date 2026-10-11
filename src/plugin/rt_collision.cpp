// SPDX-License-Identifier: GPL-3.0-only
// Real-time copy of the frozen engine's Bézier collision search (D37). Every function
// below mirrors the function of the same name in src/core/bounce/engine/vca.cpp,
// ballistic.cpp or curve/polynomial.cpp, with std::vector<double> replaced by PolyVec.
// Where the engine's header declares the name, the copy carries an rt_ prefix so
// argument-dependent lookup cannot pick the engine's allocating version.
// Keep each expression exactly as the engine writes it: operand order is part of the
// result under -ffp-contract=off.
#include "rt_collision.hpp"

#include "bounce/numerics/double_double.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <limits>

// Exact floating-point comparisons are the engine's own semantics (graze floors, root hits
// at 0.0, degree trimming); this copy must keep them.
#if defined(__clang__)
#pragma clang diagnostic ignored "-Wfloat-equal"
#endif

namespace bounce::plugin::rt {
namespace {

using bounce::core::curve::BezierKind;
using bounce::core::curve::CompiledBezierSegment;
using bounce::core::curve::CompiledPiecewiseBezier;
using bounce::core::curve::CompiledPolynomial;
using bounce::core::curve::eval;
using bounce::core::curve::normal;
using bounce::core::curve::Vec2;
using bounce::core::engine::BallCollisionStep;
using bounce::core::engine::BallisticInit;
using bounce::core::engine::BallisticParabola;
using bounce::core::engine::CollisionRootPath;
using bounce::core::engine::impact_at_or_above_graze;
using bounce::core::engine::kBisectBits;
using bounce::core::engine::kNewtonSteps;
using bounce::core::engine::RootBracket;
using bounce::core::numerics::dd_add;
using bounce::core::numerics::dd_div;
using bounce::core::numerics::dd_from_double;
using bounce::core::numerics::dd_mul;
using bounce::core::numerics::dd_sub;
using bounce::core::numerics::DoubleDouble;
using bounce::core::numerics::to_double;

constexpr double kBezierDomainEps = 1e-12; // vca.cpp kBezierDomainEps

// ---------------------------------------------------------------------------------
// Fixed-capacity stand-in for std::vector<double> (polynomial coefficients, ascending).
// Sizes reached on the live path: Bézier axis polys 3–4, ballistic arc ≤ 3, composed
// difference ≤ 7, compose's running power ≤ 10 (its last product is computed and
// unused, as in the engine). kPolyCap leaves room; writes past it are dropped (never
// reached; the engine would have thrown in compile_polynomial long before).
constexpr int kPolyCap = 16;

struct PolyVec {
  std::array<double, kPolyCap> c{};
  int n = 0;
  double operator[](int i) const { return c[static_cast<std::size_t>(i)]; }
  double& operator[](int i) { return c[static_cast<std::size_t>(i)]; }
};

PolyVec zeros(int n) {
  PolyVec p{};
  p.n = std::clamp(n, 0, kPolyCap);
  return p; // c{} is already all 0.0
}

PolyVec single(double v) {
  PolyVec p{};
  p.n = 1;
  p[0] = v;
  return p;
}

// curve/polynomial.cpp compile_polynomial (the size checks there throw; unreachable here).
CompiledPolynomial compile(const PolyVec& coeffs) {
  CompiledPolynomial out{};
  const int n = std::clamp(coeffs.n, 1, static_cast<int>(CompiledPolynomial::kMaxDegree) + 1);
  for (int i = 0; i < n && i < coeffs.n; ++i) {
    out.coeffs[static_cast<std::size_t>(i)] = coeffs[i];
  }
  int deg = n - 1;
  while (deg > 0 && out.coeffs[static_cast<std::size_t>(deg)] == 0.0) {
    --deg;
  }
  out.degree = deg;
  return out;
}

// ---------------------------------------------------------------------------------
// vca.cpp, first anonymous namespace and public helpers.

CompiledPolynomial poly_derivative(const CompiledPolynomial& p) {
  if (p.degree < 1) {
    return compile(single(0.0));
  }
  PolyVec dc = zeros(p.degree);
  for (int k = 1; k <= p.degree; ++k) {
    dc[k - 1] = p.coeffs[static_cast<std::size_t>(k)] * static_cast<double>(k);
  }
  return compile(dc);
}

CompiledPolynomial deflate_linear_root(const CompiledPolynomial& q, double root) {
  if (q.degree < 1) {
    return compile(single(0.0));
  }
  const int n = q.degree;
  PolyVec out = zeros(n);
  double carry = q.coeffs[static_cast<std::size_t>(n)];
  out[n - 1] = carry;
  for (int k = n - 1; k >= 1; --k) {
    carry = q.coeffs[static_cast<std::size_t>(k)] + root * carry;
    out[k - 1] = carry;
  }
  return compile(out);
}

double strict_departure_x_min(double x_dep, double vx, double /*x_max*/) {
  if (vx > 0.0) {
    return std::nextafter(x_dep, std::numeric_limits<double>::infinity());
  }
  if (vx < 0.0) {
    return std::nextafter(x_dep, -std::numeric_limits<double>::infinity());
  }
  return x_dep;
}

double ballistic_ground_time_upper(const BallisticInit& init) {
  if (init.g <= 0.0) {
    return 0.1;
  }
  if (init.y0 <= 1e-15) {
    const double vy_eff = std::abs(init.vy);
    if (vy_eff > 0.0) {
      return std::max(0.1, 2.0 * vy_eff / init.g);
    }
    return 0.1;
  }
  const double disc = init.vy * init.vy + 2.0 * init.g * init.y0;
  if (disc <= 0.0) {
    return std::max(0.1, std::abs(init.vy) / init.g);
  }
  return std::max(0.1, (init.vy + std::sqrt(disc)) / init.g);
}

int time_scan_segments(double t_lo, double scan_hi, double t_flight) {
  const double span = scan_hi - t_lo;
  if (span <= 0.0) {
    return 32;
  }
  const double resolution = std::max(t_flight / static_cast<double>(std::max(32, kBisectBits)),
                                     std::numeric_limits<double>::epsilon());
  return std::min(4096, std::max(32, static_cast<int>(std::ceil(span / resolution))));
}

DoubleDouble eval_dd(const CompiledPolynomial& p, const DoubleDouble& x) {
  DoubleDouble acc = dd_from_double(p.coeffs[static_cast<std::size_t>(p.degree)]);
  for (int k = p.degree - 1; k >= 0; --k) {
    acc = dd_add(dd_mul(acc, x), dd_from_double(p.coeffs[static_cast<std::size_t>(k)]));
  }
  return acc;
}

double vca_refine_root_x(const CompiledPolynomial& q, double lo, double hi) {
  if (lo == hi) {
    return lo;
  }
  const double scale = hi - lo;
  const double target = scale * std::ldexp(1.0, -kBisectBits);
  double a = lo;
  double b = hi;
  double fa = eval(q, a);
  double fb = eval(q, b);
  while (b - a > target) {
    const double m = 0.5 * (a + b);
    if (!(m > a && m < b)) {
      break;
    }
    const double fm = eval(q, m);
    if (fm == 0.0) {
      a = b = m;
      break;
    }
    if (fa * fm <= 0.0) {
      b = m;
      fb = fm;
    } else {
      a = m;
      fa = fm;
    }
  }
  (void)fb;
  DoubleDouble t = dd_from_double(0.5 * (a + b));
  const CompiledPolynomial dq = poly_derivative(q);
  for (int i = 0; i < kNewtonSteps; ++i) {
    const DoubleDouble ft = eval_dd(q, t);
    const DoubleDouble dft = eval_dd(dq, t);
    if (to_double(dft) == 0.0) {
      break;
    }
    t = dd_sub(t, dd_div(ft, dft));
    const double td = to_double(t);
    if (td < lo) {
      t = dd_from_double(lo);
    } else if (td > hi) {
      t = dd_from_double(hi);
    }
  }
  double out = to_double(t);
  if (out < lo) {
    out = lo;
  } else if (out > hi) {
    out = hi;
  }
  return out;
}

// ballistic.cpp ballistic_parabola_px (throws for vx == 0 there; every caller here
// returns before reaching it with vx == 0).
BallisticParabola rt_ballistic_parabola_px(const BallisticInit& init) {
  const auto x0 = dd_from_double(init.x0);
  const auto y0 = dd_from_double(init.y0);
  const auto vx = dd_from_double(init.vx);
  const auto vy = dd_from_double(init.vy);
  const auto g = dd_from_double(init.g);

  const auto inv_vx = dd_div(dd_from_double(1.0), vx);
  const auto inv_vx2 = dd_mul(inv_vx, inv_vx);
  const auto g_over_2vx2 = dd_mul(dd_mul(dd_from_double(0.5), g), inv_vx2);

  const auto c2 = dd_mul(dd_from_double(-1.0), g_over_2vx2);
  const auto c1 = dd_add(dd_mul(vy, inv_vx), dd_mul(dd_mul(g, x0), inv_vx2));
  const auto c0 = dd_add(
      dd_add(y0, dd_mul(dd_mul(dd_from_double(-1.0), vy), dd_mul(x0, inv_vx))),
      dd_mul(dd_mul(dd_from_double(-1.0), g_over_2vx2), dd_mul(x0, x0)));

  BallisticParabola out{};
  out.x0 = init.x0;
  out.vx = init.vx;
  PolyVec coeffs = zeros(3);
  coeffs[0] = to_double(c0);
  coeffs[1] = to_double(c1);
  coeffs[2] = to_double(c2);
  out.poly = compile(coeffs);
  return out;
}

// ---------------------------------------------------------------------------------
// vca.cpp, Bézier anonymous namespace.

bool bezier_y_at_x(const CompiledBezierSegment& segment, double x_target, double& y_out,
                   double& s_out);

double strict_departure_s_min(double s_dep) {
  return std::nextafter(s_dep, 1.0);
}

bool contact_s_on_segment(const CompiledBezierSegment& segment, const BallisticInit& init,
                          double& s_out) {
  double y_at_s = 0.0;
  if (!bezier_y_at_x(segment, init.x0, y_at_s, s_out)) {
    return false;
  }
  return std::abs(y_at_s - init.y0) <= kBezierDomainEps;
}

PolyVec bezier_axis_poly(const CompiledBezierSegment& segment, bool y_axis) {
  if (segment.kind == BezierKind::Quadratic) {
    const double p0 = y_axis ? segment.control[0].y : segment.control[0].x;
    const double p1 = y_axis ? segment.control[1].y : segment.control[1].x;
    const double p2 = y_axis ? segment.control[2].y : segment.control[2].x;
    PolyVec out = zeros(3);
    out[0] = p0;
    out[1] = 2.0 * (p1 - p0);
    out[2] = p0 - 2.0 * p1 + p2;
    return out;
  }
  const double p0 = y_axis ? segment.control[0].y : segment.control[0].x;
  const double p1 = y_axis ? segment.control[1].y : segment.control[1].x;
  const double p2 = y_axis ? segment.control[2].y : segment.control[2].x;
  const double p3 = y_axis ? segment.control[3].y : segment.control[3].x;
  PolyVec out = zeros(4);
  out[0] = p0;
  out[1] = 3.0 * (p1 - p0);
  out[2] = 3.0 * (p0 - 2.0 * p1 + p2);
  out[3] = -p0 + 3.0 * p1 - 3.0 * p2 + p3;
  return out;
}

PolyVec poly_trim(const PolyVec& p) {
  int deg = p.n - 1;
  while (deg > 0 && p[deg] == 0.0) {
    --deg;
  }
  PolyVec out = p;
  out.n = deg + 1;
  return out;
}

PolyVec poly_add(const PolyVec& a, const PolyVec& b) {
  const int deg = std::max(a.n, b.n) - 1;
  PolyVec out = zeros(deg + 1);
  for (int k = 0; k <= deg && k < kPolyCap; ++k) {
    const double av = k < a.n ? a[k] : 0.0;
    const double bv = k < b.n ? b[k] : 0.0;
    out[k] = av + bv;
  }
  return poly_trim(out);
}

PolyVec poly_sub(const PolyVec& a, const PolyVec& b) {
  const int deg = std::max(a.n, b.n) - 1;
  PolyVec out = zeros(deg + 1);
  for (int k = 0; k <= deg && k < kPolyCap; ++k) {
    const double av = k < a.n ? a[k] : 0.0;
    const double bv = k < b.n ? b[k] : 0.0;
    out[k] = av - bv;
  }
  return poly_trim(out);
}

PolyVec poly_mul(const PolyVec& a, const PolyVec& b) {
  if (a.n == 0 || b.n == 0) {
    return single(0.0);
  }
  const int deg = a.n + b.n - 2;
  PolyVec out = zeros(deg + 1);
  for (int i = 0; i < a.n; ++i) {
    for (int j = 0; j < b.n; ++j) {
      if (i + j < kPolyCap) {
        out[i + j] += a[i] * b[j];
      }
    }
  }
  return poly_trim(out);
}

PolyVec poly_compose(const PolyVec& outer, const PolyVec& inner) {
  if (outer.n == 0) {
    return single(0.0);
  }
  PolyVec out = single(0.0);
  PolyVec power = single(1.0);
  for (int k = 0; k < outer.n; ++k) {
    if (outer[k] != 0.0) {
      PolyVec scaled = zeros(power.n);
      for (int i = 0; i < power.n; ++i) {
        scaled[i] = power[i] * outer[k];
      }
      out = poly_add(out, scaled);
    }
    power = poly_mul(power, inner);
  }
  return poly_trim(out);
}

double bezier_normal_impact_speed(const CompiledBezierSegment& segment, double s, double vx,
                                  double vy) {
  const auto n = normal(segment, s);
  const double vn = vx * n.nx + vy * n.ny;
  return std::abs(vn);
}

// Root list: nseg + 1 entries at most, nseg = max(32, degree * 16) ≤ 128 (degree ≤ 8).
constexpr int kRootCap = 160;

struct RootList {
  std::array<double, kRootCap> r{};
  int n = 0;
  void push(double v) {
    if (n < kRootCap) {
      r[static_cast<std::size_t>(n++)] = v;
    }
  }
};

RootList poly_roots_in_interval(const CompiledPolynomial& q, double lo, double hi) {
  RootList roots{};
  if (q.degree < 1 || hi <= lo) {
    return roots;
  }
  const int nseg = std::max(32, q.degree * 16);
  const double step = (hi - lo) / static_cast<double>(nseg);
  double prev_x = lo;
  double prev_v = eval(q, prev_x);
  if (prev_v == 0.0) {
    roots.push(prev_x);
  }
  for (int i = 1; i <= nseg; ++i) {
    const double x = lo + step * static_cast<double>(i);
    const double v = eval(q, x);
    if (v == 0.0) {
      roots.push(x);
    } else if (prev_v * v < 0.0) {
      RootBracket bracket{};
      bracket.found = true;
      bracket.lo = prev_x;
      bracket.hi = x;
      roots.push(vca_refine_root_x(q, bracket.lo, bracket.hi));
    }
    prev_x = x;
    prev_v = v;
  }
  return roots;
}

CompiledPolynomial deflate_bezier_departure_s_aliases(const CompiledBezierSegment& segment,
                                                      CompiledPolynomial diff, double x0) {
  auto x_poly_vec = bezier_axis_poly(segment, false);
  if (x_poly_vec.n > 0) {
    x_poly_vec[0] -= x0;
  }
  const auto x_diff = compile(poly_trim(x_poly_vec));
  const auto x_roots = poly_roots_in_interval(x_diff, 0.0, 1.0);
  for (int i = 0; i < x_roots.n; ++i) {
    const double s_root = x_roots.r[static_cast<std::size_t>(i)];
    const double d = eval(diff, s_root);
    if (d == 0.0 || std::abs(d) <= 1e-14) {
      diff = deflate_linear_root(diff, s_root);
    }
  }
  return diff;
}

bool collision_less(double t_a, int seg_a, double t_b, int seg_b) {
  if (t_a != t_b) {
    return t_a < t_b;
  }
  return seg_a < seg_b;
}

struct BezierSegmentCollisionDiff {
  CompiledPolynomial work_diff{};
  double s_lo = 0.0;
  double s_hi = 1.0;
};

BezierSegmentCollisionDiff bezier_segment_collision_diff(const CompiledBezierSegment& segment,
                                                       const BallisticInit& init,
                                                       int depart_segment_index,
                                                       int segment_index, double depart_s) {
  BezierSegmentCollisionDiff out{};
  const BallisticParabola arc = rt_ballistic_parabola_px(init);
  const auto x_poly_vec = bezier_axis_poly(segment, false);
  const auto y_poly = bezier_axis_poly(segment, true);
  PolyVec arc_coeffs = zeros(arc.poly.degree + 1);
  for (int k = 0; k <= arc.poly.degree; ++k) {
    arc_coeffs[k] = arc.poly.coeffs[static_cast<std::size_t>(k)];
  }
  const auto composed = poly_compose(arc_coeffs, x_poly_vec);
  const auto diff_coeffs = poly_sub(y_poly, composed);
  out.work_diff = compile(diff_coeffs);
  out.s_lo = 0.0;
  out.s_hi = 1.0;
  auto apply_depart = [&](double s_depart) {
    const double diff_at = eval(out.work_diff, s_depart);
    if (diff_at == 0.0 || std::abs(diff_at) <= 1e-14) {
      out.work_diff = deflate_linear_root(out.work_diff, s_depart);
    }
    const Vec2 p0 = eval(segment, 0.0);
    const Vec2 p1 = eval(segment, 1.0);
    const bool x_increases = p1.x >= p0.x;
    if (init.vx > 0.0) {
      if (x_increases) {
        out.s_lo = std::max(out.s_lo, strict_departure_s_min(s_depart));
      } else {
        out.s_hi = std::min(out.s_hi, std::nextafter(s_depart, 0.0));
      }
    } else if (init.vx < 0.0) {
      if (x_increases) {
        out.s_hi = std::min(out.s_hi, std::nextafter(s_depart, 0.0));
      } else {
        out.s_lo = std::max(out.s_lo, strict_departure_s_min(s_depart));
      }
    }
  };
  if (depart_segment_index == segment_index && depart_s >= 0.0 && depart_s <= 1.0) {
    apply_depart(depart_s);
  } else {
    double s_depart = 0.0;
    if (contact_s_on_segment(segment, init, s_depart)) {
      apply_depart(s_depart);
    } else {
      const double diff_at_zero = eval(out.work_diff, 0.0);
      if (diff_at_zero == 0.0 || std::abs(diff_at_zero) <= 1e-14) {
        apply_depart(0.0);
      }
    }
  }
  out.work_diff = deflate_bezier_departure_s_aliases(segment, out.work_diff, init.x0);
  return out;
}

BallCollisionStep step_ball_next_collision_segment(const CompiledBezierSegment& segment,
                                                   int segment_index, const BallisticInit& init,
                                                   double x_min, double x_max,
                                                   int depart_segment_index, double depart_s) {
  BallCollisionStep out{};
  if (init.vx == 0.0) {
    return out;
  }
  const double x_lo = init.vx > 0.0 ? x_min : x_max;
  const double x_hi = init.vx > 0.0 ? x_max : x_min;
  const double depart_x = strict_departure_x_min(init.x0, init.vx, x_hi);
  const double x_refine_tol =
      std::ldexp(std::max({std::abs(x_max), std::abs(x_min), std::abs(init.x0), 1.0}),
                 -kBisectBits);
  const double t_min = x_refine_tol / std::abs(init.vx);
  auto seg_diff =
      bezier_segment_collision_diff(segment, init, depart_segment_index, segment_index, depart_s);

  auto advance_s_bound = [&](double s_root) {
    const Vec2 p0 = eval(segment, 0.0);
    const Vec2 p1 = eval(segment, 1.0);
    const bool x_increases = p1.x >= p0.x;
    if (init.vx > 0.0) {
      if (x_increases) {
        seg_diff.s_lo = std::max(seg_diff.s_lo, strict_departure_s_min(s_root));
      } else {
        seg_diff.s_hi = std::min(seg_diff.s_hi, std::nextafter(s_root, 0.0));
      }
    } else if (init.vx < 0.0) {
      if (x_increases) {
        seg_diff.s_hi = std::min(seg_diff.s_hi, std::nextafter(s_root, 0.0));
      } else {
        seg_diff.s_lo = std::max(seg_diff.s_lo, strict_departure_s_min(s_root));
      }
    }
  };

  for (int attempt = 0; attempt < 16; ++attempt) {
    if (seg_diff.s_hi <= seg_diff.s_lo) {
      return out;
    }
    const auto roots =
        poly_roots_in_interval(seg_diff.work_diff, seg_diff.s_lo, seg_diff.s_hi);
    BallCollisionStep best{};
    double ghost_s = -1.0;
    for (int ri = 0; ri < roots.n; ++ri) {
      const double s_root = roots.r[static_cast<std::size_t>(ri)];
      const Vec2 pos = eval(segment, s_root);
      if (pos.x + kBezierDomainEps < x_lo || pos.x - kBezierDomainEps > x_hi) {
        continue;
      }
      if (init.vx > 0.0 && pos.x < x_min - kBezierDomainEps) {
        continue;
      }
      if (init.vx < 0.0 && pos.x > x_min + kBezierDomainEps) {
        continue;
      }
      const double t = (pos.x - init.x0) / init.vx;
      const bool depart_rehit =
          t <= t_min || (init.vx > 0.0 ? pos.x <= depart_x : pos.x >= depart_x);
      if (depart_rehit) {
        ghost_s = s_root;
        continue;
      }
      const double vy_contact = init.vy - init.g * t;
      const double impact = bezier_normal_impact_speed(segment, s_root, init.vx, vy_contact);
      BallCollisionStep candidate{};
      candidate.found = true;
      candidate.segment_index = segment_index;
      candidate.segment_s = s_root;
      candidate.x = pos.x;
      candidate.y = pos.y;
      candidate.t = t;
      candidate.impact_speed = impact;
      candidate.accepted = impact_at_or_above_graze(impact);
      candidate.root_path = CollisionRootPath::BezierSParam;
      if (!best.found || collision_less(candidate.t, candidate.segment_index, best.t,
                                        best.segment_index)) {
        best = candidate;
      }
    }
    if (!best.found) {
      if (ghost_s >= 0.0) {
        if (eval(seg_diff.work_diff, ghost_s) == 0.0 ||
            std::abs(eval(seg_diff.work_diff, ghost_s)) <= 1e-14) {
          seg_diff.work_diff = deflate_linear_root(seg_diff.work_diff, ghost_s);
        }
        advance_s_bound(ghost_s);
        continue;
      }
      return out;
    }
    if (!best.accepted) {
      if (eval(seg_diff.work_diff, best.segment_s) == 0.0 ||
          std::abs(eval(seg_diff.work_diff, best.segment_s)) <= 1e-14) {
        seg_diff.work_diff = deflate_linear_root(seg_diff.work_diff, best.segment_s);
      }
      advance_s_bound(best.segment_s);
      continue;
    }
    return best;
  }
  return out;
}

bool bezier_y_at_x(const CompiledBezierSegment& segment, double x_target, double& y_out,
                   double& s_out) {
  const Vec2 p0 = eval(segment, 0.0);
  const Vec2 p1 = eval(segment, 1.0);
  const double x_lo = std::min(p0.x, p1.x);
  const double x_hi = std::max(p0.x, p1.x);
  if (x_target < x_lo - kBezierDomainEps || x_target > x_hi + kBezierDomainEps) {
    return false;
  }
  double lo = 0.0;
  double hi = 1.0;
  double x_lo_s = p0.x;
  for (int i = 0; i < 80; ++i) {
    const double mid = 0.5 * (lo + hi);
    const double xm = eval(segment, mid).x;
    if (xm == x_target) {
      s_out = mid;
      y_out = eval(segment, mid).y;
      return true;
    }
    if ((xm - x_target) * (x_lo_s - x_target) <= 0.0) {
      hi = mid;
    } else {
      lo = mid;
      x_lo_s = xm;
    }
  }
  s_out = 0.5 * (lo + hi);
  y_out = eval(segment, s_out).y;
  return true;
}

double bezier_ball_height_diff(const CompiledPiecewiseBezier& curve, const BallisticInit& init,
                               double t) {
  const double x = init.x0 + init.vx * t;
  for (const auto& segment : curve.segments) {
    double yc = 0.0;
    double s = 0.0;
    if (bezier_y_at_x(segment, x, yc, s)) {
      return init.y0 + init.vy * t - 0.5 * init.g * t * t - yc;
    }
  }
  return 1.0;
}

// The engine takes a std::function; a template keeps the call free of any allocation.
template <typename F>
double refine_scalar_root(const F& f, double lo, double hi) {
  if (lo == hi) {
    return lo;
  }
  const double scale = hi - lo;
  const double target = scale * std::ldexp(1.0, -kBisectBits);
  double a = lo;
  double b = hi;
  double fa = f(a);
  double fb = f(b);
  (void)fb;
  while (b - a > target) {
    const double m = 0.5 * (a + b);
    if (!(m > a && m < b)) {
      break;
    }
    const double fm = f(m);
    if (fm == 0.0) {
      a = b = m;
      break;
    }
    if (fa * fm <= 0.0) {
      b = m;
      fb = fm;
    } else {
      a = m;
      fa = fm;
    }
  }
  DoubleDouble t = dd_from_double(0.5 * (a + b));
  for (int i = 0; i < kNewtonSteps; ++i) {
    const double td = to_double(t);
    const double h = std::max(1e-12, std::abs(td) * 1e-8);
    const double ft = f(td);
    const double dft = (f(td + h) - f(td - h)) / (2.0 * h);
    if (dft == 0.0) {
      break;
    }
    t = dd_sub(t, dd_div(dd_from_double(ft), dd_from_double(dft)));
    const double tdn = to_double(t);
    if (tdn < lo) {
      t = dd_from_double(lo);
    } else if (tdn > hi) {
      t = dd_from_double(hi);
    }
  }
  double out = to_double(t);
  if (out < lo) {
    out = lo;
  } else if (out > hi) {
    out = hi;
  }
  return out;
}

BallCollisionStep rt_step_ball_next_collision_bezier_time(const CompiledPiecewiseBezier& curve,
                                                       const BallisticInit& init, double x_min,
                                                       double x_max) {
  BallCollisionStep out{};
  if (init.vx == 0.0) {
    return out;
  }
  const double bound_lo = std::min(x_min, x_max);
  const double bound_hi = std::max(x_min, x_max);
  const double x_refine_tol =
      std::ldexp(std::max({std::abs(bound_hi), std::abs(bound_lo), std::abs(init.x0), 1.0}),
                 -kBisectBits);
  const double t_min_sched = x_refine_tol / std::abs(init.vx);
  double t_lo = std::max(std::nextafter(0.0, std::numeric_limits<double>::infinity()), t_min_sched);
  constexpr double kTimeHorizonPad = 1.0;
  const double t_flight = ballistic_ground_time_upper(init);
  const double kTimeHorizonMax =
      std::max({t_flight * 4.0, t_flight + kTimeHorizonPad, 50.0});
  double scan_window = std::max(t_flight, 1.0);
  const double initial_scan_window = scan_window;
  const double depart_x = strict_departure_x_min(init.x0, init.vx, bound_hi);
  const auto height_diff = [&](double t) { return bezier_ball_height_diff(curve, init, t); };
  for (int attempt = 0; attempt < 16; ++attempt) {
    if (t_lo >= kTimeHorizonMax) {
      return out;
    }
    double scan_hi = t_lo;
    RootBracket bracket{};
    while (scan_hi < kTimeHorizonMax) {
      scan_hi = std::min(kTimeHorizonMax, t_lo + scan_window);
      const int nseg = time_scan_segments(t_lo, scan_hi, t_flight);
      const double step = (scan_hi - t_lo) / static_cast<double>(nseg);
      double prev_t = t_lo;
      double prev_v = height_diff(prev_t);
      if (prev_v == 0.0) {
        prev_t = std::nextafter(prev_t, std::numeric_limits<double>::infinity());
        prev_v = height_diff(prev_t);
      }
      bracket = RootBracket{};
      for (int i = 1; i <= nseg; ++i) {
        const double t = t_lo + step * static_cast<double>(i);
        const double v = height_diff(t);
        if (v == 0.0) {
          bracket.found = true;
          bracket.lo = t;
          bracket.hi = t;
          break;
        }
        if (prev_v * v < 0.0) {
          bracket.found = true;
          bracket.lo = prev_t;
          bracket.hi = t;
          break;
        }
        prev_t = t;
        prev_v = v;
      }
      if (bracket.found || scan_hi >= kTimeHorizonMax) {
        break;
      }
      scan_window = std::min(scan_window * 2.0, kTimeHorizonMax - t_lo);
    }
    if (!bracket.found) {
      return out;
    }
    const double t_hit = refine_scalar_root(height_diff, bracket.lo, bracket.hi);
    if (t_hit <= t_lo) {
      t_lo = std::nextafter(std::max(t_hit, t_lo), std::numeric_limits<double>::infinity());
      continue;
    }
    const double x_hit = init.x0 + init.vx * t_hit;
    if (init.vx > 0.0 ? x_hit <= depart_x : x_hit >= depart_x) {
      t_lo = std::nextafter(t_hit, std::numeric_limits<double>::infinity());
      continue;
    }
    if (x_hit < bound_lo - kBezierDomainEps || x_hit > bound_hi + kBezierDomainEps) {
      t_lo = std::nextafter(t_hit, std::numeric_limits<double>::infinity());
      continue;
    }
    int seg_idx = -1;
    double s_hit = 0.0;
    double y_hit = 0.0;
    for (std::size_t si = 0; si < curve.segments.size(); ++si) {
      if (bezier_y_at_x(curve.segments[si], x_hit, y_hit, s_hit)) {
        seg_idx = static_cast<int>(si);
        break;
      }
    }
    if (seg_idx < 0) {
      t_lo = std::nextafter(t_hit, std::numeric_limits<double>::infinity());
      continue;
    }
    out.found = true;
    out.t = t_hit;
    out.x = x_hit;
    out.y = y_hit;
    out.segment_index = seg_idx;
    out.segment_s = s_hit;
    out.root_path = (attempt > 0 || scan_window > initial_scan_window + 1e-15)
                        ? CollisionRootPath::TimeFineScan
                        : CollisionRootPath::BezierTimeFallback;
    const double vy_contact = init.vy - init.g * out.t;
    out.impact_speed =
        bezier_normal_impact_speed(curve.segments[static_cast<std::size_t>(seg_idx)], s_hit,
                                   init.vx, vy_contact);
    out.accepted = impact_at_or_above_graze(out.impact_speed);
    if (!out.accepted) {
      t_lo = std::nextafter(t_hit, std::numeric_limits<double>::infinity());
      out = BallCollisionStep{};
      continue;
    }
    return out;
  }
  return out;
}

} // namespace

BallCollisionStep step_ball_next_collision_bezier(const CompiledPiecewiseBezier& curve,
                                                  const BallisticInit& init, double x_min,
                                                  double x_max, int depart_segment,
                                                  double depart_s) noexcept {
  BallCollisionStep time_best = rt_step_ball_next_collision_bezier_time(curve, init, x_min, x_max);
  if (time_best.found) {
    return time_best;
  }
  BallCollisionStep s_best{};
  for (std::size_t i = 0; i < curve.segments.size(); ++i) {
    const BallCollisionStep step = step_ball_next_collision_segment(
        curve.segments[i], static_cast<int>(i), init, x_min, x_max, depart_segment, depart_s);
    if (!step.found) {
      continue;
    }
    if (!s_best.found ||
        collision_less(step.t, step.segment_index, s_best.t, s_best.segment_index)) {
      s_best = step;
    }
  }
  return s_best;
}

} // namespace bounce::plugin::rt
