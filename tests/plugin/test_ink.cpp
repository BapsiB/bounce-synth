// SPDX-License-Identifier: GPL-3.0-only
// B5.2: the ink buffer (ink.js ported) and the scene drawn in it. Stamps and lifts cancel
// exactly; a grain's ink is its area; what is off the paper or not a number is refused;
// only touched tiles are flushed, through the paper's lookup table; a scene that does not
// move stamps nothing, and after any number of moves the paper equals one drawn afresh.
#include "ink_buffer.hpp"
#include "ink_scene.hpp"
#include "live_playback.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <numeric>
#include <random>
#include <utility>
#include <vector>

using bounce::plugin::ink::BallSpot;
using bounce::plugin::ink::InkBuffer;
using bounce::plugin::ink::kLutLength;
using bounce::plugin::ink::kTile;
using bounce::plugin::ink::lut;
using bounce::plugin::ink::Paper;
using bounce::plugin::ink::Scene;
using bounce::plugin::ink::View;

namespace {

long total_ink(const InkBuffer& b) {
  long s = 0;
  for (auto v : b.counts()) {
    s += v;
  }
  return s;
}

bool all_zero(const InkBuffer& b) {
  return std::all_of(b.counts().begin(), b.counts().end(), [](std::uint16_t v) { return v == 0; });
}

int luminance(std::uint32_t c) {
  return static_cast<int>(((c >> 16) & 0xff) * 3 + ((c >> 8) & 0xff) * 6 + (c & 0xff));
}

} // namespace

TEST_CASE("B5.2 ink: stamps and lifts cancel exactly, in any order") {
  InkBuffer b;
  b.resize(300, 200, 2.0);
  struct G {
    double x, y, s, w;
  };
  std::mt19937 rng(5);
  std::uniform_real_distribution<double> ux(-4.0, 304.0), uy(-4.0, 204.0), us(0.3, 2.8),
      uw(0.2, 1.0);
  std::vector<G> grains(200000);
  for (auto& g : grains) {
    g = {ux(rng), uy(rng), us(rng), uw(rng)};
    b.stamp(g.x, g.y, g.s, 1, g.w);
  }
  const auto peak = *std::max_element(b.counts().begin(), b.counts().end());
  std::shuffle(grains.begin(), grains.end(), rng);
  for (const auto& g : grains) {
    b.stamp(g.x, g.y, g.s, -1, g.w);
  }
  MESSAGE("200 000 grains on 300 x 200 px at 2x: peak count " << peak << ", then all lifted");
  CHECK(peak > 255); // piles above full ink happen
  CHECK(all_zero(b));
}

TEST_CASE("B5.2 ink: a grain's ink is its area") {
  InkBuffer b;
  b.resize(40, 40, 1.0);
  b.stamp(10.5, 10.5, 1.0, 1); // exactly one pixel
  CHECK(b.count(10, 10) == 255);
  CHECK(total_ink(b) == 255);
  b.stamp(10.5, 10.5, 1.0, -1);
  b.stamp(20.0, 20.0, 1.0, 1); // a quarter on each of four pixels: 63.75 rounds to 64
  CHECK(b.count(19, 19) == 64);
  CHECK(b.count(20, 20) == 64);
  CHECK(total_ink(b) == 256);
  b.stamp(20.0, 20.0, 1.0, -1);
  CHECK(all_zero(b));

  // At 2x a grain of side s covers (2 s)^2 device px; each pixel rounds by at most 1/2.
  InkBuffer k2;
  k2.resize(40, 40, 2.0);
  std::mt19937 rng(9);
  std::uniform_real_distribution<double> u(5.0, 35.0), us(0.4, 3.0), uw(0.1, 1.0);
  for (int i = 0; i < 500; ++i) {
    const double x = u(rng), y = u(rng), s = us(rng), w = uw(rng);
    k2.stamp(x, y, s, 1, w);
    const double area = 4.0 * s * s * 255.0 * w;
    const double pixels = std::pow(std::ceil(2.0 * s) + 1.0, 2.0);
    CHECK(std::abs(static_cast<double>(total_ink(k2)) - area) <= 0.5 * pixels);
    k2.stamp(x, y, s, -1, w);
    REQUIRE(all_zero(k2));
  }
}

TEST_CASE("B5.2 ink: off the paper and not-a-number are refused; edges are clipped") {
  InkBuffer b;
  b.resize(100, 50, 2.0);
  const double nan = std::numeric_limits<double>::quiet_NaN();
  const double inf = std::numeric_limits<double>::infinity();
  b.stamp(-100.0, 5.0, 1.0, 1);
  b.stamp(5.0, 70.0, 1.0, 1);
  b.stamp(nan, 5.0, 1.0, 1);
  b.stamp(5.0, nan, 1.0, 1);
  b.stamp(5.0, 5.0, nan, 1);
  b.stamp(inf, 5.0, 1.0, 1);
  b.stamp(-inf, 5.0, 1.0, 1);
  b.stamp(5.0, 5.0, -1.0, 1);
  b.stamp(5.0, 5.0, 1.0, 1, nan);
  b.stamp(5.0, 5.0, 1.0, 1, -1.0);
  CHECK(b.stamps() == 0);
  CHECK(all_zero(b));

  // Partly off: only the part on the paper is inked, and lifting it leaves nothing.
  b.stamp(0.0, 0.0, 2.0, 1); // a quarter of it on the paper: 2 x 2 device px
  CHECK(b.stamps() == 1);
  CHECK(total_ink(b) == 4 * 255);
  b.stamp(100.0, 50.0, 2.0, 1);
  CHECK(total_ink(b) == 8 * 255);
  // Infinite side: the whole paper, as a clipped grain, and back.
  b.stamp(50.0, 25.0, inf, 1);
  CHECK(b.count(0, 0) == 255 + 255);
  b.stamp(50.0, 25.0, inf, -1);
  b.stamp(0.0, 0.0, 2.0, -1);
  b.stamp(100.0, 50.0, 2.0, -1);
  CHECK(all_zero(b));
}

TEST_CASE("B5.2 ink: only touched tiles are flushed, through the paper's table") {
  InkBuffer b;
  b.resize(200, 100, 2.0); // 400 x 200 device px: 7 x 4 tiles
  CHECK(b.device_width() == 400);
  CHECK(b.device_height() == 200);
  std::vector<std::uint32_t> px(400 * 200, 0u);
  CHECK(b.dirty_tiles() == 7 * 4); // a new buffer: everything
  CHECK(b.flush(px.data(), 400, lut(Paper::White)) == 28);
  CHECK(std::all_of(px.begin(), px.end(), [](std::uint32_t c) { return c == 0xffffffffu; }));
  CHECK(b.flush(px.data(), 400, lut(Paper::White)) == 0);

  b.stamp(40.0, 10.0, 1.0, 1); // device (79 … 81, 19 … 21): tile (1, 0)
  CHECK(b.dirty_tiles() == 1);
  CHECK(b.flush(px.data(), 400, lut(Paper::White)) == 1);
  const auto r = b.flushed(0);
  CHECK(r.x == kTile);
  CHECK(r.y == 0);
  CHECK(r.w == kTile);
  CHECK(r.h == kTile);
  CHECK(px[20 * 400 + 80] == lut(Paper::White)[b.count(80, 20)]);
  CHECK(px[20 * 400 + 80] == 0xff18211bu); // full ink on white paper

  b.stamp(64.0, 64.0, 2.0, 1); // device (126 … 130) across the corner of four tiles
  CHECK(b.dirty_tiles() == 4);
  // The last tiles are cut by the edge: 400 = 6 x 64 + 16, 200 = 3 x 64 + 8.
  CHECK(b.tile_rect(27).w == 16);
  CHECK(b.tile_rect(27).h == 8);
  // Paper change: everything again.
  b.mark_all();
  CHECK(b.flush(px.data(), 400, lut(Paper::Dark)) == 28);
  CHECK(px[0] == 0xff151a16u);
}

TEST_CASE("B5.2 ink: a patch is its grains, and patches cancel exactly") {
  std::mt19937 rng(11);
  std::uniform_real_distribution<double> uo(-9.0, 9.0), us(0.65, 1.25);
  std::vector<float> gx(260), gy(260), gs(260);
  for (std::size_t i = 0; i < gx.size(); ++i) {
    gx[i] = static_cast<float>(uo(rng));
    gy[i] = static_cast<float>(uo(rng));
    gs[i] = static_cast<float>(us(rng));
  }
  const auto patch = bounce::plugin::ink::make_patch(gx.data(), gy.data(), gs.data(), 260, 1.0, 2.0);
  long ink = std::accumulate(patch.counts.begin(), patch.counts.end(), 0L);
  double area = 0.0;
  for (float s : gs) {
    area += 4.0 * s * s * 255.0;
  }
  MESSAGE("patch " << patch.w << " x " << patch.h << " device px, ink " << ink << " for "
                   << area << " of grains");
  CHECK(std::abs(static_cast<double>(ink) - area) <= 0.5 * 9.0 * 260.0);

  // The patch at an anchor is the grains stamped there (each pixel within 1 of rounding).
  InkBuffer a, g;
  a.resize(60, 60, 2.0);
  g.resize(60, 60, 2.0);
  a.add_patch(patch, 60, 60, 1); // anchor at device (60, 60) = logical (30, 30)
  for (std::size_t i = 0; i < gx.size(); ++i) {
    g.stamp(30.0 + gx[i], 30.0 + gy[i], gs[i], 1);
  }
  int worst = 0;
  for (std::size_t i = 0; i < a.counts().size(); ++i) {
    worst = std::max(worst, std::abs(int(a.counts()[i]) - int(g.counts()[i])));
  }
  CHECK(worst <= 1);

  // Many patches, some partly or wholly off the paper, taken away in another order.
  InkBuffer b;
  b.resize(120, 80, 2.0);
  std::uniform_int_distribution<int> ux(-60, 300), uy(-60, 220);
  std::vector<std::pair<int, int>> at(3000);
  for (auto& p : at) {
    p = {ux(rng), uy(rng)};
    b.add_patch(patch, p.first, p.second, 1);
  }
  CHECK(!all_zero(b));
  std::shuffle(at.begin(), at.end(), rng);
  for (const auto& p : at) {
    b.add_patch(patch, p.first, p.second, -1);
  }
  CHECK(all_zero(b));
  b.reset_stamps();
  b.add_patch(patch, -1000, 10, 1); // wholly off: refused, not counted
  CHECK(b.patches() == 0);
}

TEST_CASE("B5.2 ink: the two papers' tables") {
  const auto& w = lut(Paper::White);
  const auto& d = lut(Paper::Dark);
  CHECK(w[0] == 0xffffffffu); // white paper
  CHECK(w[255] == 0xff18211bu); // full ink
  CHECK(d[0] == 0xff151a16u);
  CHECK(d[255] == 0xffb9b39fu);
  bool darker = true, brighter = true;
  for (int i = 1; i < kLutLength; ++i) {
    darker = darker && luminance(w[static_cast<std::size_t>(i)]) <=
                           luminance(w[static_cast<std::size_t>(i - 1)]);
    brighter = brighter && luminance(d[static_cast<std::size_t>(i)]) >=
                               luminance(d[static_cast<std::size_t>(i - 1)]);
  }
  CHECK(darker);   // more ink, darker, piles darkest (white paper)
  CHECK(brighter); // more ink, brighter, piles brightest (dark paper)
  CHECK(luminance(w[kLutLength - 1]) < luminance(w[255]));
  CHECK(luminance(d[kLutLength - 1]) > luminance(d[255]));

  // A count past the table draws as its last entry.
  InkBuffer b;
  b.resize(1, 1, 1.0);
  for (int i = 0; i < 40; ++i) {
    b.stamp(0.5, 0.5, 1.0, 1); // 40 x 255 = 10 200 > 3570
  }
  std::uint32_t px = 0;
  b.flush(&px, 1, w);
  CHECK(px == w[kLutLength - 1]);
}

TEST_CASE("B5.2 ink scene: still frames stamp nothing; after any moves the paper is as if drawn afresh") {
  auto setup = bounce::plugin::make_default_live_setup();
  setup.line_count = 100;
  bounce::plugin::regenerate_line_balls(setup);
  const View view{-6.5, 6.5, -1.0, 8.0};

  InkBuffer b;
  b.resize(954, 524, 2.0);
  std::vector<std::uint32_t> px(static_cast<std::size_t>(b.device_width()) * b.device_height());
  Scene scene;
  std::vector<BallSpot> balls;
  for (const auto& ball : setup.balls) {
    balls.push_back({ball.init.x0, ball.init.y0, false});
  }
  View v = view;
  v.width = 954;
  v.height = 524;
  scene.update(b, v, setup.curve, balls.data(), 100);
  long grains = scene.line_grains();
  for (int i = 0; i < 100; ++i) {
    grains += scene.pebble_grains(i);
  }
  MESSAGE("line " << scene.line_grains() << " grains, pebble 0 " << scene.pebble_grains(0)
                  << " grains, " << grains << " in all");
  CHECK(b.stamps() == scene.line_grains()); // the line grain by grain
  CHECK(b.patches() == 100);                 // each pebble as one patch
  CHECK(scene.line_grains() > 5000);
  CHECK(scene.pebble_grains(0) > 100);
  b.flush(px.data(), b.device_width(), lut(Paper::White));

  // Nothing moved: no stamp, no tile.
  b.reset_stamps();
  scene.update(b, v, setup.curve, balls.data(), 100);
  CHECK(b.stamps() == 0);
  CHECK(b.patches() == 0);
  CHECK(b.dirty_tiles() == 0);

  // One ball moves: its pebble is taken away and put back, nothing else.
  balls[7].y -= 0.25;
  scene.update(b, v, setup.curve, balls.data(), 100);
  CHECK(b.stamps() == 0);
  CHECK(b.patches() == 2);
  // A move that does not reach another device pixel leaves it where it is.
  b.reset_stamps();
  balls[7].y += 1.0e-9;
  scene.update(b, v, setup.curve, balls.data(), 100);
  CHECK(b.patches() == 0);

  // Many moves, a settled ball, the line reshaped, fewer balls, then more again.
  std::mt19937 rng(3);
  std::uniform_real_distribution<double> ux(-7.0, 7.0), uy(-2.0, 9.0);
  for (int frame = 0; frame < 200; ++frame) {
    for (auto& ball : balls) {
      ball.x = ux(rng);
      ball.y = uy(rng);
      ball.settled = frame % 7 == 0;
    }
    if (frame == 50) {
      setup.curve.segments[0].control[2].y += 1.0;
      setup.curve.segments[1].control[0].y += 1.0;
    }
    scene.update(b, v, setup.curve, balls.data(), frame >= 120 && frame < 150 ? 30 : 100);
  }
  balls[3].x = std::numeric_limits<double>::quiet_NaN(); // a ball nowhere: drawn nowhere
  scene.update(b, v, setup.curve, balls.data(), 100);

  InkBuffer fresh;
  fresh.resize(954, 524, 2.0);
  Scene again;
  again.update(fresh, v, setup.curve, balls.data(), 100);
  CHECK(b.counts() == fresh.counts());

  // Everything lifted (no balls, line off the paper): nothing left.
  bounce::core::curve::CompiledPiecewiseBezier away = setup.curve;
  for (auto& seg : away.segments) {
    for (auto& c : seg.control) {
      c.x += 1000.0;
    }
  }
  scene.update(b, v, away, balls.data(), 0);
  CHECK(all_zero(b));
}
