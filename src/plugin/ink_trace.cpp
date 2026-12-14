// SPDX-License-Identifier: GPL-3.0-only
#include "ink_trace.hpp"

#include <algorithm>
#include <cmath>

namespace bounce::plugin::ink {

namespace {

// Flights one frame can hand over: one per hit and one per ball, with room to spare (the
// editor passes at most 1024 hits and 100 balls). Past it a flight is not printed.
constexpr int kSpanCap = 4096;

bool finite3(double a, double b, double c) noexcept {
  return std::isfinite(a) && std::isfinite(b) && std::isfinite(c);
}

// Whether any device pixel a trace grain at (x, y) canvas px would touch already holds
// kTraceMaxInk: then it is not laid, so no pixel gets past kTraceMaxInk by more than one
// grain's ink. The pixels as InkBuffer::stamp() covers them (a superset at the edges).
bool full_under(const InkBuffer& buffer, double x, double y, double k, int pw, int ph) noexcept {
  const double half = kTraceGrain * 0.5;
  const int x0 = std::max(0, static_cast<int>(std::floor((x - half) * k)));
  const int x1 = std::min(pw - 1, static_cast<int>(std::floor((x + half) * k)));
  const int y0 = std::max(0, static_cast<int>(std::floor((y - half) * k)));
  const int y1 = std::min(ph - 1, static_cast<int>(std::floor((y + half) * k)));
  for (int py = y0; py <= y1; ++py) {
    for (int px = x0; px <= x1; ++px) {
      if (buffer.count(px, py) >= kTraceMaxInk) {
        return true;
      }
    }
  }
  return false;
}

} // namespace

OrbitTrace::OrbitTrace() {
  x_.assign(static_cast<std::size_t>(kTraceCap), 0.0f);
  y_.assign(static_cast<std::size_t>(kTraceCap), 0.0f);
  spans_.assign(static_cast<std::size_t>(kSpanCap), Span{});
}

void OrbitTrace::forget() noexcept {
  head_ = 0;
  len_ = 0;
  to_lift_ = 0;
}

void OrbitTrace::pop(InkBuffer& buffer) noexcept {
  const auto i = static_cast<std::size_t>(head_);
  buffer.stamp(x_[i], y_[i], kTraceGrain, -1, kTraceShare);
  head_ = (head_ + 1) % kTraceCap;
  --len_;
  if (to_lift_ > 0) {
    --to_lift_;
  }
}

void OrbitTrace::drop(InkBuffer& buffer) noexcept {
  while (len_ > 0) {
    pop(buffer);
  }
  to_lift_ = 0;
}

void OrbitTrace::lift_old(InkBuffer& buffer) noexcept {
  for (int k = 0; k < kTraceLiftPerFrame && to_lift_ > 0; ++k) {
    pop(buffer);
  }
}

// Ball `ball` was at (x, y) at time t: the flight from its last known place to here is one
// span to print. A place older than the last one known is ignored.
void OrbitTrace::reach(int ball, double t, double x, double y, double gravity) {
  Point& p = last_[static_cast<std::size_t>(ball)];
  if (!finite3(t, x, y)) {
    p.on = false;
    return;
  }
  if (p.on && t < p.t) {
    return;
  }
  if (p.on && t > p.t && n_spans_ < kSpanCap) {
    spans_[static_cast<std::size_t>(n_spans_++)] =
        {p, {true, t, x, y}, std::isfinite(gravity) ? gravity : 0.0};
  }
  p = {true, t, x, y};
}

void OrbitTrace::update(InkBuffer& buffer, const View& view, const Motion& motion,
                        const BallSpot* balls, int count, const Strike* strikes, int n_strikes) {
  last_laid_ = 0;
  n_spans_ = 0;
  count = balls != nullptr ? std::max(0, count) : 0;
  n_strikes = strikes != nullptr ? std::max(0, n_strikes) : 0;

  if (!motion.trace) {
    to_lift_ = len_; // the whole trace goes, a few frames' worth at a time
    for (auto& p : last_) {
      p.on = false;
    }
    was_live_ = false;
    lift_old(buffer);
    return;
  }

  if (motion.live) {
    if (static_cast<int>(last_.size()) < count) {
      last_.resize(static_cast<std::size_t>(count)); // the first time a ball index is used
    }
    if (!has_run_ || motion.run != run_ || count != run_count_) {
      // Another program, or another number of balls: another picture. The old trace goes.
      to_lift_ = len_;
      has_run_ = true;
      run_ = motion.run;
      run_count_ = count;
      was_live_ = false;
    }
    if (!was_live_ || motion.leg != leg_ || !std::isfinite(motion.t) || motion.t < last_t_ ||
        motion.t - last_t_ > kTraceMaxGap) {
      // A restart, a jump back, or too long since the last frame: nothing joins up.
      for (auto& p : last_) {
        p.on = false;
      }
    }
    // The places known since the last frame, in order of time for each ball: the hits up to
    // the frame's time, the balls at it, then hits already past it (the audio thread may
    // have run on between the two reads).
    for (int i = 0; i < n_strikes; ++i) {
      const Strike& h = strikes[i];
      if (h.ball >= 0 && h.ball < count && h.t <= motion.t) {
        reach(h.ball, h.t, h.x, h.y, h.gravity);
      }
    }
    for (int i = 0; i < count; ++i) {
      if (balls[i].settled) {
        last_[static_cast<std::size_t>(i)].on = false; // at rest: no flight to print
      } else {
        reach(i, motion.t, balls[i].x, balls[i].y,
              balls[i].gravity > 0.0 ? balls[i].gravity : motion.gravity);
      }
    }
    for (int i = 0; i < n_strikes; ++i) {
      const Strike& h = strikes[i];
      if (h.ball >= 0 && h.ball < count && h.t > motion.t) {
        reach(h.ball, h.t, h.x, h.y, h.gravity);
      }
    }
    for (std::size_t i = static_cast<std::size_t>(count); i < last_.size(); ++i) {
      last_[i].on = false;
    }
    leg_ = motion.leg;
    last_t_ = std::isfinite(motion.t) ? motion.t : 0.0;
    was_live_ = std::isfinite(motion.t);
  } else {
    was_live_ = false; // stopped: the trace stays; the next start does not join on
  }

  lift_old(buffer);
  if (n_spans_ > 0) {
    lay(buffer, view);
  }
}

// Each span is one free flight: the parabola through its two places in the time between
// them. Grains are laid along it about kTraceStep px apart (further when the frame has more
// arc than kTraceGrainsPerFrame grains cover), each at a random point of its stretch.
void OrbitTrace::lay(InkBuffer& buffer, const View& view) {
  if (!(view.width > 0.0) || !(view.height > 0.0) || !(view.x_max > view.x_min) ||
      !(view.y_max > view.y_min)) {
    return;
  }
  const double kx = view.width / (view.x_max - view.x_min);
  const double ky = view.height / (view.y_max - view.y_min);
  const double k = buffer.density();
  const int pw = buffer.device_width();
  const int ph = buffer.device_height();
  // The arc's length in canvas px, at most: its chord and twice its sag.
  auto length = [&](const Span& s) {
    const double d = s.b.t - s.a.t;
    return std::hypot((s.b.x - s.a.x) * kx, (s.b.y - s.a.y) * ky) +
           std::abs(s.gravity) * ky * d * d / 4.0;
  };
  double total = 0.0;
  for (int i = 0; i < n_spans_; ++i) {
    const double l = length(spans_[static_cast<std::size_t>(i)]);
    total += std::isfinite(l) ? l : 0.0;
  }
  const double step = std::max(kTraceStep, total / kTraceGrainsPerFrame);
  auto gauss = [this] { return (rng_.next() + rng_.next() + rng_.next() - 1.5) * 2.0; };

  for (int i = 0; i < n_spans_; ++i) {
    const Span& s = spans_[static_cast<std::size_t>(i)];
    const double g = s.gravity;
    const double l = length(s);
    if (!std::isfinite(l)) {
      continue;
    }
    const int n = static_cast<int>(std::min<double>(std::ceil(l / step), kTraceGrainsPerFrame));
    const double d = s.b.t - s.a.t;
    const double vx = (s.b.x - s.a.x) / d;
    const double vy = (s.b.y - s.a.y) / d + 0.5 * g * d;
    for (int j = 0; j < n; ++j) {
      const double u = d * (j + rng_.next()) / n;
      const double wx = s.a.x + vx * u;
      const double wy = s.a.y + vy * u - 0.5 * g * u * u;
      const double X = view.sx(wx) + gauss() * kTraceScatter;
      const double Y = view.sy(wy) - kPebbleRadius + gauss() * kTraceScatter; // the centre
      if (!(X >= 0.0 && X < view.width && Y >= 0.0 && Y < view.height)) {
        continue; // off the paper (or not a number)
      }
      if (full_under(buffer, X, Y, k, pw, ph)) {
        continue; // the figure is saturated here
      }
      if (len_ == kTraceCap) {
        pop(buffer); // the oldest grain makes room
      }
      const auto at = static_cast<std::size_t>((head_ + len_) % kTraceCap);
      x_[at] = static_cast<float>(X);
      y_[at] = static_cast<float>(Y);
      ++len_;
      buffer.stamp(x_[at], y_[at], kTraceGrain, 1, kTraceShare);
      ++last_laid_;
    }
  }
}

} // namespace bounce::plugin::ink
