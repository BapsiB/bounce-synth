// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include "bounce/curve/bezier.hpp"
#include "bounce/curve/polynomial.hpp"
#include "bounce/engine/ballistic.hpp"

namespace bounce::core::engine {

constexpr double kVGraze = 1e-9;
constexpr int kBisectBits = 40;
constexpr int kNewtonSteps = 3;

// True if impact is at/above the graze floor, allowing a tiny relative slack so
// binary64 rounding just below kVGraze does not drop a physically admitted contact.
inline bool impact_at_or_above_graze(double impact_speed) {
  return impact_speed >= kVGraze * (1.0 - 1e-12);
}

struct RootBracket {
  double lo = 0.0;
  double hi = 0.0;
  bool found = false;
};

enum class CollisionRootPath {
  None = 0,
  XPrimary = 1,
  TimeFallback = 2,
  TimeFineScan = 3,
  BezierSParam = 4,
  BezierTimeFallback = 5,
};

struct BallCollisionStep {
  bool found = false;
  bool accepted = false;
  double t = 0.0;
  double x = 0.0;
  double y = 0.0;
  double impact_speed = 0.0;
  int segment_index = 0;
  double segment_s = 0.0;
  CollisionRootPath root_path = CollisionRootPath::None;
};

curve::CompiledPolynomial collision_difference_x(const curve::CompiledPolynomial& curve_y,
                                                 const BallisticParabola& arc);

RootBracket vca_isolate_smallest_root(const curve::CompiledPolynomial& q, double x_min,
                                      double x_max, int min_segments = 0);

double vca_refine_root_x(const curve::CompiledPolynomial& q, double lo, double hi);

double normal_impact_speed(const curve::CompiledPolynomial& curve_y, double x, double vx,
                           double vy);

BallCollisionStep step_ball_next_collision(const curve::CompiledPolynomial& curve_y,
                                             const BallisticInit& init, double x_min,
                                             double x_max);

// Time-primary / x-fallback for nonzero horizontal velocity; existing time path for vx==0.
BallCollisionStep step_ball_next_collision_time_primary(const curve::CompiledPolynomial& curve_y,
                                                         const BallisticInit& init, double x_min,
                                                         double x_max);

// PREREG v2.5 O3: elastic (e==1) and degree<=2 -> time-primary; otherwise default x-primary.
inline bool polynomial_route_time_primary(double restitution, int polynomial_degree) {
  return restitution == 1.0 && polynomial_degree <= 2;
}

BallCollisionStep step_ball_next_collision_x(const curve::CompiledPolynomial& curve_y,
                                             const BallisticInit& init, double x_min,
                                             double x_max);

BallCollisionStep step_ball_next_collision_time(const curve::CompiledPolynomial& curve_y,
                                                const BallisticInit& init, double x_max);

curve::CompiledPolynomial collision_difference_t(const curve::CompiledPolynomial& curve_y,
                                                 const BallisticInit& init);

curve::CompiledPolynomial deflate_linear_root(const curve::CompiledPolynomial& q, double root);

BallCollisionStep step_ball_next_collision_bezier(const curve::CompiledPiecewiseBezier& curve,
                                                  const BallisticInit& init, double x_min,
                                                  double x_max, int depart_segment = -1,
                                                  double depart_s = 0.0);

BallCollisionStep step_ball_next_collision_bezier_time(const curve::CompiledPiecewiseBezier& curve,
                                                       const BallisticInit& init, double x_min,
                                                       double x_max);

bool bezier_y_at_world_x(const curve::CompiledPiecewiseBezier& curve, double x, double& y_out);

} // namespace bounce::core::engine
