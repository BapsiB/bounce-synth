// SPDX-License-Identifier: GPL-3.0-only
#include "live_playback.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <limits>
#include <sstream>

namespace bounce::plugin {
namespace {

double next_x_min(double x_contact, double vx) {
  if (vx > 0.0) {
    return std::nextafter(x_contact, std::numeric_limits<double>::infinity());
  }
  if (vx < 0.0) {
    return std::nextafter(x_contact, -std::numeric_limits<double>::infinity());
  }
  return x_contact;
}

bool time_less_bezier(double t_a, int ball_a, int seg_a, double t_b, int ball_b, int seg_b) {
  if (t_a != t_b) {
    return t_a < t_b;
  }
  if (ball_a != ball_b) {
    return ball_a < ball_b;
  }
  return seg_a < seg_b;
}

bounce::core::engine::ReflectedVelocity reflect_bezier(
    const bounce::core::curve::CompiledBezierSegment& segment, double s, double vx, double vy,
    double restitution) {
  const auto n = bounce::core::curve::normal(segment, s);
  const double vn = vx * n.nx + vy * n.ny;
  bounce::core::engine::ReflectedVelocity out{};
  out.vx = vx - (1.0 + restitution) * vn * n.nx;
  out.vy = vy - (1.0 + restitution) * vn * n.ny;
  out.normal_speed_out = std::abs(restitution * vn);
  return out;
}

std::string fmt_num(double v) {
  char buf[64];
  std::snprintf(buf, sizeof(buf), "%.17g", v);
  return buf;
}

// Locate curve sample at world x (segment + s + y). Needed for vertical drops:
// frozen step_ball_next_collision_bezier early-outs when vx==0.
bool locate_bezier_at_x(const bounce::core::curve::CompiledPiecewiseBezier& curve, double x,
                        int& segment_index, double& s_out, double& y_out) {
  constexpr double kEps = 1e-9;
  for (std::size_t si = 0; si < curve.segments.size(); ++si) {
    const auto& segment = curve.segments[si];
    double xmin = segment.control[0].x;
    double xmax = segment.control[0].x;
    for (const auto& p : segment.control) {
      xmin = std::min(xmin, p.x);
      xmax = std::max(xmax, p.x);
    }
    if (x < xmin - kEps || x > xmax + kEps) {
      continue;
    }
    double slo = 0.0;
    double shi = 1.0;
    for (int i = 0; i < 64; ++i) {
      const double sm = 0.5 * (slo + shi);
      const double xm = bounce::core::curve::eval(segment, sm).x;
      if (xm < x) {
        slo = sm;
      } else {
        shi = sm;
      }
    }
    const double s = 0.5 * (slo + shi);
    const auto p = bounce::core::curve::eval(segment, s);
    segment_index = static_cast<int>(si);
    s_out = s;
    y_out = p.y;
    return true;
  }
  return false;
}

// Closed-form vertical drop (vx==0) onto the curve under gravity. The frozen Bézier
// VCA returns found=false for vx==0; without this path live Play marks balls settled
// immediately and they vanish at (0,0).
bounce::core::engine::BallCollisionStep step_vertical_drop_bezier(
    const bounce::core::curve::CompiledPiecewiseBezier& curve,
    const bounce::core::engine::BallisticInit& init) {
  bounce::core::engine::BallCollisionStep out{};
  if (init.vx != 0.0) {
    return out;
  }
  int seg = -1;
  double s = 0.0;
  double y_curve = 0.0;
  if (!locate_bezier_at_x(curve, init.x0, seg, s, y_curve)) {
    return out;
  }

  // y0 + vy t - 0.5 g t^2 = y_curve  →  (g/2) t^2 - vy t + (y_curve - y0) = 0
  const double a = 0.5 * init.g;
  const double b = -init.vy;
  const double c = y_curve - init.y0;
  double t_hit = -1.0;
  constexpr double kTMin = 1e-9;
  if (std::abs(a) < 1e-18) {
    if (std::abs(b) < 1e-18) {
      return out;
    }
    const double t = -c / b;
    if (t > kTMin) {
      t_hit = t;
    }
  } else {
    const double disc = b * b - 4.0 * a * c;
    if (disc < 0.0) {
      return out;
    }
    const double root = std::sqrt(disc);
    const double t1 = (-b - root) / (2.0 * a);
    const double t2 = (-b + root) / (2.0 * a);
    for (double t : {t1, t2}) {
      if (t > kTMin && (t_hit < 0.0 || t < t_hit)) {
        t_hit = t;
      }
    }
  }
  if (t_hit < 0.0) {
    return out;
  }

  const double vy_contact = init.vy - init.g * t_hit;
  const auto& segment = curve.segments[static_cast<std::size_t>(seg)];
  const auto n = bounce::core::curve::normal(segment, s);
  const double impact = std::abs(init.vx * n.nx + vy_contact * n.ny);
  out.found = true;
  out.accepted = bounce::core::engine::impact_at_or_above_graze(impact);
  out.t = t_hit;
  out.x = init.x0;
  out.y = y_curve;
  out.impact_speed = impact;
  out.segment_index = seg;
  out.segment_s = s;
  out.root_path = bounce::core::engine::CollisionRootPath::BezierTimeFallback;
  return out;
}

} // namespace

LiveSetup make_default_live_setup() {
  LiveSetup setup{};
  setup.domain_min = 0.0;
  setup.domain_max = 12.0;
  setup.gravity = 11.0;

  bounce::core::curve::CompiledBezierSegment a{};
  a.kind = bounce::core::curve::BezierKind::Quadratic;
  a.control[0] = {0.0, 6.0};
  a.control[1] = {3.0, 0.5};
  a.control[2] = {6.0, 0.5};

  bounce::core::curve::CompiledBezierSegment b{};
  b.kind = bounce::core::curve::BezierKind::Quadratic;
  b.control[0] = {6.0, 0.5};
  b.control[1] = {9.0, 0.5};
  b.control[2] = {12.0, 6.0};

  setup.curve.segments = {a, b};

  // Default line: horizontal above the curve, spanning most of the domain.
  setup.line_p0 = {1.0, 7.0};
  setup.line_p1 = {11.0, 7.0};
  setup.line_count = 1;
  regenerate_line_balls(setup);
  return setup;
}

void regenerate_line_balls(LiveSetup& setup) {
  int n = setup.line_count;
  if (n < kMinLiveBalls) {
    n = kMinLiveBalls;
  }
  if (n > kMaxLiveBalls) {
    n = kMaxLiveBalls;
  }
  setup.line_count = n;
  setup.balls.clear();
  setup.balls.reserve(static_cast<std::size_t>(n));
  for (int i = 0; i < n; ++i) {
    const double t =
        (n == 1) ? 0.5 : static_cast<double>(i) / static_cast<double>(n - 1);
    LiveBallSpec ball{};
    ball.ball_id = i;
    ball.init.x0 = (1.0 - t) * setup.line_p0.x + t * setup.line_p1.x;
    ball.init.y0 = (1.0 - t) * setup.line_p0.y + t * setup.line_p1.y;
    ball.init.vx = 0.0;
    ball.init.vy = 0.0;
    ball.init.g = setup.gravity;
    ball.restitution = 1.0;
    setup.balls.push_back(ball);
  }
}

void sync_shared_controls(LiveSetup& setup) {
  auto& segs = setup.curve.segments;
  for (std::size_t i = 1; i < segs.size(); ++i) {
    segs[i].control[0] = segs[i - 1].control[2];
  }
}

void recompute_domain(LiveSetup& setup) {
  if (setup.curve.segments.empty()) {
    setup.domain_min = 0.0;
    setup.domain_max = 1.0;
    return;
  }
  double xmin = setup.curve.segments.front().control[0].x;
  double xmax = xmin;
  for (const auto& seg : setup.curve.segments) {
    for (int c = 0; c < 3; ++c) {
      xmin = std::min(xmin, seg.control[static_cast<std::size_t>(c)].x);
      xmax = std::max(xmax, seg.control[static_cast<std::size_t>(c)].x);
    }
  }
  setup.domain_min = xmin;
  setup.domain_max = xmax;
}

std::string setup_to_json(const LiveSetup& setup) {
  std::ostringstream out;
  out << "{\n";
  out << "  \"schema\": \"bounce-plugin-setup-v1\",\n";
  out << "  \"gravity\": " << fmt_num(setup.gravity) << ",\n";
  out << "  \"domain_min\": " << fmt_num(setup.domain_min) << ",\n";
  out << "  \"domain_max\": " << fmt_num(setup.domain_max) << ",\n";
  out << "  \"line\": {\n";
  out << "    \"count\": " << setup.line_count << ",\n";
  out << "    \"p0\": [" << fmt_num(setup.line_p0.x) << ", " << fmt_num(setup.line_p0.y)
      << "],\n";
  out << "    \"p1\": [" << fmt_num(setup.line_p1.x) << ", " << fmt_num(setup.line_p1.y)
      << "]\n";
  out << "  },\n";
  out << "  \"curve\": {\n";
  out << "    \"family\": \"piecewise-bezier\",\n";
  out << "    \"segments\": [\n";
  for (std::size_t i = 0; i < setup.curve.segments.size(); ++i) {
    const auto& s = setup.curve.segments[i];
    out << "      {\"kind\": \"quadratic\", \"controls\": [";
    for (int c = 0; c < 3; ++c) {
      if (c) {
        out << ", ";
      }
      out << "[" << fmt_num(s.control[static_cast<std::size_t>(c)].x) << ", "
          << fmt_num(s.control[static_cast<std::size_t>(c)].y) << "]";
    }
    out << "]}";
    if (i + 1 < setup.curve.segments.size()) {
      out << ",";
    }
    out << "\n";
  }
  out << "    ]\n";
  out << "  },\n";
  out << "  \"balls\": [\n";
  for (std::size_t i = 0; i < setup.balls.size(); ++i) {
    const auto& b = setup.balls[i];
    out << "    {\"ball_id\": " << b.ball_id << ", \"x\": " << fmt_num(b.init.x0)
        << ", \"y\": " << fmt_num(b.init.y0) << ", \"vx\": " << fmt_num(b.init.vx)
        << ", \"vy\": " << fmt_num(b.init.vy) << ", \"restitution\": " << fmt_num(b.restitution)
        << "}";
    if (i + 1 < setup.balls.size()) {
      out << ",";
    }
    out << "\n";
  }
  out << "  ]\n";
  out << "}\n";
  return out.str();
}

bool write_setup_json(const LiveSetup& setup, const std::string& path, std::string& error) {
  std::ofstream f(path);
  if (!f) {
    error = "failed to open " + path;
    return false;
  }
  f << setup_to_json(setup);
  if (!f) {
    error = "failed to write " + path;
    return false;
  }
  return true;
}

void LivePlayback::reset(const LiveSetup& setup) {
  setup_ = setup;
  sync_shared_controls(setup_);
  recompute_domain(setup_);
  for (auto& b : setup_.balls) {
    b.init.g = setup_.gravity;
  }
  ball_count_ = std::min(static_cast<int>(setup_.balls.size()), kMaxLiveBalls);
  for (int i = 0; i < ball_count_; ++i) {
    auto& rt = balls_[static_cast<std::size_t>(i)];
    const auto& src = setup_.balls[static_cast<std::size_t>(i)];
    rt.active = {};
    rt.active.ball_id = src.ball_id;
    rt.active.init = src.init;
    rt.active.init.g = setup_.gravity;
    rt.active.restitution = src.restitution;
    rt.active.x_min = src.init.x0;
    rt.active.abs_time = 0.0;
    rt.active.settled = false;
    rt.active.depart_segment = -1;
    rt.active.depart_s = 0.0;
    rt.settle_pos = {};
  }
  sim_time_ = 0.0;
  event_count_ = 0;
  ready_ = ball_count_ > 0 && !setup_.curve.segments.empty();
  next_valid_ = false;
  last_event_ = {};
}

void LivePlayback::seek(double t_abs) {
  if (!ready_) {
    return;
  }
  if (t_abs < sim_time_ - 1e-15) {
    reset(setup_);
  }
  advance_to(t_abs);
}

int LivePlayback::advance_to(double t_abs) {
  if (!ready_) {
    return 0;
  }
  if (t_abs < sim_time_ - 1e-15) {
    reset(setup_);
  }

  int applied = 0;
  // Bound work per UI/audio tick: live next-event, never a bulk precompute tape.
  constexpr int kMaxStepsPerAdvance = 256;
  for (int step_i = 0; step_i < kMaxStepsPerAdvance; ++step_i) {
    int chosen = -1;
    bounce::core::engine::BallCollisionStep chosen_step{};
    double chosen_t_abs = 0.0;
    bool have_candidate = false;

    for (int i = 0; i < ball_count_; ++i) {
      auto& ball = balls_[static_cast<std::size_t>(i)].active;
      if (ball.settled) {
        continue;
      }
      bounce::core::engine::BallCollisionStep step{};
      if (ball.init.vx == 0.0) {
        // Frozen VCA early-outs on vx==0; use closed-form vertical drop instead.
        step = step_vertical_drop_bezier(setup_.curve, ball.init);
      } else {
        const double x_bound = ball.init.vx > 0.0 ? setup_.domain_max : setup_.domain_min;
        step = bounce::core::engine::step_ball_next_collision_bezier(
            setup_.curve, ball.init, ball.x_min, x_bound, ball.depart_segment, ball.depart_s);
      }
      if (!step.found) {
        // Do not teleport to (0,0): park at current ballistic pose.
        auto& rt = balls_[static_cast<std::size_t>(i)];
        const auto p = bounce::core::engine::position_at_time(ball.init, 0.0);
        rt.settle_pos = {p.x, p.y};
        ball.settled = true;
        continue;
      }
      const double t_cand = ball.abs_time + step.t;
      if (!have_candidate ||
          time_less_bezier(t_cand, ball.ball_id, step.segment_index, chosen_t_abs,
                           balls_[static_cast<std::size_t>(chosen)].active.ball_id,
                           chosen_step.segment_index)) {
        chosen = i;
        chosen_step = step;
        chosen_t_abs = t_cand;
        have_candidate = true;
      }
    }

    if (!have_candidate || chosen < 0) {
      break;
    }
    // Horizon: do not apply contacts beyond the caller's clock.
    if (chosen_t_abs > t_abs + 1e-15) {
      next_valid_ = true;
      next_ball_index_ = chosen;
      next_step_ = chosen_step;
      next_event_.t = chosen_t_abs;
      break;
    }

    auto& rt = balls_[static_cast<std::size_t>(chosen)];
    auto& ball = rt.active;
    const auto& segment =
        setup_.curve.segments[static_cast<std::size_t>(chosen_step.segment_index)];
    const double vy_contact = ball.init.vy - ball.init.g * chosen_step.t;

    if (!chosen_step.accepted) {
      ball.init.x0 = chosen_step.x;
      ball.init.y0 = chosen_step.y;
      ball.init.vy = vy_contact;
      ball.x_min = next_x_min(chosen_step.x, ball.init.vx);
      continue;
    }

    const auto n = bounce::core::curve::normal(segment, chosen_step.segment_s);
    const auto reflected =
        reflect_bezier(segment, chosen_step.segment_s, ball.init.vx, vy_contact, ball.restitution);

    bounce::core::events::CollisionEvent event{};
    event.t = chosen_t_abs;
    event.ball_id = ball.ball_id;
    event.s = chosen_step.x;
    event.impact_speed = chosen_step.impact_speed;
    event.normal_x = n.nx;
    event.normal_y = n.ny;
    event.vx = reflected.vx;
    event.seq = event_count_;
    event.schema_version = 1;

    if (bounce::core::engine::should_settle_after_bounce(ball.restitution,
                                                        reflected.normal_speed_out)) {
      ball.settled = true;
      rt.settle_pos = {chosen_step.x, chosen_step.y};
    } else {
      ball.init.x0 = chosen_step.x;
      ball.init.y0 = chosen_step.y;
      ball.init.vx = reflected.vx;
      ball.init.vy = reflected.vy;
      ball.abs_time = chosen_t_abs;
      ball.x_min = next_x_min(chosen_step.x, ball.init.vx);
      ball.depart_segment = chosen_step.segment_index;
      ball.depart_s = chosen_step.segment_s;
    }

    last_event_ = event;
    ++event_count_;
    ++applied;
    next_valid_ = false;
  }

  sim_time_ = t_abs;
  return applied;
}

bool LivePlayback::peek_next_event_time(double& t_out) const {
  if (!ready_ || !next_valid_) {
    return false;
  }
  t_out = next_event_.t;
  return true;
}

LiveBallPose LivePlayback::pose(int ball_index, double t_abs) const {
  LiveBallPose out{};
  if (ball_index < 0 || ball_index >= ball_count_) {
    return out;
  }
  const auto& rt = balls_[static_cast<std::size_t>(ball_index)];
  if (rt.active.settled) {
    out.settled = true;
    out.pos = rt.settle_pos;
    return out;
  }
  const double dt = t_abs - rt.active.abs_time;
  const auto p = bounce::core::engine::position_at_time(rt.active.init, dt);
  out.pos = {p.x, p.y};
  return out;
}

} // namespace bounce::plugin
