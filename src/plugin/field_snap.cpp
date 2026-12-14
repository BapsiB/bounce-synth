// SPDX-License-Identifier: GPL-3.0-only
#include "field_snap.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>

namespace bounce::plugin {

namespace {

// Equal values (written without ==: -Wfloat-equal).
bool same(double a, double b) { return !(a < b) && !(b < a); }

constexpr double kCatchPx = 6.0; // as the loop snap's
constexpr double kHoldPx = 9.0;
// A fraction is offered only this far from every simpler one.
constexpr double kFractionRoomPx = 8.0;

struct Fraction {
  int n = 0;
  int d = 1;
  double value() const { return static_cast<double>(n) / d; }
};
// The simplest first.
constexpr Fraction kLoopFractions[] = {{0, 1}, {1, 2}, {1, 3}, {2, 3}, {1, 4}, {3, 4}};
// No thirds of a beat: they would lie 4 px from the quarters.
constexpr Fraction kBeatFractions[] = {{0, 1}, {1, 2}, {1, 4}, {3, 4}};

// A straight-up throw at `vy` from `h` above the line it bounces on: the gravity at which a
// bounce lasts `seconds`. (It lands at v, v² = vy² + 2 g h, and is back after 2 v / g.)
double gravity_of_bounce(double h, double vy, double seconds) {
  const double p2 = seconds * seconds;
  return (4.0 * h + 2.0 * std::sqrt(4.0 * h * h + p2 * vy * vy)) / p2;
}

std::string loop_words(int hits) {
  return "loop of " + std::to_string(hits) + (hits == 1 ? " hit" : " hits");
}

// "1/3 loop later", "1 1/2 beats earlier", "2 loops later", "no shift".
std::string shift_words(int whole, Fraction part, bool later, const char* unit) {
  if (whole == 0 && part.n == 0) {
    return "no shift";
  }
  std::string out = whole > 0 ? std::to_string(whole) : "";
  if (part.n > 0) {
    out += (whole > 0 ? " " : "") + std::to_string(part.n) + "/" + std::to_string(part.d);
  }
  out += std::string(" ") + unit + (whole > 1 || (whole == 1 && part.n > 0) ? "s" : "");
  return out + (later ? " later" : " earlier");
}

} // namespace

double field_rate(BallField f) {
  switch (f) {
  case BallField::Gravity:
    return 0.01;
  case BallField::X:
  case BallField::Y:
    return 0.0125; // 80 px a unit: the paper's own, across
  case BallField::Vx:
  case BallField::Vy:
    return 0.025; // half as fast as the paper's arrow
  case BallField::Shift:
    return 0.02; // 50 px a beat
  }
  return 1.0;
}

double field_value(BallField f, double start, double px, double unit) {
  if (same(px, 0.0)) {
    return start;
  }
  const double rate = field_rate(f);
  const bool gravity = f == BallField::Gravity;
  double v = gravity ? start * std::pow(1.0 + rate, px) : start + px * rate;
  const double step = (gravity ? std::abs(v) * rate : rate) / unit; // a pixel's, as shown
  const int decimals = std::clamp(static_cast<int>(std::ceil(-std::log10(step))), 0, 4);
  const double tens = std::pow(10.0, decimals);
  v = std::round(v / unit * tens) / tens * unit;
  if (gravity) {
    return std::clamp(v, kMinBallGravity, kMaxBallGravity);
  }
  return f == BallField::Shift ? std::clamp(v, -kMaxShiftBeats, kMaxShiftBeats) : v;
}

double main_pulse_seconds(const LiveSetup& s, double g, double beats_per_second, bool* beat) {
  const auto ref = tempo_lock_reference(s);
  const bool measured = ref.ok() && ref.height > 0.0 && g > 0.0;
  if (beat != nullptr) {
    *beat = !measured;
  }
  if (measured) {
    return 2.0 * std::sqrt(2.0 * ref.height / g);
  }
  return beats_per_second > 0.0 ? 1.0 / beats_per_second : 0.0;
}

void FieldSnapper::reset() {
  loops_.reset();
  known_ = false;
  path_ = {};
  holding_ = false;
}

FieldSnap FieldSnapper::snap(const LiveSetup& s, int ball, BallField f, double asked, double g,
                             double beats_per_second) {
  FieldSnap out;
  out.value = asked;
  if (ball < 0 || ball >= static_cast<int>(s.balls.size())) {
    return out;
  }
  const auto& spec = s.balls[static_cast<std::size_t>(ball)];
  if (f == BallField::Gravity || f == BallField::Shift) {
    if (!known_) {
      path_ = preview_path(s, ball, g);
      gravity_ = spec.motion.gravity_for(g);
      known_ = true;
    }
    return f == BallField::Gravity ? snap_gravity(s, ball, asked, g, beats_per_second)
                                   : snap_shift(asked, beats_per_second);
  }
  const bool across = f == BallField::X || f == BallField::Vx;
  const bool speed = f == BallField::Vx || f == BallField::Vy;
  LoopAsk ask;
  ask.drag = speed ? (across ? LoopDrag::ThrowX : LoopDrag::ThrowY)
                   : (across ? LoopDrag::PlaceX : LoopDrag::PlaceY);
  ask.a = across ? asked : (speed ? spec.init.vx : spec.init.x0);
  ask.b = across ? (speed ? spec.init.vy : spec.init.y0) : asked;
  ask.px_per_a = ask.px_per_b = 1.0 / field_rate(f);
  const auto r = loops_.snap(s, ball, g, ask);
  out.more = r.more;
  out.previews = r.previews;
  if (r.found) {
    out.found = true;
    out.value = across ? r.a : r.b;
    out.words = loop_words(r.loop_hits);
    out.distance_px = r.distance_px;
    out.held = r.held;
  }
  return out;
}

FieldSnap FieldSnapper::snap_gravity(const LiveSetup& s, int ball, double asked, double g,
                                     double beats_per_second) {
  FieldSnap out;
  out.value = asked;
  const auto& spec = s.balls[static_cast<std::size_t>(ball)];
  const auto& init = spec.init;
  const bool rest = same(init.vx, 0.0) && same(init.vy, 0.0);
  const bool upright = same(init.vx, 0.0) && path_.loop_hits() == 1;
  const double px_per_ln = 1.0 / std::log1p(field_rate(BallField::Gravity));
  if (!same(spec.restitution, 1.0) || !(asked > 0.0) || (rest && !path_.closed())) {
    return out;
  }
  if (!rest && !upright) {
    LoopAsk ask;
    ask.drag = LoopDrag::Gravity;
    ask.a = std::log(asked);
    ask.px_per_a = px_per_ln;
    const auto r = loops_.snap(s, ball, g, ask);
    out.more = r.more;
    out.previews = r.previews;
    const double value = std::exp(r.a); // as the search flew it
    if (r.found && value >= kMinBallGravity && value <= kMaxBallGravity) {
      out.found = true;
      out.value = value;
      out.words = loop_words(r.loop_hits);
      out.distance_px = r.distance_px;
      out.held = r.held;
    }
    return out;
  }
  // The path is closed at any gravity: the one that gives the loop the length asked.
  bool beat = false;
  const double pulse = main_pulse_seconds(s, g, beats_per_second, &beat);
  const double loop = path_.loop_seconds();
  if (!(pulse > 0.0) || !(loop > 0.0)) {
    return out;
  }
  // How far above its landing an upright throw starts, from its bounce as flown.
  const double landing = 0.5 * loop * gravity_;
  const double h = 0.5 * (landing * landing - init.vy * init.vy) / gravity_;
  double nearest = std::numeric_limits<double>::infinity();
  for (const auto& ratio : kPulseRatios) {
    const double seconds = pulse * ratio.q / ratio.p;
    const double value =
        rest ? gravity_ * (loop / seconds) * (loop / seconds) : gravity_of_bounce(h, init.vy, seconds);
    if (!(value >= kMinBallGravity && value <= kMaxBallGravity)) {
      continue;
    }
    const double px = std::abs(std::log(value / asked)) * px_per_ln;
    const bool held = holding_ && same(value, held_);
    if (px < nearest && px <= (held ? kHoldPx : kCatchPx)) {
      nearest = px;
      out.found = true;
      out.value = value;
      out.held = held;
      out.distance_px = px;
      out.words = std::to_string(ratio.p) + " : " + std::to_string(ratio.q) +
                  (beat ? " with the beat" : " with the main pulse");
    }
  }
  holding_ = out.found;
  held_ = out.value;
  return out;
}

FieldSnap FieldSnapper::snap_shift(double asked, double beats_per_second) {
  FieldSnap out;
  out.value = asked;
  const bool loops = path_.closed() && beats_per_second > 0.0;
  const double unit = loops ? path_.loop_seconds() * beats_per_second : 1.0; // beats
  const double unit_px = unit / field_rate(BallField::Shift);
  if (!(unit_px >= kFractionRoomPx)) {
    return out; // a loop too short to be picked by hand
  }
  // The fractions with room to spare, the simplest first, round from one whole to the next.
  const auto all = loops ? std::span<const Fraction>(kLoopFractions)
                         : std::span<const Fraction>(kBeatFractions);
  std::vector<Fraction> offered;
  double gap = unit_px; // between the closest two
  for (const auto& f : all) {
    double room = unit_px;
    for (const auto& simpler : offered) {
      const double d = std::abs(f.value() - simpler.value());
      room = std::min(room, std::min(d, 1.0 - d) * unit_px);
    }
    if (room >= kFractionRoomPx) {
      offered.push_back(f);
      gap = std::min(gap, room);
    }
  }
  const double reach = std::min(kCatchPx, gap / 3.0);
  const double size = std::abs(asked);
  const int below = static_cast<int>(std::floor(size / unit));
  double nearest = std::numeric_limits<double>::infinity();
  for (int whole = std::max(0, below - 1); whole <= below + 1; ++whole) {
    for (const auto& f : offered) {
      const double value = unit * (static_cast<double>(whole) * f.d + f.n) / f.d;
      if (value > kMaxShiftBeats) {
        continue;
      }
      const bool zero = whole == 0 && f.n == 0;
      const double signed_value = asked < 0.0 && !zero ? -value : value;
      const double px = std::abs(value - size) / field_rate(BallField::Shift);
      const bool held = holding_ && same(signed_value, held_);
      if (px < nearest && px <= (held ? reach * (kHoldPx / kCatchPx) : reach)) {
        nearest = px;
        out.found = true;
        out.value = signed_value;
        out.held = held;
        out.distance_px = px;
        out.words = shift_words(whole, f, asked > 0.0, loops ? "loop" : "beat");
      }
    }
  }
  holding_ = out.found;
  held_ = out.value;
  return out;
}

} // namespace bounce::plugin
