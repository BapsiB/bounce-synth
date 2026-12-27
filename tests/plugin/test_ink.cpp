// SPDX-License-Identifier: GPL-3.0-only
// B5.2: the ink buffer (ink.js ported) and the scene drawn in it. Stamps and lifts cancel
// exactly; a grain's ink is its area; what is off the paper or not a number is refused;
// only touched tiles are flushed, through the paper's lookup table; a scene that does not
// move stamps nothing, and after any number of moves the paper equals one drawn afresh.
// B5.3: the line is a sand bank, raked (eased) to a new shape: a frame never moves more than
// kRakeMovesPerFrame of its grains, however fast the line changes, and once the grains have
// arrived the paper equals one drawn afresh.
// B5.4: hits leave spots and dust, as hard as they were, and relax back to the fresh drawing.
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
using bounce::plugin::ink::kRakeMovesPerFrame;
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

// Frames at 60 per second from `t` until the bank is in place (at most `limit` frames);
// returns how many it took, or -1.
int settle(Scene& scene, InkBuffer& b, const View& v,
           const bounce::core::curve::CompiledPiecewiseBezier& line, const BallSpot* balls,
           int count, double& t, int limit = 600, bool calm = false) {
  for (int f = 1; f <= limit; ++f) {
    t += 1.0 / 60.0;
    scene.update(b, v, line, balls, count, t, calm);
    if (scene.raking() == 0) {
      return f;
    }
  }
  return -1;
}

int luminance(std::uint32_t c) {
  return static_cast<int>(((c >> 16) & 0xff) * 3 + ((c >> 8) & 0xff) * 6 + (c & 0xff));
}

} // namespace

TEST_CASE("soft ink follows fractional moves across tiles and lifts without erasing other ink") {
  InkBuffer b;
  b.resize(80, 80, 2.0);
  b.stamp(34, 32, 3, 1);
  const auto original = b.counts();
  const std::uint8_t column[] = {200, 80, 28};
  b.add_column(69, 63.25, column, 3, 1);
  CHECK(b.count(69, 63) == original[63 * 160 + 69] + 150);
  CHECK(b.count(69, 64) == original[64 * 160 + 69] + 110);
  CHECK(b.count(69, 66) == original[66 * 160 + 69] + 7);
  b.add_column(69, 63.25, column, 3, -1);
  for (double y : {-2.7, -0.5, 0.0, 0.125, 64.999, 159.3, 160.0}) {
    b.add_column(69, y, column, 3, 1);
    b.add_column(69, y, column, 3, -1);
    CHECK(b.counts() == original);
  }
}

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
  double t = 0.0;
  scene.update(b, v, setup.curve, balls.data(), 100, t);
  long grains = scene.line_grains();
  for (int i = 0; i < 100; ++i) {
    grains += scene.pebble_grains(i);
  }
  MESSAGE("line " << scene.line_grains() << " grains, pebble 0 " << scene.pebble_grains(0)
                  << " grains, " << grains << " in all");
  // The line grain by grain (B5.3: a few of the bank's deepest grains fall off the paper).
  CHECK(b.stamps() <= scene.line_grains());
  CHECK(b.stamps() > scene.line_grains() * 95 / 100);
  CHECK(b.patches() == 100);                 // each pebble as one patch
  CHECK(scene.line_grains() > 5000);
  CHECK(scene.pebble_grains(0) > 100);
  b.flush(px.data(), b.device_width(), lut(Paper::White));

  // Nothing moved: no stamp, no tile.
  b.reset_stamps();
  scene.update(b, v, setup.curve, balls.data(), 100, t += 1.0 / 60.0);
  CHECK(b.stamps() == 0);
  CHECK(b.patches() == 0);
  CHECK(b.dirty_tiles() == 0);

  // One ball moves: its pebble is taken away and put back, nothing else.
  balls[7].y -= 0.25;
  scene.update(b, v, setup.curve, balls.data(), 100, t += 1.0 / 60.0);
  CHECK(b.stamps() == 0);
  CHECK(b.patches() == 2);
  // A move that does not reach another device pixel leaves it where it is.
  b.reset_stamps();
  balls[7].y += 1.0e-9;
  scene.update(b, v, setup.curve, balls.data(), 100, t += 1.0 / 60.0);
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
    scene.update(b, v, setup.curve, balls.data(), frame >= 120 && frame < 150 ? 30 : 100,
                 t += 1.0 / 60.0);
  }
  balls[3].x = std::numeric_limits<double>::quiet_NaN(); // a ball nowhere: drawn nowhere
  CHECK(settle(scene, b, v, setup.curve, balls.data(), 100, t) >= 1);

  InkBuffer fresh;
  fresh.resize(954, 524, 2.0);
  Scene again;
  again.update(fresh, v, setup.curve, balls.data(), 100, 0.0);
  CHECK(b.counts() == fresh.counts());

  // Everything lifted (no balls, line off the paper): nothing left.
  bounce::core::curve::CompiledPiecewiseBezier away = setup.curve;
  for (auto& seg : away.segments) {
    for (auto& c : seg.control) {
      c.x += 1000.0;
    }
  }
  CHECK(settle(scene, b, v, away, balls.data(), 0, t) > 0);
  CHECK(all_zero(b));
}

namespace {

struct BankFixture {
  bounce::plugin::LiveSetup setup = bounce::plugin::make_default_live_setup();
  View v{-6.5, 6.5, -1.0, 8.0, 954.0, 524.0};
  InkBuffer b;
  Scene scene;
  std::vector<BallSpot> balls;
  double t = 0.0;

  BankFixture() {
    setup.line_count = 100;
    bounce::plugin::regenerate_line_balls(setup);
    for (const auto& ball : setup.balls) {
      balls.push_back({ball.init.x0, ball.init.y0, false});
    }
    b.resize(954, 524, 2.0);
    scene.update(b, v, setup.curve, balls.data(), 100, t);
  }
  // The centre handle moved to height `y` (both segments share it).
  void centre(double y) {
    setup.curve.segments[0].control[2].y = y;
    setup.curve.segments[1].control[0].y = y;
  }
  // One frame 1/60 s later; returns the grains stamped or lifted.
  long frame(bool calm = false) {
    b.reset_stamps();
    scene.update(b, v, setup.curve, balls.data(), 100, t += 1.0 / 60.0, calm);
    return b.stamps();
  }
  std::vector<std::uint16_t> fresh() const {
    InkBuffer f;
    f.resize(954, 524, 2.0);
    Scene again;
    again.update(f, v, setup.curve, balls.data(), 100, 0.0);
    return f.counts();
  }
};

} // namespace

TEST_CASE("B5.3 ink bank: the line is a sand bank, drawn whole at once on a new paper") {
  BankFixture fx;
  MESSAGE("bank " << fx.scene.line_grains() << " grains");
  CHECK(fx.scene.line_grains() > 20000);
  CHECK(fx.scene.line_grains() < 30000);
  CHECK(fx.scene.raking() == 0); // a first draw puts every grain in place
  CHECK(fx.b.counts() == fx.fresh());
  // Most of the bank's ink lies under the line: the ink in a band 60 px high just above
  // the default line's lowest point (y = 0.5 at x = 0) and in one just below, centre column.
  const int col = fx.b.device_width() / 2;
  const double k = fx.b.density();
  const int line_y = static_cast<int>(fx.v.sy(0.5) * k);
  const int band = static_cast<int>(60 * k);
  long above = 0, below = 0;
  for (int py = line_y - band; py < line_y + band; ++py) {
    for (int px = col - 20; px <= col + 20; ++px) {
      (py < line_y ? above : below) += fx.b.count(px, py);
    }
  }
  MESSAGE("centre column: ink above the line " << above << ", below " << below);
  CHECK(below > 4 * above);
  // A new size (or density) puts the bank in place at once too.
  fx.v.width = 900.0;
  fx.b.reset_stamps();
  fx.scene.update(fx.b, fx.v, fx.setup.curve, fx.balls.data(), 100, fx.t += 1.0 / 60.0);
  CHECK(fx.scene.raking() == 0);
  CHECK(fx.b.stamps() > fx.scene.line_grains()); // lifted and stamped, in one frame
  CHECK(fx.b.stamps() <= 2L * fx.scene.line_grains());
}

TEST_CASE("B5.3 ink bank: an edit rakes the grains over several frames, then they rest in place") {
  BankFixture fx;
  const auto before = fx.b.counts();
  fx.centre(2.5); // the centre handle 2 units up
  const long first = fx.frame();
  // The grains set off (lifted and stamped again), but not all of them, and not all the way.
  CHECK(first > 0);
  CHECK(first <= 2L * kRakeMovesPerFrame);
  CHECK(fx.scene.raking() > 0);
  CHECK(fx.b.counts() != before);
  CHECK(fx.b.counts() != fx.fresh());
  int frames = 1;
  long worst = first;
  while (fx.scene.raking() > 0 && frames < 600) {
    worst = std::max(worst, fx.frame());
    ++frames;
  }
  MESSAGE("raked into place in " << frames << " frames (" << frames * 1000 / 60
                                 << " ms at 60 fps), worst frame " << worst << " stamps");
  CHECK(fx.scene.raking() == 0);
  CHECK(frames > 3);   // eased: not a redraw
  CHECK(frames < 120); // and in place within 2 s
  CHECK(worst <= 2L * kRakeMovesPerFrame);
  CHECK(fx.b.counts() == fx.fresh()); // exactly where a fresh drawing puts them
  std::vector<std::uint32_t> px(static_cast<std::size_t>(fx.b.device_width()) *
                                static_cast<std::size_t>(fx.b.device_height()));
  fx.b.flush(px.data(), fx.b.device_width(), lut(Paper::White));
  CHECK(fx.frame() == 0); // then still frames do nothing
  CHECK(fx.b.dirty_tiles() == 0);
}

TEST_CASE("B5.3 ink bank: a fast drag never moves more than the cap in a frame") {
  BankFixture fx;
  long worst = 0;
  for (int f = 0; f < 240; ++f) {
    fx.centre(0.5 + 3.0 * std::sin(f * 0.6)); // up to 1.8 units a frame
    if (f % 37 == 0) {
      fx.setup.curve.segments[0].control[0].y = 3.0 + (f % 3); // and an end now and then
      fx.setup.curve.segments[1].control[2].y = 3.0 + (f % 3);
    }
    worst = std::max(worst, fx.frame());
  }
  MESSAGE("fast drag: worst frame " << worst << " stamps (cap " << 2 * kRakeMovesPerFrame << ")");
  CHECK(worst <= 2L * kRakeMovesPerFrame);
  CHECK(settle(fx.scene, fx.b, fx.v, fx.setup.curve, fx.balls.data(), 100, fx.t) > 0);
  CHECK(fx.b.counts() == fx.fresh());
}

TEST_CASE("B5.3 ink bank: reduced motion jumps; odd clocks and a line with no place do no harm") {
  BankFixture fx;
  fx.centre(3.0);
  // Calm: each grain goes straight to its place; only the cap spreads them over frames.
  const int calm = settle(fx.scene, fx.b, fx.v, fx.setup.curve, fx.balls.data(), 100, fx.t, 600,
                          true);
  const int bound = (fx.scene.line_grains() + kRakeMovesPerFrame - 1) / kRakeMovesPerFrame;
  MESSAGE("reduced motion: in place in " << calm << " frames");
  CHECK(calm >= 1);
  CHECK(calm <= bound);
  CHECK(fx.b.counts() == fx.fresh());

  // A clock that stands still or runs back: nothing breaks, and grains wait (only those
  // already within reach of their new places are put on them).
  fx.centre(1.0);
  fx.b.reset_stamps();
  fx.scene.update(fx.b, fx.v, fx.setup.curve, fx.balls.data(), 100, fx.t);
  CHECK(fx.b.stamps() < fx.scene.line_grains() / 100);
  fx.b.reset_stamps();
  fx.scene.update(fx.b, fx.v, fx.setup.curve, fx.balls.data(), 100, fx.t - 5.0);
  CHECK(fx.b.stamps() == 0);
  CHECK(fx.scene.raking() > 0);
  // A long pause (the window hidden): the next frame puts them in place, cap permitting.
  fx.t += 30.0;
  CHECK(settle(fx.scene, fx.b, fx.v, fx.setup.curve, fx.balls.data(), 100, fx.t) <= bound);
  CHECK(fx.b.counts() == fx.fresh());

  // A line that is not a number anywhere: its grains leave the paper; back again, they return.
  const auto good = fx.setup.curve;
  for (auto& seg : fx.setup.curve.segments) {
    seg.control[1].y = std::numeric_limits<double>::quiet_NaN();
  }
  CHECK(settle(fx.scene, fx.b, fx.v, fx.setup.curve, fx.balls.data(), 0, fx.t) > 0);
  CHECK(all_zero(fx.b));
  fx.setup.curve = good;
  CHECK(settle(fx.scene, fx.b, fx.v, fx.setup.curve, fx.balls.data(), 100, fx.t) > 0);
  CHECK(fx.b.counts() == fx.fresh());
}

// B5.4: what a hit leaves on the paper. A hit packs grains into its spot just under the
// surface and throws a puff of dust along the normal, more and higher the harder it is; the
// dust lands on the bank; every grain lifts again within seconds, leaving the paper exactly
// as a fresh drawing; however many hits come, the dust and resting grains stay capped.
namespace {

using bounce::plugin::ink::kMaxDustFlying;
using bounce::plugin::ink::kMaxResting;
using bounce::plugin::ink::Strike;

// A hit at the default line's lowest point (x = 0, y = 0.5), straight down.
Strike bottom_hit(double speed, std::uint32_t seed = 1) {
  return {0.0, 0.5, 0.0, 1.0, speed, 11.0, seed};
}

struct HitFixture : BankFixture {
  // One frame 1/60 s later with `n` strikes; returns the grains stamped or lifted.
  long strike(const Strike* s, int n, bool calm = false) {
    b.reset_stamps();
    scene.update(b, v, setup.curve, balls.data(), 100, t += 1.0 / 60.0, calm, s, n);
    return b.stamps();
  }
  // Frames until no dust flies and nothing rests (at most `seconds`); false if not.
  bool relax(double seconds = 12.0) {
    for (int f = 0; f < static_cast<int>(seconds * 60.0); ++f) {
      frame();
      if (scene.dust_flying() == 0 && scene.resting() == 0) {
        return true;
      }
    }
    return false;
  }
  // Ink beyond the fresh drawing, per device pixel (negative: less).
  std::vector<int> extra() const {
    const auto f = fresh();
    std::vector<int> d(f.size());
    for (std::size_t i = 0; i < f.size(); ++i) {
      d[i] = static_cast<int>(b.counts()[i]) - static_cast<int>(f[i]);
    }
    return d;
  }
};

struct Spread {
  long ink = 0;      // extra ink in all
  long spot = 0;     // extra ink within 14 px of the hit point
  double width = 0;  // canvas px between the leftmost and rightmost extra ink
  double height = 0; // canvas px from the hit point up to the highest extra ink
};

Spread spread(const HitFixture& fx) {
  const auto d = fx.extra();
  const double k = fx.b.density();
  const double hx = fx.v.sx(0.0) * k;
  const double hy = fx.v.sy(0.5) * k;
  Spread s;
  int x0 = fx.b.device_width(), x1 = -1, ytop = fx.b.device_height();
  for (int py = 0; py < fx.b.device_height(); ++py) {
    for (int px = 0; px < fx.b.device_width(); ++px) {
      const int e = d[static_cast<std::size_t>(py) * static_cast<std::size_t>(fx.b.device_width()) +
                      static_cast<std::size_t>(px)];
      if (e <= 0) {
        continue;
      }
      s.ink += e;
      if (std::hypot(px - hx, py - hy) < 14.0 * k) {
        s.spot += e;
      }
      x0 = std::min(x0, px);
      x1 = std::max(x1, px);
      ytop = std::min(ytop, py);
    }
  }
  s.width = x1 >= x0 ? (x1 - x0) / k : 0.0;
  s.height = std::max(0.0, (hy - ytop) / k);
  return s;
}

} // namespace

TEST_CASE("ink ripples disappear with reduced motion, timeout or a long frame gap") {
  HitFixture active, quiet;
  const Strike hit = bottom_hit(12.0, 5);
  active.strike(&hit, 1);
  quiet.strike(&hit, 1);
  // Both scenes have identical dust in flight. Only the ring is removed.
  active.frame();
  quiet.frame(true);
  CHECK(active.scene.ripples()[0].age > 0);
  CHECK(quiet.scene.ripples()[0].age < 0);
  CHECK(active.b.counts() == quiet.b.counts()); // coloured rings are a separate layer
  active.t += 0.7;
  quiet.t += 0.7;
  active.frame();
  quiet.frame();
  CHECK(active.b.counts() == quiet.b.counts());

  CHECK(active.scene.ripples()[0].age < 0);
  active.strike(&hit, 1);
  active.t += 20.0;
  active.frame();
  CHECK(active.scene.ripples()[1].age < 0);
  REQUIRE(active.relax()); // let the original dust finish settling
  CHECK(active.b.counts() == active.fresh());
  CHECK(active.frame() == 0);
}

TEST_CASE("B5.4 ink hits: a spot darkens where the ball struck, dust flies as hard as the hit") {
  // A soft hit (a fall of about 0.2 units) and a hard one (a fall of 6.5).
  HitFixture soft, hard;
  const Strike s = bottom_hit(2.0, 5);
  const Strike h = bottom_hit(12.0, 5);
  CHECK(Scene::strength(2.0, 11.0) < 0.2);
  CHECK(Scene::strength(12.0, 11.0) == 1.0);
  // The same fall at another gravity is as hard (the speed scales with its root).
  CHECK(Scene::strength(2.0 * std::sqrt(3.0), 33.0) == doctest::Approx(Scene::strength(2.0, 11.0)));
  soft.strike(&s, 1);
  hard.strike(&h, 1);
  MESSAGE("soft hit: " << soft.scene.dust_flying() << " dust, " << soft.scene.resting()
                       << " in the spot; hard hit: " << hard.scene.dust_flying() << " dust, "
                       << hard.scene.resting() << " in the spot");
  CHECK(soft.scene.resting() > 0);
  CHECK(hard.scene.resting() > soft.scene.resting());
  CHECK(hard.scene.dust_flying() > 2 * soft.scene.dust_flying());
  CHECK(hard.scene.dust_flying() <= 2 * bounce::plugin::ink::kDustPerHit);

  // Where: right after the hit, the extra ink is at the hit point (the spot, and the dust
  // just thrown off it).
  const Spread s0 = spread(soft);
  const Spread h0 = spread(hard);
  CHECK(s0.spot > 0);
  CHECK(h0.spot > s0.spot);
  CHECK(h0.spot >= h0.ink * 9 / 10);

  // How hard: in flight, the hard hit's dust rises higher; once it has landed it lies wider.
  double s_high = 0.0, h_high = 0.0;
  for (int f = 0; f < 30; ++f) {
    soft.frame();
    hard.frame();
    s_high = std::max(s_high, spread(soft).height);
    h_high = std::max(h_high, spread(hard).height);
  }
  for (int f = 0; f < 120 && (soft.scene.dust_flying() > 0 || hard.scene.dust_flying() > 0); ++f) {
    soft.frame();
    hard.frame();
  }
  CHECK(soft.scene.dust_flying() == 0);
  CHECK(hard.scene.dust_flying() == 0);
  const Spread s1 = spread(soft);
  const Spread h1 = spread(hard);
  MESSAGE("dust rose " << s_high << " px (soft) and " << h_high << " px (hard); landed over "
                       << s1.width << " px (soft) and " << h1.width << " px (hard)");
  CHECK(h_high > 2.0 * s_high);
  CHECK(h1.width > s1.width);
  CHECK(h1.ink > s1.ink);
  // Where, once the dust has settled: the spot stands as a heap on the line's edge (the
  // bank under the surface is already full ink; on it, packed grains would not show).
  auto heap = [](const HitFixture& fx) {
    const auto d = fx.extra();
    const double k = fx.b.density();
    const double hx = fx.v.sx(0.0) * k;
    const double hy = fx.v.sy(0.5) * k;
    long ink = 0;
    for (int py = 0; py < static_cast<int>(hy - 1.5 * k); ++py) {
      for (int px = static_cast<int>(hx - 16 * k); px <= static_cast<int>(hx + 16 * k); ++px) {
        ink += std::max(0, d[static_cast<std::size_t>(py) *
                                 static_cast<std::size_t>(fx.b.device_width()) +
                             static_cast<std::size_t>(px)]);
      }
    }
    return ink;
  };
  MESSAGE("heap above the line's edge: " << heap(soft) << " (soft), " << heap(hard) << " (hard)");
  CHECK(heap(soft) > 0);
  CHECK(heap(hard) > 2 * heap(soft));

  // Relaxing: within 9 s of the last landing every grain has lifted, and the paper is
  // exactly as drawn afresh.
  CHECK(soft.relax());
  CHECK(hard.relax());
  CHECK(soft.b.counts() == soft.fresh());
  CHECK(hard.b.counts() == hard.fresh());
}

TEST_CASE("B5.4 ink hits: the spot relaxes gradually, the dust over a few seconds") {
  HitFixture fx;
  const Strike h = bottom_hit(12.0, 9);
  fx.strike(&h, 1);
  const long at_hit = spread(fx).spot;
  std::vector<long> spot; // once a second
  for (int sec = 1; sec <= 10; ++sec) {
    for (int f = 0; f < 60; ++f) {
      fx.frame();
    }
    spot.push_back(spread(fx).spot);
  }
  MESSAGE("ink at the spot: " << at_hit << " at the hit, then each second: " << spot[0] << " "
                              << spot[1] << " " << spot[2] << " " << spot[3] << " " << spot[4]
                              << " " << spot[5] << " " << spot[6] << " " << spot[7] << " "
                              << spot[8] << " " << spot[9]);
  CHECK(spot[3] > spot[0] / 2);  // still dark after 4 s (only landed dust has gone)
  CHECK(spot[5] < spot[3]);       // fading, grain by grain, from 5 s
  CHECK(spot[6] < spot[5]);
  CHECK(spot[7] < spot[6]);
  CHECK(spot[7] > 0);
  CHECK(spot[9] == 0);            // gone after 9 s
  CHECK(fx.b.counts() == fx.fresh());
}

TEST_CASE("B5.4 ink hits: the same hits leave the same marks; reduced motion throws no dust") {
  HitFixture a, b;
  std::vector<Strike> hits;
  for (int i = 0; i < 20; ++i) {
    const double x = -4.0 + 0.4 * i;
    hits.push_back({x, 0.5 + 5.5 * x * x / 36.0, 0.0, 1.0, 3.0 + 0.4 * i, 11.0,
                    static_cast<std::uint32_t>(i)});
  }
  a.strike(hits.data(), 20);
  b.strike(hits.data(), 20);
  for (int f = 0; f < 40; ++f) {
    a.frame();
    b.frame();
  }
  CHECK(a.b.counts() == b.b.counts());

  HitFixture calm;
  calm.strike(hits.data(), 20, true);
  CHECK(calm.scene.dust_flying() == 0);
  CHECK(calm.scene.resting() > a.scene.resting() / 2); // spots, and the dust where it would land
  CHECK(calm.relax());
  CHECK(calm.b.counts() == calm.fresh());
}

TEST_CASE("B5.4 ink hits: a storm of hits stays capped; odd hits and a new paper do no harm") {
  HitFixture fx;
  std::vector<Strike> storm;
  for (int i = 0; i < 3000; ++i) {
    const double x = -5.5 + 11.0 * (i % 97) / 96.0;
    storm.push_back({x, 0.5 + 5.5 * x * x / 36.0, 0.0, 1.0, 40.0, 11.0,
                     static_cast<std::uint32_t>(i)});
  }
  long worst = 0;
  for (int f = 0; f < 10; ++f) {
    worst = std::max(worst, fx.strike(storm.data(), static_cast<int>(storm.size())));
    CHECK(fx.scene.dust_flying() <= kMaxDustFlying);
    CHECK(fx.scene.resting() <= kMaxResting);
  }
  MESSAGE("3000 hits a frame: " << fx.scene.dust_flying() << " dust flying, "
                                << fx.scene.resting() << " resting, worst frame " << worst
                                << " stamps");
  CHECK(fx.scene.dust_flying() > kMaxDustFlying * 9 / 10); // the cap, less what landed
  CHECK(fx.scene.resting() == kMaxResting);

  // Not a number, off the paper, a zero normal, no speed, a gravity of zero or below.
  const double nan = std::numeric_limits<double>::quiet_NaN();
  const double inf = std::numeric_limits<double>::infinity();
  const std::vector<Strike> odd = {
      {nan, 0.5, 0.0, 1.0, 12.0, 11.0, 1}, {0.0, inf, 0.0, 1.0, 12.0, 11.0, 2},
      {0.0, 0.5, nan, 1.0, 12.0, 11.0, 3}, {1.0e9, 0.5, 0.0, 1.0, 12.0, 11.0, 4},
      {0.0, 0.5, 0.0, 0.0, 12.0, 11.0, 5}, {0.0, 0.5, 0.0, 1.0, nan, 11.0, 6},
      {0.0, 0.5, 0.0, 1.0, -3.0, 11.0, 7}, {0.0, 0.5, 0.0, 1.0, 12.0, 0.0, 8},
      {0.0, 0.5, 0.0, 1.0, 12.0, -5.0, 9}, {0.0, 0.5, 0.0, -1.0, 1.0e6, nan, 10},
  };
  fx.strike(odd.data(), static_cast<int>(odd.size()));
  CHECK(fx.relax());
  CHECK(fx.b.counts() == fx.fresh());

  // Dust in flight when the paper changes size: all of it goes with the old paper.
  const Strike h = bottom_hit(12.0);
  fx.strike(&h, 1);
  REQUIRE(fx.scene.dust_flying() > 0);
  fx.v.width = 900.0;
  fx.frame();
  CHECK(fx.scene.dust_flying() == 0);
  CHECK(fx.scene.resting() == 0);
  CHECK(fx.b.counts() == fx.fresh());
}

TEST_CASE("B5.4 ink hits: an edited line takes the hits' marks with it") {
  HitFixture fx;
  const Strike h = bottom_hit(12.0);
  fx.strike(&h, 1);
  for (int f = 0; f < 30; ++f) {
    fx.frame(); // some dust lands, some still flies
  }
  REQUIRE(fx.scene.resting() > 0);
  fx.centre(2.5);
  fx.frame();
  CHECK(fx.scene.dust_flying() == 0);
  CHECK(fx.scene.resting() == 0);
  for (int f = 0; f < 600 && fx.scene.raking() > 0; ++f) {
    fx.frame();
  }
  CHECK(fx.b.counts() == fx.fresh()); // nothing left where the old line was
}

TEST_CASE("ink bank: beneath a sharp spike no grain shows above the line") {
  // A thin spike on a flat line: an upright riser at x = -2 up to y = 6, a slope back down to
  // y = 1 at x = 0. The bank fans out beneath each side by up to ~100 px; without clipping,
  // the grains under one side passed through the other and lay in the air beside the spike.
  namespace cv = bounce::core::curve;
  auto straight = [](cv::Vec2 a, cv::Vec2 b) {
    return cv::compile_quadratic_bezier(a, {(a.x + b.x) / 2.0, (a.y + b.y) / 2.0}, b);
  };
  const auto line = cv::compile_piecewise_bezier({straight({-6.0, 1.0}, {-2.0, 1.0}),
                                                  straight({-2.0, 1.0}, {-2.0, 6.0}),
                                                  straight({-2.0, 6.0}, {0.0, 1.0}),
                                                  straight({0.0, 1.0}, {6.0, 1.0})});
  const View v{-6.5, 6.5, -1.0, 8.0, 954.0, 524.0};
  InkBuffer b;
  b.resize(954, 524, 2.0);
  Scene scene;
  scene.update(b, v, line, nullptr, 0, 0.0);
  // The line's top at world x, and the ink more than 3 canvas px above it.
  auto top = [](double x) { return x > -2.0 && x < 0.0 ? 6.0 - 2.5 * (x + 2.0) : 1.0; };
  const double k = b.density();
  const double margin = 3.0 * (v.y_max - v.y_min) / v.height; // world units
  long above = 0, below = 0;
  for (int py = 0; py < b.device_height(); ++py) {
    for (int px = 0; px < b.device_width(); ++px) {
      const double wx = v.x_min + (px + 0.5) / k / v.width * (v.x_max - v.x_min);
      const double wy = v.y_min + (v.height - (py + 0.5) / k) / v.height * (v.y_max - v.y_min);
      // Beside the riser, its 3 px on either side are its own edge: not counted.
      if (std::abs(wx + 2.0) < margin) {
        continue;
      }
      (wy > top(wx) + margin ? above : below) += b.count(px, py);
    }
  }
  MESSAGE("spike: ink above the line " << above << ", on and below it " << below);
  CHECK(above == 0);
  CHECK(below > 0);
}
