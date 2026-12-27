// SPDX-License-Identifier: GPL-3.0-only
#include "ink_scene.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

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
// The bank's grains are checked against a chord every kClipStride samples (it divides
// kSamplesPerSegment, so every joint between pieces, where corners are, is a chord's end).
// A grain's own chord is never a crossing; nor, nearer than kClipNear px, is a chord next
// to it in the same piece (a chord sits up to ~1 px off a tight curve). Across a joint
// every crossing counts: there a corner can be as sharp as a spike's tip.
constexpr int kClipStride = 4;
constexpr double kClipNear = 1.5;
// A grain this much shallower than the clearance cast from its samples is not tested.
constexpr double kClipSlack = 4.0;
static_assert(kSamplesPerSegment % kClipStride == 0);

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
  for (const auto& g : line_spec_) {
    max_d_ = std::max(max_d_, static_cast<double>(g.d));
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
  // B5.4: room for the dust and the resting grains, made once.
  dust_.assign(static_cast<std::size_t>(kMaxDustFlying), Dust{});
  rest_x_.assign(static_cast<std::size_t>(kMaxResting), 0.0f);
  rest_y_.assign(static_cast<std::size_t>(kMaxResting), 0.0f);
  rest_s_.assign(static_cast<std::size_t>(kMaxResting), 0.0f);
  rest_until_.assign(static_cast<std::size_t>(kMaxResting), 0.0);
}

void Scene::forget() noexcept {
  for (auto& ring : ripples_) ring = {};
  line_drawn_ = false;
  n_dust_ = 0; // the buffer was cleared: nothing to lift
  rest_head_ = 0;
  rest_len_ = 0;
  rest_live_ = 0;
  rest_next_ = std::numeric_limits<double>::infinity();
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
  // B5.4: the top of the line per column, where dust lands.
  const int columns = std::max(0, static_cast<int>(std::ceil(view.width))) + 1;
  surface_.assign(static_cast<std::size_t>(columns), std::numeric_limits<float>::infinity());
  for (std::size_t i = 0; i + 1 < px_.size(); ++i) {
    const double x0 = px_[i], y0 = py_[i], x1 = px_[i + 1], y1 = py_[i + 1];
    if (!std::isfinite(x0) || !std::isfinite(y0) || !std::isfinite(x1) || !std::isfinite(y1)) {
      continue;
    }
    const double lo = std::max(0.0, std::ceil(std::min(x0, x1)));
    const double hi = std::min(static_cast<double>(columns - 1), std::floor(std::max(x0, x1)));
    for (double c = lo; c <= hi; c += 1.0) {
      const double v = x1 != x0 ? (c - x0) / (x1 - x0) : 0.0;
      const double y = x1 != x0 ? y0 + (y1 - y0) * v : std::min(y0, y1);
      float& top = surface_[static_cast<std::size_t>(c)];
      top = std::min(top, static_cast<float>(y));
    }
  }
  // Soft ink uses the sampled edge and dust surface, not the movable grains.
  if (baked_) return;
  const std::size_t n = line_spec_.size();
  if (px_.empty()) {
    std::fill(line_tx_.begin(), line_tx_.end(), std::nanf(""));
    std::fill(line_ty_.begin(), line_ty_.end(), std::nanf(""));
    return;
  }
  build_clip_grid();
  // How deep the bank is free beneath each chord's end: its normal cast as deep as the
  // deepest grain, to the first crossing of the line (canvas px; +inf: none). A grain
  // shallower by kClipSlack px than the clearances at both ends of its chord needs no test
  // of its own.
  clear_.assign(px_.size(), std::numeric_limits<double>::infinity());
  for (std::size_t s = 0; s < px_.size(); s += kClipStride) {
    const double t = first_crossing(px_[s], py_[s], px_[s] - nx_[s] * max_d_,
                                    py_[s] - ny_[s] * max_d_, std::min(s, px_.size() - 2), false);
    clear_[s] = std::isfinite(t) ? t * max_d_ : t;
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
    const double gx = x - nx * g.d;
    const double gy = y - ny * g.d;
    // Beneath a sharp turn (a spike, a narrow step) a deep grain would pass through the line's
    // other side and lie above it, in the air: it is left off. So is one just past a convex
    // corner whose normal, eased from the piece before, still points out of the stretch of
    // line it sits on (above it, crossing nothing).
    const double cx = px_[hi] - px_[lo], cy = py_[hi] - py_[lo];
    const double cl = std::hypot(cx, cy);
    const bool out = cl > 0.0 && g.d * (nx * cy - ny * cx) / cl < -0.5;
    const std::size_t c0 = lo / kClipStride * kClipStride;
    const std::size_t c1 = std::min(c0 + kClipStride, last);
    const bool clear = g.d + kClipSlack < std::min(clear_[c0], clear_[c1]);
    if (out || (!clear && g.d > 0.0 && first_crossing(x, y, gx, gy, lo, true) <= 1.0)) {
      line_tx_[i] = std::nanf("");
      line_ty_[i] = std::nanf("");
      continue;
    }
    line_tx_[i] = static_cast<float>(gx);
    line_ty_[i] = static_cast<float>(gy);
  }
}

void Scene::build_clip_grid() {
  clip_nx_ = 0;
  clip_ny_ = 0;
  const std::size_t m = px_.size();
  if (m < 2) {
    return;
  }
  double x0 = std::numeric_limits<double>::infinity(), y0 = x0;
  double x1 = -x0, y1 = -x0;
  for (std::size_t i = 0; i < m; i += kClipStride) {
    if (std::isfinite(px_[i]) && std::isfinite(py_[i])) {
      x0 = std::min(x0, px_[i]);
      x1 = std::max(x1, px_[i]);
      y0 = std::min(y0, py_[i]);
      y1 = std::max(y1, py_[i]);
    }
  }
  if (!(x1 >= x0) || !(y1 >= y0) || x1 - x0 > 1.0e6 || y1 - y0 > 1.0e6) {
    return; // nowhere sensible: no clipping
  }
  double cell = 16.0;
  while ((x1 - x0) / cell * ((y1 - y0) / cell) > 65536.0) {
    cell *= 2.0;
  }
  clip_cell_ = cell;
  clip_x0_ = x0;
  clip_y0_ = y0;
  clip_nx_ = static_cast<int>((x1 - x0) / cell) + 1;
  clip_ny_ = static_cast<int>((y1 - y0) / cell) + 1;
  const auto cells = static_cast<std::size_t>(clip_nx_) * static_cast<std::size_t>(clip_ny_);
  clip_cell_start_.assign(cells + 1, 0);
  auto each_cell = [&](std::size_t a, auto&& f) {
    const std::size_t b = std::min(a + kClipStride, m - 1);
    if (!std::isfinite(px_[a]) || !std::isfinite(py_[a]) || !std::isfinite(px_[b]) ||
        !std::isfinite(py_[b])) {
      return;
    }
    const int c0 = static_cast<int>((std::min(px_[a], px_[b]) - x0) / cell);
    const int c1 = static_cast<int>((std::max(px_[a], px_[b]) - x0) / cell);
    const int r0 = static_cast<int>((std::min(py_[a], py_[b]) - y0) / cell);
    const int r1 = static_cast<int>((std::max(py_[a], py_[b]) - y0) / cell);
    for (int r = std::max(0, r0); r <= std::min(clip_ny_ - 1, r1); ++r) {
      for (int c = std::max(0, c0); c <= std::min(clip_nx_ - 1, c1); ++c) {
        f(static_cast<std::size_t>(r) * static_cast<std::size_t>(clip_nx_) +
          static_cast<std::size_t>(c));
      }
    }
  };
  for (std::size_t a = 0; a + 1 < m; a += kClipStride) {
    each_cell(a, [&](std::size_t k) { ++clip_cell_start_[k + 1]; });
  }
  for (std::size_t k = 0; k < cells; ++k) {
    clip_cell_start_[k + 1] += clip_cell_start_[k];
  }
  clip_items_.assign(static_cast<std::size_t>(clip_cell_start_[cells]), 0);
  std::vector<int> fill(clip_cell_start_.begin(), clip_cell_start_.end() - 1);
  for (std::size_t a = 0; a + 1 < m; a += kClipStride) {
    each_cell(a, [&](std::size_t k) {
      clip_items_[static_cast<std::size_t>(fill[k]++)] = static_cast<int>(a);
    });
  }
}

// Where the segment from (x0, y0), on the line between samples `at` and `at` + 1, to
// (x1, y1) first crosses another chord of the line: its share of the segment (0 … 1), or
// +inf where it crosses none. With `any`, the first crossing found, not the nearest.
double Scene::first_crossing(double x0, double y0, double x1, double y1, std::size_t at,
                             bool any) const noexcept {
  constexpr double kNone = std::numeric_limits<double>::infinity();
  if (clip_nx_ <= 0 || clip_ny_ <= 0) {
    return kNone;
  }
  const double rx = x1 - x0, ry = y1 - y0;
  const double len = std::hypot(rx, ry);
  if (!(len > 1.0e-3)) {
    return kNone;
  }
  double best = kNone;
  const double t_near = kClipNear / len;
  const double t_touch = 1.0e-3 / len; // the chord's own end, where the grain may sit
  const std::size_t own = at / kClipStride * kClipStride;
  const std::size_t own_piece = std::min(own, px_.size() - 2) / kSamplesPerSegment;
  const double cell = clip_cell_;
  const int c0 = std::max(0, static_cast<int>(std::floor((std::min(x0, x1) - clip_x0_) / cell)));
  const int c1 = std::min(clip_nx_ - 1, static_cast<int>(std::floor((std::max(x0, x1) - clip_x0_) / cell)));
  const std::size_t m = px_.size();
  // Only the cells the segment passes through: column by column, the rows it spans there.
  const double lx = std::min(x0, x1), hx = std::max(x0, x1);
  for (int c = c0; c <= c1; ++c) {
    double ya = y0, yb = y1;
    if (rx != 0.0) {
      const double xa = std::max(lx, clip_x0_ + c * cell);
      const double xb = std::min(hx, clip_x0_ + (c + 1) * cell);
      ya = y0 + (xa - x0) / rx * ry;
      yb = y0 + (xb - x0) / rx * ry;
    }
    const int r0 = std::max(0, static_cast<int>(std::floor((std::min(ya, yb) - clip_y0_) / cell)));
    const int r1 = std::min(clip_ny_ - 1, static_cast<int>(std::floor((std::max(ya, yb) - clip_y0_) / cell)));
    for (int r = r0; r <= r1; ++r) {
      const std::size_t k = static_cast<std::size_t>(r) * static_cast<std::size_t>(clip_nx_) +
                            static_cast<std::size_t>(c);
      for (int it = clip_cell_start_[k]; it < clip_cell_start_[k + 1]; ++it) {
        const auto a = static_cast<std::size_t>(clip_items_[static_cast<std::size_t>(it)]);
        if (a == own) {
          continue;
        }
        const std::size_t b = std::min(a + kClipStride, m - 1);
        const double sx = px_[b] - px_[a], sy = py_[b] - py_[a];
        const double den = rx * sy - ry * sx;
        if (std::abs(den) < 1.0e-12) {
          continue; // parallel
        }
        const double qx = px_[a] - x0, qy = py_[a] - y0;
        const double t = (qx * sy - qy * sx) / den;
        const double u = (qx * ry - qy * rx) / den;
        const bool neighbour = (a + kClipStride == own || own + kClipStride == a) &&
                               a / kSamplesPerSegment == own_piece;
        if (t > (neighbour ? t_near : t_touch) && t <= 1.0 && u >= 0.0 && u <= 1.0) {
          if (any) {
            return t;
          }
          best = std::min(best, t);
        }
      }
    }
  }
  return best;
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

double Scene::strength(double speed, double gravity) noexcept {
  const double g = std::isfinite(gravity) && gravity > 0.0 ? gravity : 11.0;
  if (!(speed > 0.0)) {
    return 0.0; // NaN too
  }
  return std::min(1.0, speed / std::sqrt(2.0 * g * kStrikeRefDrop));
}

double Scene::surface_at(double x) const noexcept {
  const double c = std::round(x);
  if (!(c >= 0.0) || c >= static_cast<double>(surface_.size())) {
    return std::numeric_limits<double>::infinity();
  }
  return surface_[static_cast<std::size_t>(c)];
}

void Scene::rest(InkBuffer& buffer, float x, float y, float s, double until) {
  const auto cap = static_cast<int>(rest_x_.size());
  if (rest_len_ == cap) {
    // Full: the oldest lifts early.
    const auto h = static_cast<std::size_t>(rest_head_);
    if (rest_s_[h] >= 0.0f) {
      buffer.stamp(rest_x_[h], rest_y_[h], rest_s_[h], -1);
      --rest_live_;
    }
    rest_head_ = (rest_head_ + 1) % cap;
    --rest_len_;
  }
  const auto i = static_cast<std::size_t>((rest_head_ + rest_len_) % cap);
  rest_x_[i] = x;
  rest_y_[i] = y;
  rest_s_[i] = s;
  rest_until_[i] = until;
  ++rest_len_;
  ++rest_live_;
  rest_next_ = std::min(rest_next_, until);
  buffer.stamp(x, y, s, 1);
}

// Each resting grain lifts when its own time is up, so a spot fades grain by grain (5 to
// 9 s); the grains are looked at only on a frame where one is due.
void Scene::lift_resting(InkBuffer& buffer, double now) {
  if (!(now >= rest_next_)) {
    return;
  }
  const auto cap = static_cast<int>(rest_x_.size());
  double next = std::numeric_limits<double>::infinity();
  for (int k = 0; k < rest_len_; ++k) {
    const auto i = static_cast<std::size_t>((rest_head_ + k) % cap);
    if (rest_s_[i] < 0.0f) {
      continue; // lifted already
    }
    if (rest_until_[i] <= now) {
      buffer.stamp(rest_x_[i], rest_y_[i], rest_s_[i], -1);
      rest_s_[i] = -1.0f;
      --rest_live_;
    } else {
      next = std::min(next, rest_until_[i]);
    }
  }
  rest_next_ = next;
  while (rest_len_ > 0 && rest_s_[static_cast<std::size_t>(rest_head_)] < 0.0f) {
    rest_head_ = (rest_head_ + 1) % cap;
    --rest_len_;
  }
}

void Scene::drop_hits(InkBuffer& buffer) noexcept {
  for (int i = 0; i < n_dust_; ++i) {
    const Dust& d = dust_[static_cast<std::size_t>(i)];
    buffer.stamp(d.x, d.y, d.s, -1); // refused for NaN, as its stamp was
  }
  n_dust_ = 0;
  const auto cap = static_cast<int>(rest_x_.size());
  for (int k = 0; k < rest_len_; ++k) {
    const auto i = static_cast<std::size_t>((rest_head_ + k) % cap);
    if (rest_s_[i] >= 0.0f) {
      buffer.stamp(rest_x_[i], rest_y_[i], rest_s_[i], -1);
    }
  }
  rest_head_ = 0;
  rest_len_ = 0;
  rest_live_ = 0;
  rest_next_ = std::numeric_limits<double>::infinity();
}

// Study 1's hit (tools/style-studies/study.js, Scene.hit), in canvas px: the spot packed
// under the surface, then the puff of dust thrown along the normal, as hard as the hit, each
// grain's landing worked out once on the line as it is now.
void Scene::strike(InkBuffer& buffer, const View& view, const Strike& h, double now, bool calm) {
  if (!std::isfinite(h.x) || !std::isfinite(h.y) || !std::isfinite(h.nx) ||
      !std::isfinite(h.ny) || !std::isfinite(now) || view.width <= 0.0 || view.height <= 0.0) {
    return;
  }
  const double kx = view.width / (view.x_max - view.x_min);
  const double ky = view.height / (view.y_max - view.y_min);
  const double X = view.sx(h.x);
  const double Y = view.sy(h.y);
  if (!(std::abs(X) < 1.0e6) || !(std::abs(Y) < 1.0e6)) {
    return;
  }
  // The normal on the paper (y down): normals map by the inverse scale.
  double nx = h.nx / kx;
  double ny = -h.ny / ky;
  const double nl = std::hypot(nx, ny);
  if (nl > 0.0) {
    nx /= nl;
    ny /= nl;
  } else {
    nx = 0.0;
    ny = -1.0;
  }
  const double tx = -ny;
  const double ty = nx;
  const double sp = strength(h.speed, h.gravity);
  const double g = std::isfinite(h.gravity) && h.gravity > 0.0 ? h.gravity : 11.0;
  if (!calm) {
    auto& ring = ripples_[next_ripple_++ % 16];
    ring = {X, Y, now, 0.0};
  }
  Rng r(h.seed);
  auto gauss = [&r] { return (r.next() + r.next() + r.next() - 1.5) * 2.0; };

  // The struck spot darkens: grains packed across the surface, a low heap on the line's
  // edge (study 1 packed them only under it, where the bank is already full ink and they
  // did not show), as wide and as high as the hit was hard; it relaxes grain by grain in
  // 5 to 9 s.
  const int m = static_cast<int>(std::lround(kSpotPerHit * (0.35 + 0.65 * sp)));
  const double w = 3.0 + 5.0 * sp;            // px along the line (the heap's half width ≈ 1.8 w)
  const double high = kSpotHeight * (0.3 + 0.7 * sp); // px above the surface at its middle
  for (int i = 0; i < m; ++i) {
    const double a = gauss() * w * 0.6;
    const double top = high * std::max(0.0, 1.0 - std::abs(a) / (1.8 * w));
    const double d = 1.5 - r.next() * (1.5 + top); // from 1.5 px under to `top` above
    const double gs = 0.8 + r.next() * 0.6;
    rest(buffer, static_cast<float>(X + tx * a - nx * d), static_cast<float>(Y + ty * a - ny * d),
         static_cast<float>(gs), now + 5.0 + r.next() * 4.0);
  }

  // A puff of dust thrown along the normal, as hard as the hit.
  const int n = static_cast<int>(
      std::lround(kDustPerHit * (0.15 + 0.85 * sp) * (0.7 + 0.6 * r.next())));
  const double speed = std::isfinite(h.speed) ? std::max(0.0, h.speed) : 0.0;
  const double gpx = g * ky;
  const double up = std::atan2(ny, nx);
  for (int i = 0; i < n; ++i) {
    const double ang = up + gauss() * 0.6;
    const double u = speed * ky * (0.06 + 0.3 * std::pow(r.next(), 1.6));
    Dust d{};
    d.x0 = static_cast<float>(X + nx * 1.5);
    d.y0 = static_cast<float>(Y + ny * 1.5);
    d.vx = static_cast<float>(std::cos(ang) * u);
    d.vy = static_cast<float>(std::sin(ang) * u);
    d.g = static_cast<float>(gpx);
    d.s = static_cast<float>(0.5 + r.next() * 0.6);
    d.t0 = now;
    d.tl = 3.0; // still in the air after 3 s: it goes
    d.lx = std::nanf("");
    d.ly = std::nanf("");
    d.stay = static_cast<float>(3.0 + r.next() * 4.0);
    d.x = std::nanf("");
    d.y = std::nanf("");
    for (double t = 1.0 / 240.0; t < 3.0; t += 1.0 / 240.0) {
      const double x = d.x0 + d.vx * t;
      const double y = d.y0 + d.vy * t + 0.5 * gpx * t * t;
      if (y > view.height + 4.0 || x < -4.0 || x > view.width + 4.0) {
        d.tl = t; // off the paper
        break;
      }
      const double f = surface_at(x);
      if (t > 0.02 && y >= f) {
        d.tl = t;
        d.lx = static_cast<float>(x);
        d.ly = static_cast<float>(f + r.next() * 2.2);
        break;
      }
    }
    if (calm) {
      if (std::isfinite(d.lx)) {
        rest(buffer, d.lx, d.ly, d.s, now + d.stay); // no flight: it lies where it would land
      }
      continue;
    }
    if (n_dust_ < static_cast<int>(dust_.size())) {
      dust_[static_cast<std::size_t>(n_dust_++)] = d;
    }
  }
}

// The dust in flight: each grain lifted and stamped further along its arc; one that has
// landed rests there, one that left the paper goes.
void Scene::fly_dust(InkBuffer& buffer, double now) {
  int k = 0;
  for (int i = 0; i < n_dust_; ++i) {
    Dust d = dust_[static_cast<std::size_t>(i)];
    buffer.stamp(d.x, d.y, d.s, -1); // refused for NaN (not yet stamped)
    const double t = std::max(0.0, now - d.t0);
    if (t >= d.tl) {
      if (std::isfinite(d.lx)) {
        rest(buffer, d.lx, d.ly, d.s, now + d.stay);
      }
      continue;
    }
    d.x = static_cast<float>(d.x0 + d.vx * t);
    d.y = static_cast<float>(d.y0 + d.vy * t + 0.5 * d.g * t * t);
    buffer.stamp(d.x, d.y, d.s, 1);
    dust_[static_cast<std::size_t>(k++)] = d;
  }
  n_dust_ = k;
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
                   const BallSpot* balls, int count, double now, bool calm,
                   const Strike* strikes, int n_strikes) {
  last_moves_ = 0;
  const bool new_view = !line_drawn_ || !(view == line_view_);
  const bool new_line = new_view || !same_curve(line, line_curve_);
  changed_line_ = new_line;
  if (new_line) {
    // In the old view's pixels (nothing after forget()). An edited line takes them too: the
    // dust landed on, and the spots packed under, a surface that is no longer there.
    for (auto& ring : ripples_) ring = {};
    drop_hits(buffer);
  }
  if (new_line) {
    line_curve_ = line;
    line_view_ = view;
    place_line(view, line);
    const std::size_t n = line_spec_.size();
    if (baked_) {
      n_moving_ = 0;
      line_drawn_ = true;
    } else if (new_view) {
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

  // B5.4: what the hits leave: new spots and dust, the dust's flight, the spots relaxing.
  for (int i = 0; strikes != nullptr && i < n_strikes; ++i) {
    strike(buffer, view, strikes[i], now, calm);
  }
  for (auto& ring : ripples_) {
    if (ring.age < 0) continue;
    ring.age = now - ring.start;
    if (calm || !(ring.age >= 0 && ring.age < 0.7)) ring = {};
  }
  if (n_dust_ > 0) {
    fly_dust(buffer, now);
  }
  lift_resting(buffer, now);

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
