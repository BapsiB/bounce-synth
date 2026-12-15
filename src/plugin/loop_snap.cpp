// SPDX-License-Identifier: GPL-3.0-only
#include "loop_snap.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <utility>

namespace bounce::plugin {

namespace {

using loop_detail::Known;
using loop_detail::Slope;
using loop_detail::Spot;

// Equal values (written without ==: -Wfloat-equal).
bool same(double a, double b) { return !(a < b) && !(b < a); }

// A condition is solved when what is left of it is under this; and taken as solved, once it
// falls no further, when under this (well inside what a closed path asks, kClosedGap, and
// what the played check allows a loop to drift, kLoopDrift).
constexpr double kSolved = 1e-12;
constexpr double kNearlySolved = 1e-11;
// A condition holds at a value when what is left of it is under this.
constexpr double kHolds = 1e-7;
// A value is nudged by this (times its size, at least 1) to measure a slope.
constexpr double kNudge = 1e-6;
// A condition that changes by less than this a pixel does not say where it would hold.
constexpr double kFlatSlope = 1e-6;
// A slope that changes this many times less along one direction than along the other is
// taken to change along one only (a line of values where the condition holds).
constexpr double kOneWay = 1e-2;
// A lead is followed when it points within this many times the catch; the leads to shorter
// loops, which may crowd a loop found, within this many times catch + room (the reach).
// A lead's steps that wander past twice the reach are given up.
constexpr double kNearSlack = 1.25;
constexpr double kReachSlack = 1.25;
// A step is taken only when the slope says it leaves under this of what is left (else the
// condition is not heading for nothing), and must leave under kFall of it. While a step
// leaves under kFast, the slope is kept (one path a step instead of three).
constexpr double kHeading = 0.1;
constexpr double kFall = 0.5;
constexpr double kFast = 0.05;
constexpr int kMaxSteps = 12;
// A throw within this many pixels of level or upright is tried exactly level or upright.
constexpr double kExactPx = 1e-6;
// The same value, found twice: within this many pixels.
constexpr double kSamePx = 1e-4;
// A condition followed with the hand here is not followed again within this many pixels.
constexpr double kTriedPx = 3.0;
constexpr std::size_t kMaxTried = 256;
// A line of loops: a value found on it takes the place of the ones known within this many
// pixels; as the hand slides, the played check runs again every kRecheckPx, the slope is
// measured again every kSlopePx.
constexpr double kSupersedePx = 6.0;
constexpr double kRecheckPx = 4.0;
constexpr double kSlopePx = 2.0;
// The stability test (stable()): each value is moved by this (times its size); and what is
// allowed over 2 for what that leaves out (measured: under 2e-7 on the right-angled V, whose
// loops sit at 2 exactly).
constexpr double kStableNudge = 1e-7;
constexpr double kStableSlack = 1e-4;

// One way a path closes.
enum class Close {
  Round,   // hit j is hit i again
  Back,    // hits i and j both square: the ball goes to and fro between them
  Square,  // a ball whose launch is a turn (below): hit i square (j = i), 2 i + 1 hits a loop
  Upright, // the same ball: hit i sends it straight up (j = i), 2 i + 2 hits a loop
};
struct Cond {
  Close how = Close::Round;
  int i = 0;
  int j = 0;
  int loop = 0; // the hits of the loop it closes
  bool one_turn() const { return how == Close::Square || how == Close::Upright; }
  int rows() const { return one_turn() ? 1 : how == Close::Back ? 2 : 4; }
};

// Every condition for loops of up to kMaxLoopHits hits, the shortest loop first.
// A ball thrown to a side: a loop holds its hit 0 (a ball that loses no speed goes back the
// way it came as well as forward), so a path that comes round does so from hit 0; of two
// square hits `m` apart, one lies among the first m. (A path that turns back after an upright
// hit comes round as well, and is found by that: conditions of their own for such turns were
// tried, and found next to nothing more.)
// A ball whose launch is a turn (at rest, or thrown straight up or down): one more turn closes
// its path. A square hit: hit 0 (a level spot: it bounces in place), 1, 2 or 3. An upright one:
// hit 1, 2 or 3 (hit 0 sends it straight up on a level spot only, where it is square too).
const std::vector<Cond>& conditions() {
  static const std::vector<Cond> all = [] {
    std::vector<Cond> out;
    for (int loop = 1; loop <= kMaxLoopHits; ++loop) {
      if (loop % 2 == 0) {
        const int m = loop / 2;
        for (int i = 0; i < m; ++i) {
          out.push_back({Close::Back, i, i + m, loop});
        }
      }
      out.push_back({Close::Round, 0, loop, loop});
      const int k = (loop - 1) / 2; // the hit the ball turns at, or rises to its turn from
      if (loop != 2) {
        out.push_back({loop % 2 == 0 ? Close::Upright : Close::Square, k, k, loop});
      }
    }
    return out;
  }();
  return all;
}

// A condition as a bit: there are 25 of them, and the kind of drag goes above (kModeShift).
std::uint32_t bit(std::size_t k) { return std::uint32_t{1} << k; }
constexpr int kModeShift = 28;

// What is left of a condition on a path (nothing: it holds).
struct Residual {
  int rows = 0;
  std::array<double, 4> r{};
  double norm() const {
    double sum = 0.0;
    for (int k = 0; k < rows; ++k) {
      sum += r[static_cast<std::size_t>(k)] * r[static_cast<std::size_t>(k)];
    }
    return std::sqrt(sum);
  }
};

bool residual(const Cond& c, const PathPreview& p, Residual& out) {
  if (static_cast<int>(p.hits.size()) <= c.j) {
    return false;
  }
  const auto& a = p.hits[static_cast<std::size_t>(c.i)];
  const auto& b = p.hits[static_cast<std::size_t>(c.j)];
  out.rows = c.rows();
  if (c.how == Close::Square) {
    out.r = {a.square, 0.0, 0.0, 0.0};
    return true;
  }
  if (c.how == Close::Back) {
    out.r = {a.square, b.square, 0.0, 0.0};
    return true;
  }
  const double speed = std::hypot(a.leave.vx, a.leave.vy);
  if (!(speed > 0.0)) {
    return false;
  }
  if (c.how == Close::Upright) {
    out.r = {a.leave.vx / speed, 0.0, 0.0, 0.0};
    return a.leave.vy > 0.0; // (straight down, from under an overhang, is no turn)
  }
  out.r = {b.at.x - a.at.x, b.at.y - a.at.y, (b.leave.vx - a.leave.vx) / speed,
           (b.leave.vy - a.leave.vy) / speed};
  return true;
}

// The conditions that hold on a path, as bits (`all`'s order). `turned`: its launch is a turn.
std::uint32_t holding(const std::vector<Cond>& all, const PathPreview& p, int max_loop,
                      bool turned) {
  std::uint32_t bits = 0;
  for (std::size_t k = 0; k < all.size(); ++k) {
    Residual r;
    if (all[k].loop <= max_loop && all[k].one_turn() == turned && residual(all[k], p, r) &&
        r.norm() <= kHolds) {
      bits |= bit(k);
    }
  }
  return bits;
}

// A slope's two stretches: how much the condition changes a pixel along the direction it
// changes most (`big`, squared; that direction: (vx, vy), a unit) and across it (`small`).
struct Stretch {
  double aa = 0.0, ab = 0.0, bb = 0.0;
  double big = 0.0, small = 0.0;
  double vx = 1.0, vy = 0.0;
  bool flat() const { return !(big > kFlatSlope * kFlatSlope); }
  bool one_way() const { return !flat() && small <= kOneWay * kOneWay * big; }
};

Stretch stretch_of(const Slope& j, int rows) {
  Stretch s;
  for (int k = 0; k < rows; ++k) {
    const auto i = static_cast<std::size_t>(k);
    s.aa += j.a[i] * j.a[i];
    s.ab += j.a[i] * j.b[i];
    s.bb += j.b[i] * j.b[i];
  }
  const double mid = 0.5 * (s.aa + s.bb);
  const double rad = std::hypot(0.5 * (s.aa - s.bb), s.ab);
  s.big = mid + rad;
  s.small = std::max(0.0, mid - rad);
  double vx = s.aa >= s.bb ? s.big - s.bb : s.ab;
  double vy = s.aa >= s.bb ? s.ab : s.big - s.aa;
  const double len = std::hypot(vx, vy);
  if (len > 0.0) {
    s.vx = vx / len;
    s.vy = vy / len;
  } else {
    s.vx = s.aa >= s.bb ? 1.0 : 0.0;
    s.vy = s.aa >= s.bb ? 0.0 : 1.0;
  }
  return s;
}

// The smallest step (pixels) that brings a condition nearest to holding, as its slope says
// (Gauss-Newton: least squares, and of the steps that do as well, the shortest). `left`: what
// the slope says is left of it after the step. False when the condition is flat.
bool step_for(const Residual& r, const Slope& j, double& da, double& db, double& left) {
  const auto s = stretch_of(j, r.rows);
  if (s.flat()) {
    return false;
  }
  double ga = 0.0, gb = 0.0;
  for (int k = 0; k < r.rows; ++k) {
    const auto i = static_cast<std::size_t>(k);
    ga += j.a[i] * r.r[i];
    gb += j.b[i] * r.r[i];
  }
  if (!s.one_way()) {
    const double det = s.aa * s.bb - s.ab * s.ab;
    da = -(s.bb * ga - s.ab * gb) / det;
    db = -(s.aa * gb - s.ab * ga) / det;
  } else {
    // The condition changes along one direction only: the step lies along it.
    const double along = (s.vx * ga + s.vy * gb) / s.big;
    da = -along * s.vx;
    db = -along * s.vy;
  }
  double sum = 0.0;
  for (int k = 0; k < r.rows; ++k) {
    const auto i = static_cast<std::size_t>(k);
    const double after = r.r[i] + j.a[i] * da + j.b[i] * db;
    sum += after * after;
  }
  left = std::sqrt(sum);
  return std::isfinite(da) && std::isfinite(db);
}

// The ball under trial, alone on its line: its paths for other values of what is dragged.
struct Trial {
  LiveSetup one;
  double g = 0.0;
  bool throws = false;
  bool falls = false; // what is moved is the ball's gravity: `a` is ln of it
  bool free_a = true;
  bool free_b = true;
  double px_a = 1.0;
  double px_b = 1.0;
  int hits = kMaxLoopHits + 1;
  int previews = 0;

  Trial(const LiveSetup& s, int ball, double gravity) : g(gravity) {
    one.curve = s.curve;
    one.balls = {s.balls[static_cast<std::size_t>(ball)]};
  }

  void set(double a, double b) {
    auto& init = one.balls[0].init;
    if (falls) {
      one.balls[0].motion.gravity = std::exp(a);
    } else if (throws) {
      init.vx = a;
      init.vy = b;
    } else {
      init.x0 = a;
      init.y0 = b;
    }
  }

  // `upto`: only its first hits, when no more are needed.
  PathPreview path(double a, double b, int upto = kMaxLoopHits + 1) {
    set(a, b);
    ++previews;
    PreviewOptions o;
    o.max_hits = std::min(hits, upto);
    return preview_path(one, 0, g, o);
  }

  // The slope of `c` at (a, b), whose residual there is `r0`: one more path for each free
  // value. False when a nudged path is too short to say.
  bool slope(const Cond& c, double a, double b, const Residual& r0, Slope& out) {
    out = {};
    for (int axis = 0; axis < 2; ++axis) {
      if (!(axis == 0 ? free_a : free_b)) {
        continue;
      }
      const double nudge = kNudge * std::max(1.0, std::abs(axis == 0 ? a : b));
      const auto p = axis == 0 ? path(a + nudge, b, c.j + 1) : path(a, b + nudge, c.j + 1);
      Residual r;
      if (!residual(c, p, r) || r.rows != r0.rows) {
        return false;
      }
      auto& col = axis == 0 ? out.a : out.b;
      const double per_px = nudge * (axis == 0 ? px_a : px_b);
      for (int k = 0; k < r.rows; ++k) {
        const auto i = static_cast<std::size_t>(k);
        col[i] = (r.r[i] - r0.r[i]) / per_px;
      }
    }
    return true;
  }
};

// Where a ball is, and how it moves, `seconds` after its launch: read off the last hit before
// then and the flight it left on. False when the path has no hit before then, or ends before.
bool state_at(const PathPreview& p, double seconds, std::array<double, 4>& out) {
  const PreviewHit* last = nullptr;
  for (const auto& h : p.hits) {
    if (h.t > seconds) {
      break;
    }
    last = &h;
  }
  if (last == nullptr || (last == &p.hits.back() && p.end != PathEnd::Hits)) {
    return false;
  }
  const double dt = seconds - last->t;
  const auto& f = last->leave;
  out = {last->at.x + f.vx * dt, last->at.y + (f.vy - 0.5 * f.g * dt) * dt, f.vx, f.vy - f.g * dt};
  return true;
}

// Whether a loop keeps a ball that is a little off it. A start moved a little comes back,
// one loop later, moved by some factor: the same amount for ever (a loop that keeps its
// neighbours: stable, or sliding slowly along a line of loops), or `m` times as much, loop
// after loop (a ball balanced on a hilltop: the least rounding grows until it leaves). The
// motion keeps energy and area, so of the four ways a start can be moved two always give 1,
// and the other two give m and 1/m: the four add up to 2 + m + 1/m, read off four paths, each
// started with one value moved a ten-millionth, against the loop's own path one loop later.
// It holds when |m + 1/m| is 2 or less (kStableSlack over: a loop that loses under one part
// in a hundred a loop passes, and keeps its ball for hours).
// `loop`: the path at the trial's values, past one loop; `n`: the loop's hits; `seconds`: its
// length. The trial's values are left as they were.
bool stable(Trial& t, const PathPreview& loop, int n, double seconds) {
  std::array<double, 4> back{};
  if (!state_at(loop, seconds, back)) {
    return false;
  }
  auto& init = t.one.balls[0].init;
  const auto start = init;
  const double speed =
      std::max(1.0, std::sqrt(2.0 * t.one.balls[0].motion.gravity_for(t.g) *
                              std::max(1.0, std::abs(start.y0))));
  PreviewOptions o;
  o.max_hits = n + 2;
  o.max_seconds = 2.0 * seconds + kPreviewSeconds;
  double sum = 0.0;
  bool ok = true;
  for (int k = 0; k < 4 && ok; ++k) {
    double& value = k == 0 ? init.x0 : k == 1 ? init.y0 : k == 2 ? init.vx : init.vy;
    const double at = value;
    const double nudge = kStableNudge * (k < 2 ? std::max(1.0, std::abs(at)) : speed);
    std::array<double, 4> moved{};
    value = at + nudge;
    ++t.previews;
    ok = state_at(preview_path(t.one, 0, t.g, o), seconds, moved);
    value = at;
    sum += (moved[static_cast<std::size_t>(k)] - back[static_cast<std::size_t>(k)]) / nudge;
  }
  init = start;
  return ok && std::abs(sum - 2.0) <= 2.0 + kStableSlack;
}

// The loop a closed path makes and whether it holds when played (see loop_holds()). `first`:
// the path at the trial's present values, `max_loop` + 1 hits or more.
bool holds(Trial& t, const PathPreview& first, int loops, int max_loop, int& loop_hits,
           double& loop_seconds) {
  if (!first.valid || !first.closed() || first.gap.first != 0 || first.loop_hits() > max_loop) {
    return false;
  }
  const int n = first.loop_hits();
  const double seconds = first.loop_seconds();
  const int played = std::max(2, std::min(loops, kLoopCheckHits / n));
  PreviewOptions o;
  o.max_hits = n * played + 1;
  o.max_seconds = first.hits.front().t + seconds * (played + 1);
  ++t.previews;
  const auto p = preview_path(t.one, 0, t.g, o);
  if (p.end != PathEnd::Hits || static_cast<int>(p.hits.size()) != o.max_hits) {
    return false; // the ball is lost, or comes to rest, on the way
  }
  for (int i = n; i < o.max_hits; ++i) {
    const auto& a = p.hits[static_cast<std::size_t>(i % n)];
    const auto& b = p.hits[static_cast<std::size_t>(i)];
    const double speed = std::hypot(a.leave.vx, a.leave.vy);
    const double d = std::hypot(b.at.x - a.at.x, b.at.y - a.at.y);
    const double turn = std::hypot(b.leave.vx - a.leave.vx, b.leave.vy - a.leave.vy);
    if (!(d <= kLoopDrift) || !(turn <= kLoopDrift * speed)) {
      return false; // the loop drifts
    }
  }
  if (!stable(t, p, n, seconds)) {
    return false; // it would drift, given time
  }
  loop_hits = n;
  loop_seconds = seconds;
  return true;
}

// One call's search: the trial, what the hand asks and the steps taken for it.
struct Run {
  Trial t;
  const LoopAsk& ask;
  const LoopSnapOptions& o;
  bool free_a = true;
  bool free_b = true;
  int max_loop = kMaxLoopHits;
  const std::vector<Cond>& all; // the conditions

  // Pixels between two values, along what is free.
  double px(double a0, double b0, double a1, double b1) const {
    return std::hypot(free_a ? (a1 - a0) * ask.px_per_a : 0.0,
                      free_b ? (b1 - b0) * ask.px_per_b : 0.0);
  }
  double from_hand(double a, double b) const { return px(ask.a, ask.b, a, b); }
  // A held value stays as it is held: only the loops on it can be reached.
  bool usable(double a, double b) const {
    return (free_a || same(a, ask.a)) && (free_b || same(b, ask.b));
  }
  double reach() const { return (o.catch_px + o.room_px) * kReachSlack; }

  // A condition worked out from (a, b), where `r` is left of it and its slope is `j`
  // (Gauss-Newton steps, down to rounding). True: it holds at the (a, b) written, whose path
  // is `p`; false: it does not come to hold ((a, b): the best met, or as given).
  bool work_out(const Cond& c, double& a, double& b, Residual r, Slope j, PathPreview& p) {
    double last = r.norm();
    double best = last;
    double best_a = a, best_b = b;
    bool have = false;
    for (int it = 0; it < kMaxSteps; ++it) {
      double da = 0.0, db = 0.0, left = 0.0;
      if (!step_for(r, j, da, db, left) || (left > kHeading * last && last > kNearlySolved)) {
        break; // flat, or not heading for nothing (near rounding the slope no longer says)
      }
      a += da / ask.px_per_a;
      b += db / ask.px_per_b;
      if (from_hand(a, b) > 2.0 * reach()) {
        break;
      }
      auto q = t.path(a, b);
      if (!residual(c, q, r)) {
        break;
      }
      const double now = r.norm();
      if (now < best) {
        best = now;
        best_a = a;
        best_b = b;
        p = std::move(q);
        have = true;
      }
      if (now <= kSolved || now > kFall * last) {
        break; // there, or falling no further
      }
      const bool fast = now <= kFast * last;
      last = now;
      if (!fast && !t.slope(c, a, b, r, j)) {
        break;
      }
    }
    a = best_a;
    b = best_b;
    t.set(a, b);
    return have && best <= kNearlySolved;
  }

  // A throw level or upright to rounding: exactly so, when `c` holds there too.
  void exactly(const Cond& c, double& a, double& b, PathPreview& p) {
    if (!t.throws || !free_a || !free_b) {
      return;
    }
    for (int axis = 0; axis < 2; ++axis) {
      const double v = axis == 0 ? a : b;
      if (same(v, 0.0) || std::abs(v) * (axis == 0 ? ask.px_per_a : ask.px_per_b) > kExactPx) {
        continue;
      }
      double ea = axis == 0 ? 0.0 : a;
      double eb = axis == 0 ? b : 0.0;
      (axis == 0 ? t.free_a : t.free_b) = false;
      (axis == 0 ? free_a : free_b) = false;
      auto q = t.path(ea, eb);
      Residual r;
      if (residual(c, q, r)) {
        bool ok = r.norm() <= kSolved;
        Slope j;
        if (!ok && t.slope(c, ea, eb, r, j)) {
          PathPreview better;
          if (work_out(c, ea, eb, r, j, better)) {
            q = std::move(better);
            ok = true;
          }
        }
        if (ok) {
          a = ea;
          b = eb;
          p = std::move(q);
        }
      }
      t.free_a = free_a = true;
      t.free_b = free_b = true;
    }
    t.set(a, b);
  }

  // One of a line of loops, brought to the value on its line nearest the hand. False when
  // the line is lost there (the condition no longer holds, or the check fails).
  bool slide(Known& k) {
    const Cond& c = all[static_cast<std::size_t>(k.cond)];
    Residual r;
    r.rows = c.rows();
    const auto s = stretch_of(k.slope, r.rows);
    // The line's direction: the one the condition does not change along. The hand's place
    // along it, then back onto the line.
    const double tx = -s.vy, ty = s.vx;
    const double along =
        (ask.a - k.a) * ask.px_per_a * tx + (ask.b - k.b) * ask.px_per_b * ty;
    double a = k.a + along * tx / ask.px_per_a;
    double b = k.b + along * ty / ask.px_per_b;
    auto p = t.path(a, b);
    if (!residual(c, p, r)) {
      return false;
    }
    if (r.norm() > kSolved) {
      const bool near_enough = r.norm() <= kNearlySolved;
      PathPreview q;
      if (work_out(c, a, b, r, k.slope, q)) {
        p = std::move(q);
      } else if (!near_enough) {
        return false;
      }
    }
    exactly(c, a, b, p);
    if (!p.closed() || p.gap.first != 0 || p.loop_hits() != k.loop_hits) {
      return false;
    }
    t.set(a, b);
    if (px(k.checked_a, k.checked_b, a, b) > kRecheckPx) {
      int n = 0;
      double seconds = 0.0;
      if (!holds(t, p, o.check_loops, max_loop, n, seconds)) {
        return false;
      }
      k.checked_a = a;
      k.checked_b = b;
    } else if (!stable(t, p, k.loop_hits, p.loop_seconds())) {
      // Along a line the loops can turn from keeping their neighbours to losing them within
      // a pixel: that is tested at every value, the played check every kRecheckPx.
      return false;
    }
    if (px(k.slope_a, k.slope_b, a, b) > kSlopePx) {
      Slope j;
      if (!residual(c, p, r) || !t.slope(c, a, b, r, j)) {
        return false;
      }
      if (stretch_of(j, r.rows).one_way()) {
        k.slope = j;
        k.slope_a = a;
        k.slope_b = b;
      }
    }
    k.a = a;
    k.b = b;
    k.loop_seconds = p.loop_seconds();
    return true;
  }
};

} // namespace

bool loop_holds(const LiveSetup& s, int ball, double g, int loops, int max_loop_hits,
                int* loop_hits, double* loop_seconds) {
  if (ball < 0 || ball >= static_cast<int>(s.balls.size())) {
    return false;
  }
  const int max_loop = std::clamp(max_loop_hits, 1, kMaxLoopHits);
  Trial t(s, ball, g);
  PreviewOptions o;
  o.max_hits = max_loop + 1;
  const auto first = preview_path(t.one, 0, g, o);
  int n = 0;
  double seconds = 0.0;
  if (!holds(t, first, loops, max_loop, n, seconds)) {
    return false;
  }
  if (loop_hits != nullptr) {
    *loop_hits = n;
  }
  if (loop_seconds != nullptr) {
    *loop_seconds = seconds;
  }
  return true;
}

void LoopSnapper::reset() {
  key_.clear();
  known_.clear();
  refused_.clear();
  tried_.clear();
  held_ = -1;
}

LoopSnap LoopSnapper::snap(const LiveSetup& s, int ball, double g, const LoopAsk& ask,
                           const LoopSnapOptions& o) {
  LoopSnap out;
  out.a = ask.a;
  out.b = ask.b;
  if (ball < 0 || ball >= static_cast<int>(s.balls.size())) {
    return out;
  }
  const auto& spec = s.balls[static_cast<std::size_t>(ball)];
  const bool throws = ask.drag == LoopDrag::Throw || ask.drag == LoopDrag::ThrowX ||
                      ask.drag == LoopDrag::ThrowY;
  const bool falls = ask.drag == LoopDrag::Gravity;
  const bool free_a = ask.drag != LoopDrag::ThrowY && ask.drag != LoopDrag::PlaceY;
  const bool free_b =
      ask.drag != LoopDrag::ThrowX && ask.drag != LoopDrag::PlaceX && !falls;
  // (A throw brought to nothing has no throw to snap; nor has a ball at rest a gravity to: its
  // path is the same at any.)
  const bool rest = !throws && same(spec.init.vx, 0.0) && same(spec.init.vy, 0.0);
  // A ball at rest, or thrown straight up or down and kept so by the drag: its launch is a
  // turn, and one more closes its path.
  const bool turned =
      throws ? ask.drag == LoopDrag::ThrowY && same(ask.a, 0.0) : same(spec.init.vx, 0.0);
  const bool no_throw = (throws && same(ask.a, 0.0) && same(ask.b, 0.0)) || (falls && rest);
  const double gravity = spec.motion.gravity_for(g);
  if (no_throw || !same(spec.restitution, 1.0) || !(gravity > 0.0) || !(ask.px_per_a > 0.0) ||
      !(ask.px_per_b > 0.0)) {
    held_ = -1;
    return out;
  }
  // With both values free the longer loops are left out (max_free_hits, max_free_rest_hits).
  // The loops found are kept either way: one too long for the hand as it is now is only not
  // offered.
  const bool both = free_a && free_b;
  const int max_free = rest ? o.max_free_rest_hits : o.max_free_hits;
  const int max_loop =
      std::clamp(both ? std::min(o.max_loop_hits, max_free) : o.max_loop_hits, 1, kMaxLoopHits);

  // What the loops found depend on, as numbers: another ball, line or gravity forgets them.
  // (What is dragged is not among them: 0 in its place.)
  std::vector<double> key{falls ? 2.0 : throws ? 1.0 : 0.0,
                          falls ? 0.0 : gravity,
                          throws || falls ? spec.init.x0 : 0.0,
                          throws || falls ? spec.init.y0 : 0.0,
                          throws ? 0.0 : spec.init.vx,
                          throws ? 0.0 : spec.init.vy,
                          static_cast<double>(o.max_loop_hits),
                          static_cast<double>(o.max_free_hits),
                          static_cast<double>(o.max_free_rest_hits),
                          static_cast<double>(o.check_loops)};
  for (const auto& seg : s.curve.segments) {
    key.push_back(static_cast<double>(seg.kind));
    for (const auto& c : seg.control) {
      key.push_back(c.x);
      key.push_back(c.y);
    }
  }
  if (key != key_) {
    reset();
    key_ = std::move(key);
  }

  const auto& all = conditions();
  Run run{Trial(s, ball, g), ask, o, free_a, free_b, max_loop, all};
  auto& t = run.t;
  t.throws = throws;
  t.falls = falls;
  t.free_a = free_a;
  t.free_b = free_b;
  t.px_a = ask.px_per_a;
  t.px_b = ask.px_per_b;
  t.hits = max_loop + 1;
  const auto give = [&](const Known& k, bool held) {
    out.found = true;
    out.a = k.a;
    out.b = k.b;
    out.loop_hits = k.loop_hits;
    out.loop_seconds = k.loop_seconds;
    out.distance_px = run.from_hand(k.a, k.b);
    out.held = held;
    out.on_line = k.on_line && both;
    out.previews = t.previews;
  };

  if (held_ >= 0) {
    auto& k = known_[static_cast<std::size_t>(held_)];
    if (!run.usable(k.a, k.b) || k.loop_hits > max_loop) {
      held_ = -1;
    } else if (!(k.on_line && both)) {
      if (run.from_hand(k.a, k.b) <= o.hold_px) {
        give(k, true);
        return out;
      }
      held_ = -1;
    } else {
      // One of a line of loops: the hand slides along the line.
      const bool ok = run.slide(k);
      if (ok && run.from_hand(k.a, k.b) <= o.hold_px) {
        give(k, true);
        return out;
      }
      if (!ok) {
        known_.erase(known_.begin() + held_);
      }
      held_ = -1;
    }
  }

  const std::uint32_t mode = static_cast<std::uint32_t>(ask.drag) << kModeShift;

  // The path at the hand, and its nudges.
  const auto here = t.path(ask.a, ask.b);
  out.previews = t.previews;
  if (!here.valid || here.hits.size() < 2 || here.closed()) {
    return out; // no path to close; or a loop already: nothing to draw the hand to
  }
  const double nudge_a = kNudge * std::max(1.0, std::abs(ask.a));
  const double nudge_b = kNudge * std::max(1.0, std::abs(ask.b));
  // (One turn is met half way round the loop: no further hit is looked at.)
  const int upto = turned ? (max_loop + 1) / 2 : max_loop + 1;
  const auto near_a = free_a ? t.path(ask.a + nudge_a, ask.b, upto) : PathPreview{};
  const auto near_b = free_b ? t.path(ask.a, ask.b + nudge_b, upto) : PathPreview{};

  // Where each condition is expected to hold: the leads.
  struct Lead {
    std::size_t cond = 0;
    Residual r;
    Slope slope;
    double da = 0.0, db = 0.0; // the step from the hand, pixels
    double far = 0.0;          // its length
  };
  std::vector<Lead> leads;
  for (std::size_t k = 0; k < all.size(); ++k) {
    const auto& c = all[k];
    Lead lead;
    lead.cond = k;
    Residual ra, rb;
    if (c.loop > max_loop || c.one_turn() != turned || !residual(c, here, lead.r) ||
        (free_a && (!residual(c, near_a, ra) || ra.rows != lead.r.rows)) ||
        (free_b && (!residual(c, near_b, rb) || rb.rows != lead.r.rows))) {
      continue;
    }
    for (int row = 0; row < lead.r.rows; ++row) {
      const auto i = static_cast<std::size_t>(row);
      lead.slope.a[i] = free_a ? (ra.r[i] - lead.r.r[i]) / (nudge_a * ask.px_per_a) : 0.0;
      lead.slope.b[i] = free_b ? (rb.r[i] - lead.r.r[i]) / (nudge_b * ask.px_per_b) : 0.0;
    }
    double left = 0.0;
    if (!step_for(lead.r, lead.slope, lead.da, lead.db, left) ||
        !(left <= kHeading * lead.r.norm())) {
      continue;
    }
    lead.far = std::hypot(lead.da, lead.db);
    if (lead.far <= run.reach()) {
      leads.push_back(lead);
    }
  }

  // A lead that points at a loop already known, at a value already refused, or that was
  // followed from near here, is settled.
  const auto points_at = [&](const Lead& lead, double a, double b) {
    const double pa = ask.a + lead.da / ask.px_per_a;
    const double pb = ask.b + lead.db / ask.px_per_b;
    return run.px(pa, pb, a, b) <= std::max(2.0, 0.5 * run.from_hand(a, b));
  };
  const auto settled = [&](const Lead& lead) {
    for (const auto& k : known_) {
      if ((k.conds & bit(lead.cond)) != 0 && run.usable(k.a, k.b) && points_at(lead, k.a, k.b)) {
        return true;
      }
    }
    for (const auto& k : refused_) {
      if ((k.conds & bit(lead.cond)) != 0 && run.usable(k.a, k.b) && points_at(lead, k.a, k.b)) {
        return true;
      }
    }
    for (const auto& k : tried_) {
      if (k.conds == (bit(lead.cond) | mode) &&
          std::hypot((k.a - ask.a) * ask.px_per_a, (k.b - ask.b) * ask.px_per_b) <= kTriedPx) {
        return true;
      }
    }
    return false;
  };
  const auto apart = [&](double a0, double b0, double a1, double b1) {
    return std::hypot((a1 - a0) * ask.px_per_a, (b1 - b0) * ask.px_per_b);
  };

  // A lead followed to where its condition holds, and what is there remembered. -1: out of
  // paths (the call has solved its share: the lead waits for the next).
  const auto follow = [&](const Lead& lead) {
    if (out.solves > 0 && t.previews >= o.max_previews) {
      return -1; // (one lead at least is followed a call, so the search always goes on)
    }
    const auto& c = all[lead.cond];
    double a = ask.a, b = ask.b;
    PathPreview p;
    ++out.solves;
    // Followed from here, wherever it ends: not again from near here (so every call settles
    // a lead, and the search always ends).
    if (tried_.size() >= kMaxTried) {
      tried_.erase(tried_.begin(), tried_.begin() + kMaxTried / 2);
    }
    tried_.push_back({ask.a, ask.b, bit(lead.cond) | mode});
    if (!run.work_out(c, a, b, lead.r, lead.slope, p)) {
      return 0;
    }
    run.exactly(c, a, b, p);
    const std::uint32_t conds = holding(all, p, max_loop, turned) | bit(lead.cond);
    // The same value as one already met: one more condition that holds there.
    for (auto& k : known_) {
      if (apart(k.a, k.b, a, b) <= kSamePx) {
        k.conds |= conds;
        return 1;
      }
    }
    for (auto& k : refused_) {
      if (apart(k.a, k.b, a, b) <= kSamePx) {
        k.conds |= conds;
        return 0;
      }
    }
    Known k;
    k.a = k.checked_a = a;
    k.b = k.checked_b = b;
    k.conds = conds;
    k.cond = static_cast<int>(lead.cond);
    t.set(a, b);
    if (!holds(t, p, o.check_loops, max_loop, k.loop_hits, k.loop_seconds)) {
      ++out.refused;
      refused_.push_back({a, b, conds});
      return 0;
    }
    if (both) {
      // One of a line of loops? Its condition then changes along one direction only.
      Residual r;
      Slope j;
      if (residual(c, p, r) && t.slope(c, a, b, r, j) && stretch_of(j, r.rows).one_way()) {
        k.on_line = true;
        k.slope = j;
        k.slope_a = a;
        k.slope_b = b;
        // It takes the place of what was known of the line near here.
        std::erase_if(known_, [&](const Known& other) {
          return other.on_line && other.loop_hits == k.loop_hits &&
                 apart(other.a, other.b, a, b) <= kSupersedePx;
        });
      }
    }
    known_.push_back(k);
    return 1;
  };

  // The loop the hand is given, of the loops known: the fewest hits within the catch, of
  // those that no shorter loop crowds; a point before one of a line; the nearest.
  const auto winner = [&](int up_to_hits) {
    int best = -1;
    const auto before = [&](const Known& x, const Known& y) {
      if (x.loop_hits != y.loop_hits) {
        return x.loop_hits < y.loop_hits;
      }
      if ((x.on_line && both) != (y.on_line && both)) {
        return !(x.on_line && both);
      }
      return run.from_hand(x.a, x.b) < run.from_hand(y.a, y.b);
    };
    for (std::size_t i = 0; i < known_.size(); ++i) {
      const auto& k = known_[i];
      if (k.loop_hits > up_to_hits || !run.usable(k.a, k.b) ||
          run.from_hand(k.a, k.b) > o.catch_px) {
        continue;
      }
      const bool crowded = std::any_of(known_.begin(), known_.end(), [&](const Known& other) {
        return other.loop_hits < k.loop_hits && run.usable(other.a, other.b) &&
               run.px(other.a, other.b, k.a, k.b) < o.room_px;
      });
      if (!crowded && (best < 0 || before(k, known_[static_cast<std::size_t>(best)]))) {
        best = static_cast<int>(i);
      }
    }
    return best;
  };

  // The shortest loops first: once a loop within the catch is known and every lead to a
  // shorter one is settled, the longer ones need not be worked out.
  int settled_hits = 0; // every lead to a loop of up to this many hits is settled
  for (int hits = 1; hits <= max_loop && !out.more; ++hits) {
    const double near = o.catch_px * kNearSlack;
    for (const auto& lead : leads) {
      if (all[lead.cond].loop == hits && lead.far <= near && !settled(lead) &&
          follow(lead) < 0) {
        out.more = true;
        break;
      }
    }
    if (out.more) {
      break;
    }
    int w = winner(hits);
    if (w >= 0) {
      // The shorter loops that might crowd it: every lead to one, within reach, comes first.
      const int n = known_[static_cast<std::size_t>(w)].loop_hits;
      for (const auto& lead : leads) {
        if (all[lead.cond].loop < n && !settled(lead) && follow(lead) < 0) {
          out.more = true;
          break;
        }
      }
      if (out.more) {
        break;
      }
      w = winner(hits);
    }
    settled_hits = hits;
    if (w >= 0) {
      break;
    }
  }
  int w = winner(settled_hits);
  if (w >= 0 && known_[static_cast<std::size_t>(w)].on_line && both) {
    // One of a line of loops: the value on the line nearest the hand.
    auto& k = known_[static_cast<std::size_t>(w)];
    if (!run.slide(k)) {
      known_.erase(known_.begin() + w);
      w = -1;
    } else if (run.from_hand(k.a, k.b) > o.hold_px) {
      w = -1;
    }
  }
  out.previews = t.previews;
  if (w >= 0) {
    held_ = w;
    give(known_[static_cast<std::size_t>(w)], false);
  }
  return out;
}

LoopSnap find_loop_snap(const LiveSetup& s, int ball, double g, const LoopAsk& ask,
                        const LoopSnapOptions& o) {
  LoopSnapper snapper;
  auto out = snapper.snap(s, ball, g, ask, o);
  // Leads left for a next call are followed now (each call settles one at least).
  for (int again = 0; out.more && again < 64; ++again) {
    const auto next = snapper.snap(s, ball, g, ask, o);
    const int previews = out.previews + next.previews;
    const int solves = out.solves + next.solves;
    const int refused = out.refused + next.refused;
    out = next;
    out.previews = previews;
    out.solves = solves;
    out.refused = refused;
  }
  return out;
}

} // namespace bounce::plugin
