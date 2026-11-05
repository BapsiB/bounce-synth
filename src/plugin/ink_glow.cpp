// SPDX-License-Identifier: GPL-3.0-only
#include "ink_glow.hpp"

#include "pitch_map.hpp"

#include <algorithm>
#include <cmath>

namespace bounce::plugin::ink {

namespace curve = bounce::core::curve;

namespace {

constexpr int kSamplesPerSegment = 96; // as the bank (ink_scene.cpp)
// Grains laid out at most, all layers together (a line ≈ 13 000 px long at 5 a px).
constexpr int kGlowMaxGrains = 200000;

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

} // namespace

ZoneGlow::ZoneGlow() {
  layers_.assign(static_cast<std::size_t>(kGlowMaxZones * kGlowLayers), Layer{});
  start_.assign(static_cast<std::size_t>(kGlowMaxZones * kGlowLayers + 1), 0);
}

void ZoneGlow::forget() noexcept {
  for (auto& l : layers_) {
    l = Layer{};
  }
  lit_grains_ = 0;
  n_drawn_ = 0;
}

void ZoneGlow::drop(InkBuffer& buffer) noexcept {
  if (n_drawn_ > 0) {
    for (int k = 0; k < static_cast<int>(layers_.size()); ++k) {
      if (layers_[static_cast<std::size_t>(k)].drawn) {
        draw(buffer, k, -1);
      }
    }
  }
  forget();
}

int ZoneGlow::zone_grains(int z) const noexcept {
  if (!laid_ || z < 0 || z >= kGlowMaxZones) {
    return 0;
  }
  return start_[static_cast<std::size_t>((z + 1) * kGlowLayers)] -
         start_[static_cast<std::size_t>(z * kGlowLayers)];
}

void ZoneGlow::draw(InkBuffer& buffer, int key, int sign) noexcept {
  Layer& l = layers_[static_cast<std::size_t>(key)];
  const int a = start_[static_cast<std::size_t>(key)];
  const int b = start_[static_cast<std::size_t>(key + 1)];
  for (int i = a; i < b; ++i) {
    const auto j = static_cast<std::size_t>(i);
    buffer.stamp(gx_[j], gy_[j], gs_[j], sign);
  }
  if (sign > 0 && !l.drawn) {
    l.drawn = true;
    lit_grains_ += b - a;
    ++n_drawn_;
  } else if (sign < 0 && l.drawn) {
    l.drawn = false;
    lit_grains_ -= b - a;
    --n_drawn_;
  }
}

// The line sampled in canvas px with each sample's world x; then, per layer, grains at
// random shares of its length (seeded), offset across it along the normal, each in the zone
// of its world x, sorted by (zone, layer).
void ZoneGlow::lay_out(const View& view, const curve::CompiledPiecewiseBezier& line,
                       const Zones& zones) {
  laid_ = true;
  stale_ = false;
  gx_.clear();
  gy_.clear();
  gs_.clear();
  std::fill(start_.begin(), start_.end(), 0);
  if (zones.count <= 0 || view.width <= 0.0 || view.height <= 0.0) {
    return;
  }
  px_.clear();
  py_.clear();
  wx_.clear();
  len_.clear();
  for (std::size_t si = 0; si < line.segments.size(); ++si) {
    const auto& seg = line.segments[si];
    for (int j = si == 0 ? 0 : 1; j <= kSamplesPerSegment; ++j) {
      const curve::Vec2 p = curve::eval(seg, static_cast<double>(j) / kSamplesPerSegment);
      const double x = view.sx(p.x);
      const double y = view.sy(p.y);
      if (!std::isfinite(x) || !std::isfinite(y) || !(std::abs(x) < 1.0e6) ||
          !(std::abs(y) < 1.0e6)) {
        return; // a line with no place on the paper: nothing to light
      }
      len_.push_back(px_.empty() ? 0.0 : len_.back() + std::hypot(x - px_.back(), y - py_.back()));
      px_.push_back(x);
      py_.push_back(y);
      wx_.push_back(p.x);
    }
  }
  if (px_.size() < 2 || !(len_.back() > 0.0)) {
    return;
  }
  const double total = len_.back();
  const int per_layer = static_cast<int>(
      std::min<double>(std::lround(total * kGlowPerPx), kGlowMaxGrains / kGlowLayers));
  const std::size_t last = len_.size() - 1;
  tx_.clear();
  ty_.clear();
  ts_.clear();
  key_.clear();
  Rng r(53); // study 1's seed
  for (int layer = 0; layer < kGlowLayers; ++layer) {
    for (int i = 0; i < per_layer; ++i) {
      const double a = r.next() * total;
      const double d = -kGlowAbove + kGlowDepth * std::pow(r.next(), 1.4);
      const double s = 0.7 + r.next() * 0.6;
      // The sample interval [lo, hi] holding a.
      const auto it = std::upper_bound(len_.begin(), len_.end(), a);
      const std::size_t hi = std::clamp<std::size_t>(
          static_cast<std::size_t>(it - len_.begin()), 1, last);
      const std::size_t lo = hi - 1;
      const double span = len_[hi] - len_[lo];
      const double v = span > 0.0 ? (a - len_[lo]) / span : 0.0;
      const double dx = px_[hi] - px_[lo];
      const double dy = py_[hi] - py_[lo];
      const double l = std::hypot(dx, dy);
      const double nx = l > 0.0 ? dy / l : 0.0; // the normal out of the line, up the page
      const double ny = l > 0.0 ? -dx / l : -1.0;
      const double x = px_[lo] + dx * v;
      const double y = py_[lo] + dy * v;
      const double w = wx_[lo] + (wx_[hi] - wx_[lo]) * v;
      const int z = zone_of_x(w, zones.half_width, zones.count);
      if (z < 0 || z >= kGlowMaxZones) {
        continue;
      }
      tx_.push_back(static_cast<float>(x - nx * d));
      ty_.push_back(static_cast<float>(y - ny * d));
      ts_.push_back(static_cast<float>(s));
      key_.push_back(z * kGlowLayers + layer);
    }
  }
  // Counting sort by key.
  for (int k : key_) {
    ++start_[static_cast<std::size_t>(k + 1)];
  }
  for (std::size_t k = 1; k < start_.size(); ++k) {
    start_[k] += start_[k - 1];
  }
  at_.assign(start_.begin(), start_.end() - 1);
  const std::size_t n = key_.size();
  gx_.resize(n);
  gy_.resize(n);
  gs_.resize(n);
  for (std::size_t i = 0; i < n; ++i) {
    const auto j = static_cast<std::size_t>(at_[static_cast<std::size_t>(key_[i])]++);
    gx_[j] = tx_[i];
    gy_[j] = ty_[i];
    gs_[j] = ts_[i];
  }
}

void ZoneGlow::update(InkBuffer& buffer, const View& view,
                      const curve::CompiledPiecewiseBezier& line, const Zones& zones_in,
                      const Strike* strikes, int n_strikes, double now) {
  Zones zones = zones_in;
  if (!(zones.count > 0) || !(std::isfinite(zones.half_width) && zones.half_width > 0.0)) {
    zones = Zones{0, 1.0};
  }
  if (!laid_ || !(view == view_) || !(zones == zones_) || !same_curve(line, curve_)) {
    // What is lit is in the old shape's grains: it goes out now (it would have within half
    // a second); the grains are laid out again at the next hit.
    drop(buffer);
    curve_ = line;
    view_ = view;
    zones_ = zones;
    stale_ = true;
  }
  if (!std::isfinite(now)) {
    return;
  }
  for (int i = 0; strikes != nullptr && i < n_strikes && zones_.count > 0; ++i) {
    const Strike& h = strikes[i];
    if (!std::isfinite(h.x)) {
      continue;
    }
    if (stale_) {
      lay_out(view_, curve_, zones_);
    }
    const int z = zone_of_x(h.x, zones_.half_width, zones_.count);
    if (z < 0 || z >= kGlowMaxZones) {
      continue;
    }
    const double hold = kGlowHold + kGlowHoldHard * Scene::strength(h.speed, h.gravity);
    for (int layer = 0; layer < kGlowLayers; ++layer) {
      const int key = z * kGlowLayers + layer;
      Layer& l = layers_[static_cast<std::size_t>(key)];
      l.until = std::max(l.until, now + hold + layer * kGlowStep);
      if (!l.drawn) {
        draw(buffer, key, 1);
      }
    }
  }
  if (n_drawn_ > 0) {
    for (int k = 0; k < static_cast<int>(layers_.size()); ++k) {
      const Layer& l = layers_[static_cast<std::size_t>(k)];
      if (l.drawn && now >= l.until) {
        draw(buffer, k, -1);
      }
    }
  }
}

} // namespace bounce::plugin::ink
