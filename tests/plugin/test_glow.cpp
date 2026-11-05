// SPDX-License-Identifier: GPL-3.0-only
// B5.6: the struck zone lit on the line (ink_glow.hpp). A hit lights every stretch of the line
// in its zone (the audio thread's zone_of_x), on both sides of the centre and nowhere else,
// thicker above the line's edge; it fades layer by layer within half a second, harder hits
// last a little longer, and the paper is then exactly as it was. Odd input does no harm.
#include "ink_buffer.hpp"
#include "ink_glow.hpp"
#include "ink_scene.hpp"
#include "live_playback.hpp"
#include "pitch_map.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <vector>

using bounce::plugin::ink::InkBuffer;
using bounce::plugin::ink::kGlowHold;
using bounce::plugin::ink::kGlowHoldHard;
using bounce::plugin::ink::kGlowLayers;
using bounce::plugin::ink::kGlowStep;
using bounce::plugin::ink::Strike;
using bounce::plugin::ink::View;
using bounce::plugin::ink::ZoneGlow;
using bounce::plugin::ink::Zones;
namespace curve = bounce::core::curve;

namespace {

constexpr double kDensity = 2.0;

View editor_view() {
  View v; // the editor's world, -6.5 … 6.5 by -1 … 8
  v.width = 910.0;
  v.height = 630.0;
  return v;
}

// A flat line at y = 1 from x = -6 to 6: its normal is straight up, so a zone's stretch is
// exactly the columns of its x range.
curve::CompiledPiecewiseBezier flat_line() {
  return curve::compile_piecewise_bezier(
      {curve::compile_quadratic_bezier({-6.0, 1.0}, {0.0, 1.0}, {6.0, 1.0})});
}

Zones default_zones() {
  const auto m = bounce::plugin::sanitized(bounce::plugin::PitchMap{});
  return {bounce::plugin::zone_count(m), m.field_half_width};
}

Strike hit_at(double x, double speed = 6.0) {
  Strike h;
  h.x = x;
  h.y = 1.0;
  h.speed = speed;
  h.gravity = 11.0;
  return h;
}

// Device pixels whose ink differs between two buffers.
std::vector<std::pair<int, int>> changed(const InkBuffer& a, const InkBuffer& b) {
  std::vector<std::pair<int, int>> out;
  const int w = a.device_width();
  for (std::size_t i = 0; i < a.counts().size(); ++i) {
    if (a.counts()[i] != b.counts()[i]) {
      out.emplace_back(static_cast<int>(i) % w, static_cast<int>(i) / w);
    }
  }
  return out;
}

struct Fixture {
  InkBuffer base, b;
  ZoneGlow glow;
  View view = editor_view();
  curve::CompiledPiecewiseBezier line = flat_line();
  Zones zones = default_zones();
  double t = 0.0;

  Fixture() {
    b.resize(static_cast<int>(view.width), static_cast<int>(view.height), kDensity);
    base.resize(static_cast<int>(view.width), static_cast<int>(view.height), kDensity);
    glow.update(b, view, line, zones, nullptr, 0, t);
  }
  void frame(const Strike* s = nullptr, int n = 0) {
    t += 1.0 / 60.0;
    glow.update(b, view, line, zones, s, n, t);
  }
};

} // namespace

TEST_CASE("B5.6 glow: a hit lights its zone's stretch on both sides of the centre, nowhere else") {
  Fixture fx;
  const int n = fx.zones.count;
  const double w = fx.zones.half_width;
  const double k = kDensity;
  REQUIRE(n > 3);
  for (const int z : {0, 1, 4, n / 2, n - 1}) {
    Fixture f;
    const double lo = bounce::plugin::zone_lower_bound(w, n, z);
    const double hi = z + 1 < n ? bounce::plugin::zone_lower_bound(w, n, z + 1) : 6.0;
    const Strike h = hit_at(-(0.5 * (lo + hi))); // struck on the left
    f.frame(&h, 1);
    REQUIRE(f.glow.lit() > 0);
    const auto px = changed(f.base, f.b);
    // Every inked device pixel is in the zone's x range, on one side or the other (a grain's
    // half side, 0.65 px, plus a pixel of rounding), and between 2.6 px above the line and
    // 4.4 px below it (plus the same).
    const double margin = (0.65 + 1.0) / f.view.width * 13.0; // world units
    const double line_y = f.view.sy(1.0) * k;
    int left = 0, right = 0, above = 0;
    double worst_out = 0.0;
    for (const auto& [x, y] : px) {
      const double wx = f.view.x_min + (x + 0.5) / k / f.view.width * 13.0;
      const double a = std::abs(wx);
      const double out = std::max(lo - a, a - hi);
      worst_out = std::max(worst_out, out);
      CHECK(y + 0.5 >= line_y - (2.6 + 1.65) * k);
      CHECK(y + 0.5 <= line_y + (4.4 + 1.65) * k);
      (wx < 0.0 ? left : right) += 1;
      above += y + 1 < line_y ? 1 : 0;
    }
    MESSAGE("zone " << z << " [" << lo << ", " << hi << "): " << px.size()
                    << " device px inked (left " << left << ", right " << right << ", above the "
                    << "line " << above << "); farthest out of the zone " << worst_out
                    << " units (margin " << margin << ")");
    CHECK(worst_out <= margin);
    CHECK(above > 0); // thicker: it rises above the line's edge
    if (z > 0) {
      // Both sides, mirrored: the same grain count on each, give or take the random spread.
      CHECK(right > 0);
      CHECK(std::abs(left - right) <= 0.25 * (left + right));
    }
    // The whole stretch is lit: no gap of more than 3 px along it, on either side.
    for (const int side : {-1, 1}) {
      if (z == 0 && side == 1) {
        continue;
      }
      const double x0 = z == 0 ? f.view.sx(-hi) : f.view.sx(side > 0 ? lo : -hi);
      const double x1 = z == 0 ? f.view.sx(hi) : f.view.sx(side > 0 ? hi : -lo);
      std::vector<char> col(static_cast<std::size_t>(f.b.device_width()), 0);
      for (const auto& [x, y] : px) {
        col[static_cast<std::size_t>(x)] = 1;
      }
      int gap = 0, worst_gap = 0;
      for (int c = static_cast<int>(std::ceil(x0 * k)); c < static_cast<int>(x1 * k); ++c) {
        gap = col[static_cast<std::size_t>(c)] ? 0 : gap + 1;
        worst_gap = std::max(worst_gap, gap);
      }
      CHECK(worst_gap <= static_cast<int>(3 * k));
    }
  }
}

TEST_CASE("B5.6 glow: the zone is the one that sounds; x and -x light the same grains") {
  const int n = default_zones().count;
  const double w = default_zones().half_width;
  for (int z = 1; z < n; ++z) {
    const double edge = bounce::plugin::zone_lower_bound(w, n, z);
    Fixture below, at, mirrored;
    const Strike hb = hit_at(std::nextafter(edge, 0.0));
    const Strike ha = hit_at(edge);
    const Strike hm = hit_at(-edge);
    below.frame(&hb, 1);
    at.frame(&ha, 1);
    mirrored.frame(&hm, 1);
    REQUIRE(at.b.counts() == mirrored.b.counts());
    REQUIRE(at.b.counts() != below.b.counts());
    REQUIRE(bounce::plugin::zone_of_x(edge, w, n) == z);
  }
  // A hit beyond the field plays the top zone, as it sounds.
  Fixture top, far;
  const Strike ht = hit_at(5.99), hf = hit_at(-40.0);
  top.frame(&ht, 1);
  far.frame(&hf, 1);
  CHECK(top.b.counts() == far.b.counts());
}

TEST_CASE("B5.6 glow: it fades layer by layer within half a second; a hard hit lasts longer") {
  for (const double speed : {0.5, 50.0}) {
    Fixture f;
    const Strike h = hit_at(2.0, speed);
    f.frame(&h, 1);
    const int full = f.glow.lit();
    const double sp = bounce::plugin::ink::Scene::strength(speed, 11.0);
    const double gone = kGlowHold + kGlowHoldHard * sp + (kGlowLayers - 1) * kGlowStep;
    std::vector<int> each;
    int frames = 0;
    while (f.glow.lit() > 0 && frames < 120) {
      f.frame();
      ++frames;
      each.push_back(f.glow.lit());
    }
    MESSAGE("speed " << speed << " (strength " << sp << "): " << full << " grains lit, gone after "
                     << frames << " frames (" << frames / 60.0 << " s; expected " << gone
                     << " s)");
    CHECK(std::is_sorted(each.rbegin(), each.rend())); // never relit
    CHECK(frames / 60.0 <= gone + 1.0 / 60.0 + 1e-9);
    CHECK(frames / 60.0 >= gone - 1.0 / 60.0 - 1e-9);
    CHECK(frames / 60.0 <= 0.5);
    // There was a time with some layers gone and some still lit (it fades, it does not blink).
    CHECK(std::any_of(each.begin(), each.end(), [&](int v) { return v > 0 && v < full; }));
    CHECK(f.b.counts() == f.base.counts());
  }
  // Struck again while lit: it stays lit, from the last hit.
  Fixture f;
  const Strike h = hit_at(2.0);
  f.frame(&h, 1);
  for (int i = 0; i < 60; ++i) {
    f.frame(&h, 1); // a hit every frame for a second
  }
  CHECK(f.glow.lit() > 0);
  for (int i = 0; i < 60; ++i) {
    f.frame();
  }
  CHECK(f.glow.lit() == 0);
  CHECK(f.b.counts() == f.base.counts());
}

TEST_CASE("B5.6 glow: on the default line, the same hits light the same grains; odd input does no harm") {
  const auto setup = bounce::plugin::make_default_live_setup();
  auto run = [&](InkBuffer& b) {
    ZoneGlow glow;
    const View v = editor_view();
    b.resize(static_cast<int>(v.width), static_cast<int>(v.height), kDensity);
    double t = 0.0;
    std::vector<Strike> hits;
    for (int i = 0; i < 40; ++i) {
      hits.push_back(hit_at(-6.0 + 0.31 * i, 1.0 + i));
    }
    glow.update(b, v, setup.curve, default_zones(), hits.data(), static_cast<int>(hits.size()), t);
    return glow.lit();
  };
  InkBuffer a, b;
  const int lit_a = run(a);
  const int lit_b = run(b);
  CHECK(lit_a == lit_b);
  CHECK(a.counts() == b.counts());

  Fixture f;
  const double nan = std::numeric_limits<double>::quiet_NaN();
  const double inf = std::numeric_limits<double>::infinity();
  std::vector<Strike> odd = {hit_at(nan), hit_at(inf), hit_at(1.0, nan), hit_at(1.0, -3.0),
                             hit_at(1.0, inf), hit_at(-inf)};
  odd[4].gravity = 0.0;
  f.frame(odd.data(), static_cast<int>(odd.size()));
  CHECK(f.glow.lit() >= 0);
  for (int i = 0; i < 60; ++i) {
    f.frame();
  }
  CHECK(f.glow.lit() == 0);
  CHECK(f.b.counts() == f.base.counts());

  // Every zone at once: everything laid out is lit, no more.
  std::vector<Strike> all;
  for (int z = 0; z < f.zones.count; ++z) {
    all.push_back(hit_at(bounce::plugin::zone_lower_bound(f.zones.half_width, f.zones.count, z)));
  }
  f.frame(all.data(), static_cast<int>(all.size()));
  MESSAGE("every zone lit: " << f.glow.lit() << " grains of " << f.glow.laid_out());
  CHECK(f.glow.lit() == f.glow.laid_out());

  // While lit: the zones change (a Pitch setting), the line is edited, the view changes, the
  // source becomes Classic: what is lit goes out at once and the paper is as it was.
  f.zones.count += 2;
  f.frame();
  CHECK(f.glow.lit() == 0);
  CHECK(f.b.counts() == f.base.counts());
  f.frame(all.data(), static_cast<int>(all.size()));
  REQUIRE(f.glow.lit() > 0);
  f.line = curve::compile_piecewise_bezier(
      {curve::compile_quadratic_bezier({-6.0, 1.0}, {0.0, 0.0}, {6.0, 1.0})});
  f.frame();
  CHECK(f.glow.lit() == 0);
  CHECK(f.b.counts() == f.base.counts());
  f.frame(all.data(), static_cast<int>(all.size()));
  REQUIRE(f.glow.lit() > 0);
  f.zones = Zones{}; // Classic
  f.frame(all.data(), static_cast<int>(all.size()));
  CHECK(f.glow.lit() == 0);
  CHECK(f.b.counts() == f.base.counts());
  // Zones with a nonsense width light nothing either.
  f.zones = Zones{12, nan};
  f.frame(all.data(), static_cast<int>(all.size()));
  CHECK(f.glow.lit() == 0);
  // A line far off the paper: nothing laid out, nothing lit.
  f.zones = default_zones();
  f.line = curve::compile_piecewise_bezier(
      {curve::compile_quadratic_bezier({-6.0, 1.0e9}, {0.0, 1.0e9}, {6.0, 1.0e9})});
  f.frame(all.data(), static_cast<int>(all.size()));
  CHECK(f.glow.lit() == 0);
  CHECK(f.b.counts() == f.base.counts());
}
