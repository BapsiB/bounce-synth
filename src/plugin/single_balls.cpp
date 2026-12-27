// SPDX-License-Identifier: GPL-3.0-only
#include "single_balls.hpp"

#include "curve_roll.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>

namespace bounce::plugin {

using bounce::core::curve::Vec2;

namespace {
// Equal values (written without ==: -Wfloat-equal).
bool same(double a, double b) { return !(a < b) && !(b < a); }

void renumber(LiveSetup& s) {
  for (std::size_t i = 0; i < s.balls.size(); ++i) {
    s.balls[i].ball_id = static_cast<int>(i);
  }
}

// Keep per-ball motion with its line slot when an earlier line changes size.
int line_end(const LiveSetup& s, int index) {
  int end = 0;
  for (int i = 0; i <= index; ++i) {
    end += s.ballLine(i).count;
  }
  return end;
}

// Explicit edits start with the counts currently visible, even after automation.
void adjust_line(LiveSetup& s, int index, int delta) {
  int left = s.line_count;
  int i = 1;
  for (auto& line : s.extra_lines) {
    line.count = std::min(line.count, left);
    left -= line.count;
    if (i++ == index) {
      line.count += delta;
    }
  }
  s.line_count += delta;
}

// The balls of line `line`: [first, first + count).
struct LineRange {
  int first = 0;
  int count = 0;
};
LineRange line_range(const LiveSetup& s, int line) {
  const int end = line_end(s, line);
  const int count = s.ballLine(line).count;
  return {end - count, count};
}

// The line holding line ball `ball` (0 when there is none).
int line_holding(const LiveSetup& s, int ball) {
  int line = 0;
  while (ball >= s.ballLine(line).count && line + 1 < s.lineCount()) {
    ball -= s.ballLine(line++).count;
  }
  return line;
}

// Every ball of the line given the spot it sits at, so that the line's count can change
// without moving it.
void hold_line(LiveSetup& s, int line) {
  const auto r = line_range(s, line);
  for (int i = 0; i < r.count; ++i) {
    auto& m = s.balls[static_cast<std::size_t>(r.first + i)].motion;
    if (m.line_t < 0.0) {
      m.line_t = BallLine::arranged_t(i, r.count);
    }
  }
}

// A spot that is the ball's arranged slot is no spot of its own: the line, arranged again,
// spreads as before when its count changes.
void settle_line(LiveSetup& s, int line) {
  const auto r = line_range(s, line);
  for (int i = 0; i < r.count; ++i) {
    auto& m = s.balls[static_cast<std::size_t>(r.first + i)].motion;
    if (m.line_t >= 0.0 && same(m.line_t, BallLine::arranged_t(i, r.count))) {
      m.line_t = kArrangedOnLine;
    }
  }
}

BallEditResult can_add(const LiveSetup& s) {
  if (!s.spare_singles.empty()) {
    return BallEditResult::SparesWait;
  }
  return s.balls.size() < kMaxLiveBalls ? BallEditResult::Done : BallEditResult::Full;
}
} // namespace

BallEditResult add_ball_line(LiveSetup& s, Vec2 a, Vec2 b) {
  if (s.lineCount() >= kMaxLiveBalls) {
    return BallEditResult::Full;
  }
  if (const auto why = can_add(s); why != BallEditResult::Done) {
    return why;
  }
  s.extra_lines.push_back({a, b, 0});
  adjust_line(s, s.lineCount() - 1, 1);
  regenerate_line_balls(s);
  return BallEditResult::Done;
}

BallEditResult change_line_balls(LiveSetup& s, int line, int delta, bool remove_empty) {
  if (line < 0 || line >= s.lineCount()) {
    return BallEditResult::Unchanged;
  }
  const int count = s.ballLine(line).count;
  if (delta > 0) {
    if (const auto why = can_add(s); why != BallEditResult::Done) {
      return why;
    }
  }
  const int total = static_cast<int>(s.balls.size());
  delta = std::clamp(delta, std::max(-count, kMinLiveBalls - total), kMaxLiveBalls - total);
  const bool erase = remove_empty && line > 0 && count + delta == 0;
  if (delta == 0 && !erase) {
    return count > 0 && total == 1 ? BallEditResult::LastBall : BallEditResult::Unchanged;
  }
  const auto end = s.balls.begin() + line_end(s, line);
  if (delta > 0) {
    s.balls.insert(end, static_cast<std::size_t>(delta), LiveBallSpec{});
  } else {
    s.balls.erase(end + delta, end);
  }
  adjust_line(s, line, delta);
  if (erase) {
    s.extra_lines.erase(s.extra_lines.begin() + (line - 1));
  }
  regenerate_line_balls(s);
  return BallEditResult::Done;
}

BallEditResult remove_ball_line(LiveSetup& s, int line) {
  if (line < 0 || line >= s.lineCount()) {
    return BallEditResult::Unchanged;
  }
  if (s.lineCount() == 1) {
    return BallEditResult::LastLine;
  }
  const auto r = line_range(s, line);
  if (static_cast<int>(s.balls.size()) - r.count < kMinLiveBalls) {
    return BallEditResult::LastBall;
  }
  const auto first = s.balls.begin() + r.first;
  s.balls.erase(first, first + r.count);
  adjust_line(s, line, -r.count);
  if (line == 0) {
    // The next line becomes the first: its ends are the setup's own ball line now.
    s.line_p0 = s.extra_lines.front().p0;
    s.line_p1 = s.extra_lines.front().p1;
    s.extra_lines.erase(s.extra_lines.begin());
  } else {
    s.extra_lines.erase(s.extra_lines.begin() + (line - 1));
  }
  regenerate_line_balls(s);
  return BallEditResult::Done;
}

void reset_balls(LiveSetup& s) {
  const LiveSetup defaults{};
  s.line_p0 = defaults.line_p0;
  s.line_p1 = defaults.line_p1;
  s.extra_lines.clear();
  s.spare_singles.clear();
  s.line_count = static_cast<int>(s.balls.size());
  s.balls.clear();
  regenerate_line_balls(s);
}

BallEditResult take_off_line(LiveSetup& s, int ball, Vec2 at, int& out_ball) {
  out_ball = -1;
  if (!is_line_ball(s, ball)) {
    return BallEditResult::NotOnLine;
  }
  const int line = line_holding(s, ball);
  hold_line(s, line); // the others stay where they are
  LiveBallSpec b = s.balls[static_cast<std::size_t>(ball)];
  b.single = true;
  b.init.x0 = at.x;
  b.init.y0 = at.y;
  b.init.vx = 0.0;
  b.init.vy = 0.0;
  b.init.g = s.gravity;
  b.motion.line_t = kArrangedOnLine;
  s.balls.erase(s.balls.begin() + ball);
  s.balls.push_back(b);
  adjust_line(s, line, -1);
  settle_line(s, line);
  regenerate_line_balls(s); // the single balls kept in order, the new one last
  out_ball = static_cast<int>(s.balls.size()) - 1;
  return BallEditResult::Done;
}

double line_spot(const LiveSetup& s, int ball) {
  if (!is_line_ball(s, ball)) {
    return kArrangedOnLine;
  }
  const double own = s.balls[static_cast<std::size_t>(ball)].motion.line_t;
  if (own >= 0.0) {
    return std::min(own, 1.0);
  }
  const int line = line_holding(s, ball);
  const auto r = line_range(s, line);
  return BallLine::arranged_t(ball - r.first, r.count);
}

int line_of_ball(const LiveSetup& s, int ball) {
  return is_line_ball(s, ball) ? line_holding(s, ball) : -1;
}

int first_ball_of_line(const LiveSetup& s, int line) {
  return line >= 0 && line < s.lineCount() ? line_range(s, line).first : -1;
}

int return_slot(const LiveSetup& s, int line, double t) {
  if (line < 0 || line >= s.lineCount()) {
    return 0;
  }
  const auto r = line_range(s, line);
  int k = 0;
  for (int i = 0; i < r.count; ++i) {
    k += line_spot(s, r.first + i) <= t ? 1 : 0; // after a ball at the same spot
  }
  return k;
}

double return_arranged_spot(const LiveSetup& s, int line, double t) {
  if (line < 0 || line >= s.lineCount()) {
    return 0.5;
  }
  return BallLine::arranged_t(return_slot(s, line, t), s.ballLine(line).count + 1);
}

BallEditResult return_to_line(LiveSetup& s, int ball, int line, double t) {
  if (line < 0 || line >= s.lineCount()) {
    return BallEditResult::NotOnLine;
  }
  if (!is_single(s, ball)) {
    return BallEditResult::NotSingle;
  }
  if (!s.spare_singles.empty()) {
    return BallEditResult::SparesWait;
  }
  t = std::isfinite(t) ? std::clamp(t, 0.0, 1.0) : 0.5;
  const int k = return_slot(s, line, t); // among the line's balls, in the order of their spots
  hold_line(s, line); // the others stay where they are
  const auto motion = s.balls[static_cast<std::size_t>(ball)].motion;
  s.balls.erase(s.balls.begin() + ball); // a single ball: after every line's
  LiveBallSpec slot;
  slot.motion = motion;
  slot.motion.line_t = t;
  s.balls.insert(s.balls.begin() + line_range(s, line).first + k, slot);
  adjust_line(s, line, 1);
  settle_line(s, line);
  regenerate_line_balls(s);
  return BallEditResult::Done;
}

BallEditResult add_single(LiveSetup& s, Vec2 at, int& out_ball) {
  out_ball = -1;
  if (const auto why = can_add(s); why != BallEditResult::Done) {
    return why;
  }
  LiveBallSpec b{};
  b.single = true;
  b.ball_id = static_cast<int>(s.balls.size());
  b.init.x0 = at.x;
  b.init.y0 = at.y;
  b.init.vx = 0.0;
  b.init.vy = 0.0;
  b.init.g = s.gravity;
  s.balls.push_back(b);
  out_ball = b.ball_id;
  return BallEditResult::Done;
}

BallEditResult remove_single(LiveSetup& s, int ball) {
  if (!is_single(s, ball)) {
    return BallEditResult::NotSingle;
  }
  if (s.balls.size() <= 1) {
    return BallEditResult::LastBall;
  }
  s.balls.erase(s.balls.begin() + ball);
  renumber(s); // the line's keep their places: only the ids after it move
  return BallEditResult::Done;
}

BallEditResult move_single(LiveSetup& s, int ball, Vec2 at) {
  if (!is_single(s, ball)) {
    return BallEditResult::NotSingle;
  }
  auto& b = s.balls[static_cast<std::size_t>(ball)];
  auto& init = b.init;
  if (same(init.x0, at.x) && same(init.y0, at.y) && !b.on_curve) {
    return BallEditResult::Unchanged;
  }
  init.x0 = at.x;
  init.y0 = at.y;
  b.on_curve = false;
  return BallEditResult::Done;
}

BallEditResult throw_single(LiveSetup& s, int ball, Vec2 v) {
  if (!is_single(s, ball)) {
    return BallEditResult::NotSingle;
  }
  auto& b = s.balls[static_cast<std::size_t>(ball)];
  auto& init = b.init;
  if (b.on_curve) {
    const auto at = nearest_curve_point(s.curve, {init.x0, init.y0});
    if (at.found) {
      v = along_tangent(v, at.tangent);
    }
  }
  if (same(init.vx, v.x) && same(init.vy, v.y)) {
    return BallEditResult::Unchanged;
  }
  init.vx = v.x;
  init.vy = v.y;
  return BallEditResult::Done;
}

BallEditResult put_on_curve(LiveSetup& s, int ball, Vec2 at) {
  if (!is_single(s, ball)) {
    return BallEditResult::NotSingle;
  }
  auto point = nearest_curve_point(s.curve, at);
  if (!can_sit(point)) {
    return BallEditResult::NotOnLine;
  }
  if (point.distance <= 1e-9) {
    point.at = at; // already a point of the line (one found at an exact x, say): kept as given
  }
  auto& b = s.balls[static_cast<std::size_t>(ball)];
  Vec2 v{b.init.vx, b.init.vy};
  const double across = v.x * point.tangent.y - v.y * point.tangent.x;
  if (std::fabs(across) > 1e-12 * std::hypot(v.x, v.y)) {
    v = along_tangent(v, point.tangent); // a throw already along the line is kept as it is
  }
  if (b.on_curve && same(b.init.x0, point.at.x) && same(b.init.y0, point.at.y) &&
      same(b.init.vx, v.x) && same(b.init.vy, v.y)) {
    return BallEditResult::Unchanged;
  }
  b.on_curve = true;
  b.init.x0 = point.at.x;
  b.init.y0 = point.at.y;
  b.init.vx = v.x;
  b.init.vy = v.y;
  return BallEditResult::Done;
}

BallEditResult free_from_curve(LiveSetup& s, int ball) {
  if (!is_single(s, ball)) {
    return BallEditResult::NotSingle;
  }
  auto& b = s.balls[static_cast<std::size_t>(ball)];
  if (!b.on_curve) {
    return BallEditResult::Unchanged;
  }
  b.on_curve = false;
  return BallEditResult::Done;
}

Vec2 throw_tip(const LiveBallSpec& b) {
  return {b.init.x0 + b.init.vx * kThrowArrowSeconds, b.init.y0 + b.init.vy * kThrowArrowSeconds};
}

Vec2 throw_from_tip(const LiveBallSpec& b, Vec2 tip) {
  return {(tip.x - b.init.x0) / kThrowArrowSeconds, (tip.y - b.init.y0) / kThrowArrowSeconds};
}

FirstFlight first_flight(const LiveSetup& s, int ball, double g) {
  if (ball < 0 || ball >= static_cast<int>(s.balls.size()) || !(g > 0.0)) {
    return {};
  }
  const auto& launch = s.balls[static_cast<std::size_t>(ball)];
  g = launch.motion.gravity_for(g);
  return bounce::live::first_flight(
      {s.curve, g, {{launch.ball_id, launch.init, launch.restitution}}}, 0, g);
}

} // namespace bounce::plugin
