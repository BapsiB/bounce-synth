// SPDX-License-Identifier: GPL-3.0-only
#include "ink_scene.hpp"

#include <algorithm>
#include <cmath>

namespace bounce::plugin::ink {

namespace curve = bounce::core::curve;

namespace {

double hash(double x, double y) noexcept {
  const double n = std::sin(x * 127.1 + y * 311.7) * 43758.5453;
  return n - std::floor(n);
}

bool same_curve(const curve::CompiledPiecewiseBezier& a,
                const curve::CompiledPiecewiseBezier& b) noexcept {
  if (a.segments.size() != b.segments.size()) {
    return false;
  }
  for (std::size_t i = 0; i < a.segments.size(); ++i) {
    const auto& sa = a.segments[i];
    const auto& sb = b.segments[i];
    if (sa.kind != sb.kind) {
      return false;
    }
    for (std::size_t c = 0; c < sa.control.size(); ++c) {
      if (sa.control[c].x != sb.control[c].x || sa.control[c].y != sb.control[c].y) {
        return false;
      }
    }
  }
  return true;
}

constexpr int kBankCandidates = 52000; // study 1's bank: about 24 000 are kept
constexpr int kSamplesPerSegment = 96;

bool finite_at(float x, float y) noexcept { return std::isfinite(x) && std::isfinite(y); }

// The same place, NaN included (a line with no place on the paper).
bool same_place(float x, float y, float tx, float ty) noexcept {
  return (x == tx || (std::isnan(x) && std::isnan(tx))) &&
         (y == ty || (std::isnan(y) && std::isnan(ty)));
}

} // namespace

double noise(double x, double y) noexcept {
  const double i = std::floor(x);
  const double j = std::floor(y);
  const double f = x - i;
  const double g = y - j;
  const double u = f * f * (3.0 - 2.0 * f);
  const double v = g * g * (3.0 - 2.0 * g);
  return (hash(i, j) * (1.0 - u) + hash(i + 1.0, j) * u) * (1.0 - v) +
         (hash(i, j + 1.0) * (1.0 - u) + hash(i + 1.0, j + 1.0) * u) * v;
}

double patchy(double x, double y) noexcept {
  return 0.6 * noise(x / 26.0, y / 26.0) + 0.4 * noise(x / 7.0, y / 7.0);
}

Scene::Scene() {
  // Study 1's bank (tools/style-studies/study.js, Sand 'bank'), draw for draw: grains along
  // the line by their share of its length, fanning out beneath it with an exponential
  // fall-off (20 px), thinning out at the line's ends, with patchy holes in the deep part.
  Rng r(7);
  line_spec_.reserve(kBankCandidates / 2);
  for (int i = 0; i < kBankCandidates; ++i) {
    const double u = r.next();
    const double d = -std::log(1.0 - r.next()) * 20.0;
    const double s = 0.55 + r.next() * 0.85;
    const double end = std::min(u, 1.0 - u);
    if (r.next() > std::min(1.0, end / 0.05 + 0.04)) {
      continue;
    }
    if (d > 4.0 && patchy(u * 1400.0, d * 1.7) < 0.42) {
      continue;
    }
    if (d > 3.0 && r.next() > 0.55) {
      continue;
    }
    line_spec_.push_back(
        {static_cast<float>(u), static_cast<float>(d), static_cast<float>(s), 0.0f});
  }
  // Each grain's pace when raked (study 1: 0.07 s x 0.5 … 2.1).
  for (auto& g : line_spec_) {
    g.tau = static_cast<float>(0.07 * (0.5 + r.next() * 1.6));
  }
  // In order along the line, so placing them is one walk along it.
  std::stable_sort(line_spec_.begin(), line_spec_.end(),
                   [](const LineGrain& p, const LineGrain& q) { return p.u < q.u; });
  const std::size_t n = line_spec_.size();
  line_x_.assign(n, 0.0f);
  line_y_.assign(n, 0.0f);
  line_tx_.assign(n, 0.0f);
  line_ty_.assign(n, 0.0f);
  line_t_.assign(n, 0.0);
  is_moving_.assign(n, 0);
  moving_.assign(n, 0);
  moved_.assign(n, 0);
}

void Scene::forget() noexcept {
  line_drawn_ = false;
  for (auto& p : pebbles_) {
    p.drawn = false;
  }
}

int Scene::pebble_grains(int ball) const {
  if (ball < 0 || ball >= static_cast<int>(pebbles_.size())) {
    return 0;
  }
  return static_cast<int>(pebbles_[static_cast<std::size_t>(ball)].s.size());
}

// The line sampled finely in canvas px, then each grain set at its share of the length,
// offset across the line along the normal.
void Scene::place_line(const View& view, const curve::CompiledPiecewiseBezier& line) {
  px_.clear();
  py_.clear();
  nx_.clear();
  ny_.clear();
  len_.clear();
  const double kx = view.width / (view.x_max - view.x_min);
  const double ky = view.height / (view.y_max - view.y_min);
  for (std::size_t si = 0; si < line.segments.size(); ++si) {
    const auto& seg = line.segments[si];
    for (int j = si == 0 ? 0 : 1; j <= kSamplesPerSegment; ++j) {
      const double s = static_cast<double>(j) / kSamplesPerSegment;
      const curve::Vec2 p = curve::eval(seg, s);
      const curve::Vec2 dv = curve::deriv(seg, s);
      const double tx = dv.x * kx;
      const double ty = -dv.y * ky;
      const double l = std::hypot(tx, ty);
      const double x = view.sx(p.x);
      const double y = view.sy(p.y);
      len_.push_back(px_.empty() ? 0.0 : len_.back() + std::hypot(x - px_.back(), y - py_.back()));
      px_.push_back(x);
      py_.push_back(y);
      nx_.push_back(l > 0.0 ? ty / l : 0.0);
      ny_.push_back(l > 0.0 ? -tx / l : -1.0);
    }
  }
  const std::size_t n = line_spec_.size();
  if (px_.empty()) {
    std::fill(line_tx_.begin(), line_tx_.end(), std::nanf(""));
    std::fill(line_ty_.begin(), line_ty_.end(), std::nanf(""));
    return;
  }
  const double total = len_.back();
  const std::size_t last = len_.size() - 1;
  std::size_t hi = std::min<std::size_t>(1, last); // the first sample past the grain
  for (std::size_t i = 0; i < n; ++i) {
    const auto& g = line_spec_[i];
    const double a = static_cast<double>(g.u) * total;
    while (hi < last && len_[hi] <= a) {
      ++hi; // the grains go in order of u
    }
    const std::size_t lo = hi > 0 ? hi - 1 : 0;
    const double span = len_[hi] - len_[lo];
    const double v = span > 0.0 ? (a - len_[lo]) / span : 0.0;
    const double x = px_[lo] + (px_[hi] - px_[lo]) * v;
    const double y = py_[lo] + (py_[hi] - py_[lo]) * v;
    double nx = nx_[lo] + (nx_[hi] - nx_[lo]) * v;
    double ny = ny_[lo] + (ny_[hi] - ny_[lo]) * v;
    const double nl = std::hypot(nx, ny);
    nx = nl > 0.0 ? nx / nl : 0.0;
    ny = nl > 0.0 ? ny / nl : -1.0;
    line_tx_[i] = static_cast<float>(x - nx * g.d);
    line_ty_[i] = static_cast<float>(y - ny * g.d);
  }
}

void Scene::stamp_line(InkBuffer& buffer, int sign) const noexcept {
  for (std::size_t i = 0; i < line_spec_.size(); ++i) {
    buffer.stamp(line_x_[i], line_y_[i], line_spec_[i].s, sign);
  }
}

// Each raked grain steps towards its place (1 - exp(-dt / tau) of the way, dt since it last
// moved), lifted where it was and stamped where it lands. At most kRakeMovesPerFrame of them
// a frame, oldest first; a step under kRakeMinStep device px waits (its dt keeps growing),
// and a grain within kRakeArrive device px of its place is put on it and leaves the list.
void Scene::rake(InkBuffer& buffer, double now, bool calm) noexcept {
  const double k = buffer.density();
  const double min_step2 = (kRakeMinStep / k) * (kRakeMinStep / k);
  const double arrive2 = (kRakeArrive / k) * (kRakeArrive / k);
  int moves = 0;
  int kept = 0; // into moved_: still raking after this frame
  int idx = 0;
  for (; idx < n_moving_ && moves < kRakeMovesPerFrame; ++idx) {
    const auto i = static_cast<std::size_t>(moving_[static_cast<std::size_t>(idx)]);
    const double s = line_spec_[i].s;
    float& x = line_x_[i];
    float& y = line_y_[i];
    const float tx = line_tx_[i];
    const float ty = line_ty_[i];
    if (!finite_at(x, y) || !finite_at(tx, ty)) {
      // To or from nowhere (a line with no place on the paper): no slide, a jump.
      buffer.stamp(x, y, s, -1);
      x = tx;
      y = ty;
      buffer.stamp(x, y, s, 1);
      is_moving_[i] = 0;
      ++moves;
      continue;
    }
    const double dt = std::max(0.0, now - line_t_[i]);
    const double ease = calm ? 1.0 : 1.0 - std::exp(-dt / line_spec_[i].tau);
    const double nx = x + (tx - x) * ease;
    const double ny = y + (ty - y) * ease;
    const bool arrives = (tx - nx) * (tx - nx) + (ty - ny) * (ty - ny) < arrive2;
    if (!arrives && (nx - x) * (nx - x) + (ny - y) * (ny - y) < min_step2) {
      moved_[static_cast<std::size_t>(kept++)] = static_cast<int>(i); // waits for a longer step
      continue;
    }
    buffer.stamp(x, y, s, -1);
    if (arrives) {
      x = tx;
      y = ty;
      is_moving_[i] = 0;
    } else {
      x = static_cast<float>(nx);
      y = static_cast<float>(ny);
      line_t_[i] = now;
      moved_[static_cast<std::size_t>(kept++)] = static_cast<int>(i);
    }
    buffer.stamp(x, y, s, 1);
    ++moves;
  }
  // Those not reached this frame go first next frame, then those that moved or waited.
  const int rest = n_moving_ - idx;
  std::copy(moving_.begin() + idx, moving_.begin() + n_moving_, moving_.begin());
  std::copy(moved_.begin(), moved_.begin() + kept, moving_.begin() + rest);
  n_moving_ = rest + kept;
  last_moves_ = moves;
}

// Each ball is a stroked circle in ink (D33 amended: "balls should be stroked
// circles, not those dots"): fine grains laid round the circle, a little scattered across it
// so the stroke reads as drawn with a pen, about 1.4 px wide. Seeded by the ball's index.
void Scene::make_pebble(Pebble& p, int ball) {
  const double rad = kPebbleRadius - 0.7; // the stroke's middle; its outer edge at the radius
  Rng r(1000u + static_cast<std::uint32_t>(ball));
  const int n = static_cast<int>(std::lround(2.0 * 3.14159265358979 * rad * 7.0));
  p.ox.clear();
  p.oy.clear();
  p.s.clear();
  for (int i = 0; i < n; ++i) {
    const double a = (i + r.next()) * 6.283185307179586 / n;
    const double across = (r.next() + r.next() - 1.0) * 0.45; // px, about the stroke's middle
    const double rr = rad + across;
    p.ox.push_back(static_cast<float>(std::cos(a) * rr));
    p.oy.push_back(static_cast<float>(std::sin(a) * rr));
    p.s.push_back(static_cast<float>(0.6 + r.next() * 0.35));
  }
}

void Scene::update(InkBuffer& buffer, const View& view, const curve::CompiledPiecewiseBezier& line,
                   const BallSpot* balls, int count, double now, bool calm) {
  last_moves_ = 0;
  const bool new_view = !line_drawn_ || !(view == line_view_);
  if (new_view || !same_curve(line, line_curve_)) {
    line_curve_ = line;
    line_view_ = view;
    place_line(view, line);
    const std::size_t n = line_spec_.size();
    if (new_view) {
      // A first draw, or the paper changed size: every grain straight to its place.
      if (line_drawn_) {
        stamp_line(buffer, -1);
      }
      std::copy(line_tx_.begin(), line_tx_.end(), line_x_.begin());
      std::copy(line_ty_.begin(), line_ty_.end(), line_y_.begin());
      std::fill(is_moving_.begin(), is_moving_.end(), std::uint8_t{0});
      n_moving_ = 0;
      stamp_line(buffer, 1);
      line_drawn_ = true;
    } else {
      // The line was edited: the grains not in their new places are raked there.
      for (std::size_t i = 0; i < n; ++i) {
        if (is_moving_[i] == 0 && !same_place(line_x_[i], line_y_[i], line_tx_[i], line_ty_[i])) {
          is_moving_[i] = 1;
          line_t_[i] = last_now_;
          moving_[static_cast<std::size_t>(n_moving_++)] = static_cast<int>(i);
        }
      }
    }
  }
  if (n_moving_ > 0) {
    rake(buffer, now, calm);
  }
  last_now_ = now;

  count = std::max(0, count);
  if (static_cast<int>(pebbles_.size()) < count) {
    const int before = static_cast<int>(pebbles_.size());
    pebbles_.resize(static_cast<std::size_t>(count));
    for (int i = before; i < count; ++i) {
      make_pebble(pebbles_[static_cast<std::size_t>(i)], i);
    }
  }
  const double k = buffer.density();
  for (int i = 0; i < count; ++i) {
    Pebble& p = pebbles_[static_cast<std::size_t>(i)];
    const BallSpot& b = balls[i];
    // Resting on its point; anchored on the nearest device pixel. A ball with no place on
    // (or anywhere near) the paper is not drawn.
    const double x = view.sx(b.x) * k;
    const double y = (view.sy(b.y) - kPebbleRadius) * k;
    const bool on = std::abs(x) < 1.0e8 && std::abs(y) < 1.0e8; // also false for NaN
    const int ax = on ? static_cast<int>(std::lround(x)) : 0;
    const int ay = on ? static_cast<int>(std::lround(y)) : 0;
    if (p.drawn == on && (!on || (ax == p.ax && ay == p.ay && b.settled == p.settled))) {
      continue; // has not moved: nothing to do
    }
    if (p.drawn) {
      buffer.add_patch(p.settled ? p.pale : p.full, p.ax, p.ay, -1);
    }
    p.drawn = on;
    if (!on) {
      continue;
    }
    if (p.patch_density != k) { // never while drawn: a new density comes with forget()
      const int n = static_cast<int>(p.s.size());
      p.full = make_patch(p.ox.data(), p.oy.data(), p.s.data(), n, 1.0, k);
      p.pale = make_patch(p.ox.data(), p.oy.data(), p.s.data(), n, kSettledShare, k);
      p.patch_density = k;
    }
    p.ax = ax;
    p.ay = ay;
    p.settled = b.settled;
    buffer.add_patch(p.settled ? p.pale : p.full, ax, ay, 1);
  }
  for (std::size_t i = static_cast<std::size_t>(count); i < pebbles_.size(); ++i) {
    Pebble& p = pebbles_[i];
    if (p.drawn) {
      buffer.add_patch(p.settled ? p.pale : p.full, p.ax, p.ay, -1);
      p.drawn = false;
    }
  }
}

} // namespace bounce::plugin::ink
