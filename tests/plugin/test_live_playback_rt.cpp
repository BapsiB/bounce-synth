// SPDX-License-Identifier: GPL-3.0-only
// B1.1: cached real-time playback must give the events of playback with every ball re-solved
// on every step, bit for bit. Checked with each of the engine's two searches, the same one on
// both sides:
//   - the hybrid, the engine's default and what the plugin plays: cached against uncached;
//   - the sampled search, kept by the engine for old replays: its real-time copy, cached,
//     against the frozen engine's own search, uncached (the live path before B1.1).
// The two searches are compared with each other in one case, within a tolerance.
#include "plugin_test_util.hpp"

#include "bounce/live/rt_collision.hpp"
#include "bounce/scenario/calibration_loader.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <map>
#include <random>
#include <string>
#include <vector>

using bounce::plugin::LivePlayback;
using bounce::plugin::LiveSetup;
using bounce::plugin::test::run_events;
using bounce::plugin::test::same_bits;
using bounce::plugin::test::same_event;

namespace {

// Reference: every ball re-solved on every step. `sampled`: with the frozen engine's search
// (the C-004 live path before B1.1); else with the hybrid.
void make_reference(LivePlayback& pb, const LiveSetup& setup, bool sampled) {
  pb.set_collision_search(sampled ? &bounce::plugin::test::engine_search : nullptr);
  pb.set_cache_steps(false);
  pb.reset(setup);
}

// B1.1 path: cached steps. `sampled`: with the real-time copy of the frozen search; else with
// the hybrid (the defaults, as the plugin plays).
void make_rt(LivePlayback& pb, const LiveSetup& setup, bool sampled) {
  pb.set_collision_search(sampled ? &bounce::live::rt::step_ball_next_collision_bezier : nullptr);
  pb.reset(setup);
}

struct Compared {
  std::size_t events = 0;
  bool same = true;
  std::string first_diff;
};

Compared compare_runs(const LiveSetup& setup, double seconds, double block_dur, bool sampled) {
  static LivePlayback ref; // ~40 KB each: static, not on the stack
  static LivePlayback rt;
  make_reference(ref, setup, sampled);
  make_rt(rt, setup, sampled);
  const auto a = run_events(ref, seconds, block_dur);
  const auto b = run_events(rt, seconds, block_dur);
  Compared out;
  out.events = a.size();
  if (a.size() != b.size()) {
    out.same = false;
    out.first_diff = "event count " + std::to_string(a.size()) + " vs " + std::to_string(b.size());
    return out;
  }
  for (std::size_t i = 0; i < a.size(); ++i) {
    if (!same_event(a[i], b[i])) {
      out.same = false;
      out.first_diff = "event " + std::to_string(i);
      return out;
    }
  }
  // Final state: poses, settle / flight-only flags and their reasons.
  for (int i = 0; i < ref.ball_count(); ++i) {
    const auto pa = ref.pose(i, seconds);
    const auto pb = rt.pose(i, seconds);
    const auto da = ref.debug_ball(i);
    const auto db = rt.debug_ball(i);
    if (!same_bits(pa.pos.x, pb.pos.x) || !same_bits(pa.pos.y, pb.pos.y) ||
        pa.settled != pb.settled || da.flight_only != db.flight_only ||
        da.settle_reason != db.settle_reason) {
      out.same = false;
      out.first_diff = "final state of ball " + std::to_string(i);
      return out;
    }
  }
  return out;
}

void check_same(const char* name, const LiveSetup& setup, double seconds, double block_dur) {
  for (const bool sampled : {false, true}) {
    const auto c = compare_runs(setup, seconds, block_dur, sampled);
    const std::string line = std::string(name) + (sampled ? ", sampled search" : ", hybrid search") +
                             ": events=" + std::to_string(c.events) +
                             (c.same ? " identical" : " DIFFER at " + c.first_diff);
    MESSAGE(line);
    CHECK(c.same);
    CHECK(c.events > 0);
  }
}

// The two searches against each other: each ball's hits in order, how far apart at most.
struct Apart {
  std::size_t hybrid = 0, sampled = 0; // events
  bool same_hits = true;               // every ball as many hits with both
  double t = 0.0;                      // seconds
  double x = 0.0;                      // world units
};

Apart searches_apart(const LiveSetup& setup, double seconds, double block_dur) {
  static LivePlayback a;
  static LivePlayback b;
  make_rt(a, setup, false);
  make_rt(b, setup, true);
  const auto ea = run_events(a, seconds, block_dur);
  const auto eb = run_events(b, seconds, block_dur);
  std::map<int, std::vector<bounce::core::events::CollisionEvent>> pa, pb;
  for (const auto& e : ea) {
    pa[e.ball_id].push_back(e);
  }
  for (const auto& e : eb) {
    pb[e.ball_id].push_back(e);
  }
  Apart out;
  out.hybrid = ea.size();
  out.sampled = eb.size();
  for (const auto& [id, va] : pa) {
    const auto& vb = pb[id];
    out.same_hits = out.same_hits && va.size() == vb.size();
    for (std::size_t i = 0; i < std::min(va.size(), vb.size()); ++i) {
      out.t = std::max(out.t, std::abs(va[i].t - vb[i].t));
      out.x = std::max(out.x, std::abs(va[i].s - vb[i].s));
    }
  }
  return out;
}

} // namespace

TEST_CASE("B1.1 cached playback equals uncached, with each search: default and bowl setups") {
  for (int n : {1, 3, 10}) {
    auto setup = bounce::plugin::make_default_live_setup();
    setup.line_count = n;
    bounce::plugin::regenerate_line_balls(setup);
    check_same(("default N=" + std::to_string(n)).c_str(), setup, 20.0, 1.0 / 60.0);
  }
  check_same("bowl N=8, 512-sample blocks", bounce::plugin::test::make_bowl(8, 9.0), 20.0,
             512.0 / 48000.0);
}

TEST_CASE("B1.1 cached playback equals uncached, with each search: bug001 fixture") {
  LiveSetup setup;
  std::string err;
  const std::string path =
      std::string(BOUNCE_SOURCE_DIR) + "/tests/fixtures/bug001.json";
  REQUIRE_MESSAGE(bounce::plugin::load_setup_json(path, setup, err), err);
  check_same("bug001", setup, 30.0, 1.0 / 120.0);
}

TEST_CASE("B1.1 cached playback equals uncached, with each search: calibration Bézier curves") {
  for (const char* rel : {"/data/scenarios/calibration/t17/CF-E3-bezier-settle.json",
                          "/data/scenarios/calibration/t18/CF-E4b-bezier-valley-e1.json"}) {
    bounce::core::scenario::CalibrationScenario sc;
    const std::string path = std::string(BOUNCE_SOURCE_DIR) + rel;
    REQUIRE(bounce::core::scenario::load_calibration_scenario(path.c_str(), sc));
    REQUIRE(sc.curve_family == bounce::core::scenario::ScenarioCurveFamily::PiecewiseBezier);
    LiveSetup setup;
    setup.curve = sc.piecewise_bezier;
    setup.balls.clear();
    for (int i = 0; i < sc.ball_count; ++i) {
      const auto& b = sc.balls[static_cast<std::size_t>(i)];
      bounce::plugin::LiveBallSpec spec;
      spec.ball_id = b.ball_id;
      spec.init = b.init;
      spec.restitution = b.restitution;
      setup.balls.push_back(spec);
      setup.gravity = b.init.g;
    }
    setup.line_count = sc.ball_count;
    check_same(rel, setup, 20.0, 1.0 / 100.0);
  }
}

TEST_CASE("B1.1 cached playback equals uncached, with each search: random setups") {
  std::mt19937_64 rng(4242);
  std::uniform_real_distribution<double> u(0.0, 1.0);
  int compared = 0;
  for (int k = 0; k < 16; ++k) {
    const int n = 1 + static_cast<int>(u(rng) * 6.0);
    const auto setup = bounce::plugin::test::random_live_setup(rng, n);
    const double block = (16.0 + u(rng) * 2000.0) / 48000.0;
    for (const bool sampled : {false, true}) {
      const auto c = compare_runs(setup, 10.0, block, sampled);
      if (!c.same) {
        MESSAGE("random setup " << k << (sampled ? ", sampled search" : ", hybrid search")
                                << " differs at " << c.first_diff);
      }
      CHECK(c.same);
    }
    ++compared;
  }
  CHECK(compared == 16);
}

TEST_CASE("the hybrid and the sampled search play the same hits on these lines, within rounding") {
  // The plugin plays with the hybrid; the sampled search is what it played with before. The
  // two round differently, and a line's curve multiplies that at each hit, so they agree
  // within a tolerance, not bit for bit. Measured on the setups below (10 to 20 s, up to 23
  // hits a ball): at most 5.0e-12 s and 3.2e-11 world units apart (the 100-ball bowl), every
  // ball as many hits with both. The tolerance is 1e-9 of each: 200 and 30 times that, and
  // 20 000 times under a sample at 48 kHz. On lines where one search finds a hit the other
  // misses (some factory presets) they do not agree at all: that is not claimed here.
  constexpr double kApart = 1e-9;
  Apart worst;
  const auto check = [&](const LiveSetup& setup, double seconds) {
    const auto d = searches_apart(setup, seconds, 0.01);
    CHECK(d.hybrid > 0);
    CHECK(d.hybrid == d.sampled);
    CHECK(d.same_hits);
    CHECK(d.t <= kApart);
    CHECK(d.x <= kApart);
    worst.t = std::max(worst.t, d.t);
    worst.x = std::max(worst.x, d.x);
  };
  for (int n : {1, 3, 10}) {
    auto setup = bounce::plugin::make_default_live_setup();
    setup.line_count = n;
    bounce::plugin::regenerate_line_balls(setup);
    check(setup, 20.0);
  }
  check(bounce::plugin::test::make_bowl(8, 9.0), 20.0);
  check(bounce::plugin::test::make_bowl(100, 9.0), 20.0);
  std::mt19937_64 rng(4242);
  std::uniform_real_distribution<double> u(0.0, 1.0);
  for (int k = 0; k < 16; ++k) {
    const int n = 1 + static_cast<int>(u(rng) * 6.0);
    check(bounce::plugin::test::random_live_setup(rng, n), 10.0);
  }
  MESSAGE("hybrid against sampled: at most " << worst.t << " s and " << worst.x
                                             << " world units apart");
}

TEST_CASE("B1.1 events do not depend on the block size") {
  const auto setup = bounce::plugin::test::make_bowl(100, 9.0);
  static LivePlayback pb;
  std::vector<std::vector<bounce::core::events::CollisionEvent>> runs;
  for (double block : {32.0 / 48000.0, 512.0 / 48000.0, 1.0 / 60.0, 4096.0 / 44100.0}) {
    pb.reset(setup);
    runs.push_back(run_events(pb, 30.0, block));
  }
  // Every run advances to at least 30 s (whole blocks), so all of them hold every event
  // up to 30 s; compare that span.
  const double t_common = 30.0;
  std::vector<std::size_t> counts;
  for (const auto& r : runs) {
    std::size_t n = 0;
    while (n < r.size() && r[n].t <= t_common) {
      ++n;
    }
    counts.push_back(n);
  }
  MESSAGE("100-ball bowl, 30 s: events up to t=" << t_common << " per block size: " << counts[0]
                                                 << " " << counts[1] << " " << counts[2] << " "
                                                 << counts[3]);
  REQUIRE(counts[0] > 1000);
  for (std::size_t r = 1; r < runs.size(); ++r) {
    REQUIRE(counts[r] == counts[0]);
    bool same = true;
    for (std::size_t i = 0; i < counts[0]; ++i) {
      same = same && same_event(runs[0][i], runs[r][i]);
    }
    CHECK(same);
  }
}

TEST_CASE("B1.1 prime() and restart() change nothing") {
  const auto setup = bounce::plugin::test::make_bowl(20, 9.0);
  static LivePlayback a;
  static LivePlayback b;
  a.reset(setup);
  b.reset(setup);
  b.prime();
  const auto ea = run_events(a, 10.0, 256.0 / 48000.0);
  const auto eb = run_events(b, 10.0, 256.0 / 48000.0);
  REQUIRE(ea.size() == eb.size());
  bool same = true;
  for (std::size_t i = 0; i < ea.size(); ++i) {
    same = same && same_event(ea[i], eb[i]);
  }
  CHECK(same);

  // Rewind in place and play again: the same events.
  b.restart();
  const auto ec = run_events(b, 10.0, 256.0 / 48000.0);
  REQUIRE(ec.size() == ea.size());
  same = true;
  for (std::size_t i = 0; i < ea.size(); ++i) {
    same = same && same_event(ea[i], ec[i]);
  }
  CHECK(same);
}
