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

// About unit spread (drawings.js's gauss).
double gauss(Rng& r) noexcept {
  const double a = r.next();
  const double b = r.next();
  const double c = r.next();
  return (a + b + c - 1.5) * 2.0;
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

constexpr int kLineCandidates = 9000; // study 2's pen stroke
constexpr int kSamplesPerSegment = 96;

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
  // Study 2's pen stroke, the stand-in until B5.3's sand bank: grains spread across the line
  // by a narrow bell, and the pen skips a little.
  Rng r(19);
  line_spec_.reserve(kLineCandidates);
  for (int i = 0; i < kLineCandidates; ++i) {
    const double u = r.next();
    const double d = gauss(r) * 0.75;
    const double s = 0.6 + r.next() * 0.5;
    if (patchy(u * 3000.0, 7.0) < 0.3 && r.next() > 0.35) {
      continue;
    }
    line_spec_.push_back({static_cast<float>(u), static_cast<float>(d), static_cast<float>(s)});
  }
  line_x_.assign(line_spec_.size(), 0.0);
  line_y_.assign(line_spec_.size(), 0.0);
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
    std::fill(line_x_.begin(), line_x_.end(), std::nan(""));
    std::fill(line_y_.begin(), line_y_.end(), std::nan(""));
    return;
  }
  const double total = len_.back();
  for (std::size_t i = 0; i < n; ++i) {
    const auto& g = line_spec_[i];
    const double a = static_cast<double>(g.u) * total;
    const auto it = std::upper_bound(len_.begin(), len_.end(), a);
    const std::size_t hi =
        std::clamp<std::size_t>(static_cast<std::size_t>(it - len_.begin()), 1, len_.size() - 1);
    const std::size_t lo = len_.size() > 1 ? hi - 1 : 0;
    const double span = len_[hi] - len_[lo];
    const double v = span > 0.0 ? (a - len_[lo]) / span : 0.0;
    const double x = px_[lo] + (px_[hi] - px_[lo]) * v;
    const double y = py_[lo] + (py_[hi] - py_[lo]) * v;
    double nx = nx_[lo] + (nx_[hi] - nx_[lo]) * v;
    double ny = ny_[lo] + (ny_[hi] - ny_[lo]) * v;
    const double nl = std::hypot(nx, ny);
    nx = nl > 0.0 ? nx / nl : 0.0;
    ny = nl > 0.0 ? ny / nl : -1.0;
    line_x_[i] = x - nx * g.d;
    line_y_[i] = y - ny * g.d;
  }
}

void Scene::stamp_line(InkBuffer& buffer, int sign) const noexcept {
  for (std::size_t i = 0; i < line_spec_.size(); ++i) {
    buffer.stamp(line_x_[i], line_y_[i], line_spec_[i].s, sign);
  }
}

// Study 1's pebble (drawings.js's patchy stippled disc), seeded by the ball's index.
void Scene::make_pebble(Pebble& p, int ball) {
  const double rad = kPebbleRadius;
  const double seed = ball;
  Rng r(1000u + static_cast<std::uint32_t>(ball));
  const double k = 47.0 / rad;
  const int n = static_cast<int>(std::lround(rad * rad * 4.2));
  p.ox.clear();
  p.oy.clear();
  p.s.clear();
  for (int i = 0; i < n; ++i) {
    const double a = r.next() * 6.2832;
    const double q = std::sqrt(r.next());
    const double rr =
        rad * (0.94 + 0.12 * noise(std::cos(a) * 3.0 + 5.0 + seed, std::sin(a) * 3.0 + 5.0));
    const double x = std::cos(a) * q * rr * 1.06;
    const double y = std::sin(a) * q * rr * 0.94;
    if (patchy(x * k * 1.4 + 90.0 + seed * 37.0, y * k * 1.4 + 90.0) < 0.31) {
      continue;
    }
    p.ox.push_back(static_cast<float>(x));
    p.oy.push_back(static_cast<float>(y));
    p.s.push_back(static_cast<float>(0.65 + r.next() * 0.6));
  }
}

void Scene::update(InkBuffer& buffer, const View& view, const curve::CompiledPiecewiseBezier& line,
                   const BallSpot* balls, int count) {
  if (!line_drawn_ || !(view == line_view_) || !same_curve(line, line_curve_)) {
    if (line_drawn_) {
      stamp_line(buffer, -1);
    }
    line_curve_ = line;
    line_view_ = view;
    place_line(view, line);
    stamp_line(buffer, 1);
    line_drawn_ = true;
  }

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
