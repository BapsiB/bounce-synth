// SPDX-License-Identifier: GPL-3.0-only
#include "single_balls.hpp"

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
  adjust_line(s, line, delta);
  if (erase) {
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
  LiveBallSpec b = s.balls[static_cast<std::size_t>(ball)];
  b.single = true;
  b.init.x0 = at.x;
  b.init.y0 = at.y;
  b.init.vx = 0.0;
  b.init.vy = 0.0;
  b.init.g = s.gravity;
  s.balls.push_back(b);
  int line = 0;
  while (ball >= s.ballLine(line).count && line + 1 < s.lineCount()) {
    ball -= s.ballLine(line++).count;
  }
  adjust_line(s, line, -1);
  regenerate_line_balls(s); // the single balls kept in order, the new one last
  out_ball = static_cast<int>(s.balls.size()) - 1;
  return BallEditResult::Done;
}

BallEditResult return_to_line(LiveSetup& s, int ball, int line) {
  if (line < 0 || line >= s.lineCount()) {
    return BallEditResult::NotOnLine;
  }
  if (!is_single(s, ball)) {
    return BallEditResult::NotSingle;
  }
  if (!s.spare_singles.empty()) {
    return BallEditResult::SparesWait;
  }
  s.balls.erase(s.balls.begin() + ball);
  adjust_line(s, line, 1);
  regenerate_line_balls(s);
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
  auto& init = s.balls[static_cast<std::size_t>(ball)].init;
  if (same(init.x0, at.x) && same(init.y0, at.y)) {
    return BallEditResult::Unchanged;
  }
  init.x0 = at.x;
  init.y0 = at.y;
  return BallEditResult::Done;
}

BallEditResult throw_single(LiveSetup& s, int ball, Vec2 v) {
  if (!is_single(s, ball)) {
    return BallEditResult::NotSingle;
  }
  auto& init = s.balls[static_cast<std::size_t>(ball)].init;
  if (same(init.vx, v.x) && same(init.vy, v.y)) {
    return BallEditResult::Unchanged;
  }
  init.vx = v.x;
  init.vy = v.y;
  return BallEditResult::Done;
}

Vec2 throw_tip(const LiveBallSpec& b) {
  return {b.init.x0 + b.init.vx * kThrowArrowSeconds, b.init.y0 + b.init.vy * kThrowArrowSeconds};
}

Vec2 throw_from_tip(const LiveBallSpec& b, Vec2 tip) {
  return {(tip.x - b.init.x0) / kThrowArrowSeconds, (tip.y - b.init.y0) / kThrowArrowSeconds};
}

FirstFlight first_flight(const LiveSetup& s, int ball, double g) {
  FirstFlight out;
  if (ball < 0 || ball >= static_cast<int>(s.balls.size()) || !(g > 0.0)) {
    return out;
  }
  LiveSetup one = s;
  one.gravity = g;
  one.balls = {s.balls[static_cast<std::size_t>(ball)]};
  one.balls.front().ball_id = 0;
  one.balls.front().init.g = g;
  one.spare_singles.clear();
  one.extra_lines.clear();
  one.line_count = one.balls.front().single ? 0 : 1;
  LivePlayback pb;
  pb.reset(one);
  pb.advance_to(0.0); // solves the first contact and keeps it as the next one ahead
  double t = 0.0;
  if (!pb.peek_next_event_time(t) || !std::isfinite(t)) {
    return out;
  }
  out.hit = true;
  out.t = t;
  const auto at = bounce::core::engine::position_at_time(one.balls.front().init, t);
  out.at = {at.x, at.y};
  return out;
}

} // namespace bounce::plugin
