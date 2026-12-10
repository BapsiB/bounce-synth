// SPDX-License-Identifier: GPL-3.0-only
// B7.7: exact values. Typed text lands in the setup bit for bit (and survives the host's
// state); random typed values never give the engine an invalid line; a step snapped onto the
// time grid keeps time as B7.5's Steps in time. The editor's box and its keys are checked in
// bounce-editor-check (check 16).
#include "exact_values.hpp"
#include "line_edit.hpp"
#include "line_shapes.hpp"
#include "live_playback.hpp"
#include "paper_room.hpp"
#include "plugin_test_util.hpp"
#include "presets.hpp"
#include "rt_engine.hpp"

#include <doctest/doctest.h>

#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <random>
#include <string>
#include <utility>
#include <vector>

using namespace bounce::plugin;
using bounce::plugin::test::same_bits;
using bounce::core::curve::Vec2;

namespace {

PaperWorld room() { return drag_room(default_paper_world(1196.0, 370.0)); }

ValuesResult set_in_room(LiveSetup& s, HandleRef h, double x, double y) {
  const auto r = room();
  return set_handle(s, h, x, y, r.x_min, r.x_max, r.y_min, r.y_max);
}

// As the editor does after an edit.
void normalise(LiveSetup& s) {
  sync_shared_controls(s);
  recompute_domain(s);
  fit_zones(s);
}

class SetupParams final : public RtParamSource {
public:
  explicit SetupParams(const LiveSetup& s) {
    v_.gravity = s.gravity;
    v_.run = true;
    v_.ball_count = static_cast<int>(s.balls.size()); // B7.9: every ball (D60)
    v_.follow_host = s.follow_host;
    v_.restart_bars = s.restart_bars;
    v_.notes = s.notes;
    v_.tempo = s.tempo;
  }
  RtParamValues read() const noexcept override { return v_; }

private:
  RtParamValues v_{};
};

// `seconds` from t = 0 with no host (48 kHz × 512): every hit, and the MIDI's hash.
std::vector<HitMark> play_hits(const LiveSetup& setup, double seconds, std::uint64_t& hash) {
  static MidiEmitBuffer out;
  static std::array<HitMark, kHitRing> ring;
  SetupParams params(setup);
  RtEngine engine(setup);
  engine.bind_params(&params);
  engine.load(setup, true);
  std::vector<HitMark> hits;
  hash = 1469598103934665603ull;
  auto mix = [&](std::uint64_t x) {
    hash ^= x;
    hash *= 1099511628211ull;
  };
  const long blocks = static_cast<long>(seconds * 48000.0 / 512.0);
  for (long b = 0; b < blocks; ++b) {
    engine.process(512, 48000.0, out);
    for (const auto& e : out) {
      mix(static_cast<std::uint64_t>(e.kind));
      mix(static_cast<std::uint64_t>(e.pitch));
      mix(static_cast<std::uint64_t>(e.sample_offset));
      mix(std::bit_cast<std::uint64_t>(e.t));
    }
    int n = 0;
    while ((n = engine.read_hits(ring.data(), static_cast<int>(ring.size()))) > 0) {
      hits.insert(hits.end(), ring.begin(), ring.begin() + n);
    }
  }
  return hits;
}

} // namespace

TEST_CASE("B7.7: typed text read and shown") {
  double v = 0.0;
  CHECK((parse_coordinate("2.2", v) && same_bits(v, 2.2)));
  CHECK((parse_coordinate("  -3 ", v) && same_bits(v, -3.0)));
  CHECK((parse_coordinate("\xe2\x88\x92" "3.5", v) && same_bits(v, -3.5))); // −3.5
  CHECK((parse_coordinate("9,25", v) && same_bits(v, 9.25)));                // a decimal comma
  CHECK((parse_coordinate("+0.1", v) && same_bits(v, 0.1)));
  CHECK((parse_coordinate("1e-3", v) && same_bits(v, 0.001)));
  CHECK((parse_coordinate(".5", v) && same_bits(v, 0.5)));
  CHECK((parse_coordinate("0.30000000000000004", v) && same_bits(v, 0.1 + 0.2)));
  for (const char* bad : {"", "  ", "abc", "1.2.3", "0x10", "inf", "nan", "1e999", "2 3", "-",
                          "1,2.3", "7.5y"}) {
    CAPTURE(bad);
    double w = 42.0;
    CHECK_FALSE(parse_coordinate(bad, w));
    CHECK(w == 42.0); // left alone
  }

  bool exact = false;
  CHECK(format_coordinate(2.2, &exact) == "2.2");
  CHECK(exact);
  CHECK(format_coordinate(-3.0, &exact) == "-3");
  CHECK(format_coordinate(9.25, &exact) == "9.25");
  CHECK(format_coordinate(-0.0, &exact) == "0");
  CHECK(format_coordinate(1.0 / 3.0, &exact) == "0.3333");
  CHECK_FALSE(exact);
  CHECK(format_coordinate(3.41714285714, &exact) == "3.4171");
  CHECK_FALSE(exact);

  // Whatever is shown and reads back exactly, reads back bit for bit.
  std::mt19937_64 rng(77);
  std::uniform_real_distribution<double> d(-20.0, 20.0);
  int exact_count = 0;
  for (int i = 0; i < 20000; ++i) {
    const double x = i % 2 == 0 ? d(rng) : std::round(d(rng) * 100.0) / 100.0;
    bool ex = false;
    const auto t = format_coordinate(x, &ex);
    double back = 0.0;
    REQUIRE(parse_coordinate(t, back));
    CHECK(ex == same_bits(back, x));
    exact_count += ex ? 1 : 0;
  }
  MESSAGE(exact_count << " of 20000 values shown exactly (the rest rounded to 4 decimals)");
  CHECK(exact_count >= 9000);
}

TEST_CASE("B7.7: typed values land in the setup bit for bit, and in the host's state") {
  const char* texts[][2] = {{"2.2", "0.1"},  {"-4.75", "9.5"},   {"0.3", "-3"},
                            {"1e-3", "7.77"}, {"5.123456789012345", "-0.7"}};
  std::vector<LiveSetup> setups{make_default_live_setup()};
  for (const auto& e : factory_presets()) {
    LiveSetup s;
    SetupLoadReport report;
    REQUIRE(load_preset(e, s, report));
    setups.push_back(s);
  }
  int set = 0;
  for (auto s : setups) {
    std::vector<HandleRef> handles{{true, 0, -1, -1}, {true, 1, -1, -1}};
    for (int seg = 0; seg < static_cast<int>(s.curve.segments.size()); ++seg) {
      for (int c = 0; c < 3; ++c) {
        handles.push_back({false, -1, seg, c});
      }
    }
    for (std::size_t k = 0; k < handles.size(); ++k) {
      const auto h = handles[k];
      const auto& t = texts[k % 5];
      double x = 0.0, y = 0.0;
      REQUIRE(parse_coordinate(t[0], x));
      REQUIRE(parse_coordinate(t[1], y));
      LiveSetup e = s;
      REQUIRE(set_in_room(e, h, x, y) == ValuesResult::Done);
      normalise(e);
      const Vec2 p = handle_position(e, h);
      CHECK((same_bits(p.x, x) && same_bits(p.y, y)));
      if (!h.ball_line) {
        CHECK(line_valid(e.curve));
      }
      // Into the host's state and back.
      LiveSetup back;
      SetupLoadReport report;
      REQUIRE(parse_setup_json(setup_to_json(e), back, report));
      const Vec2 q = handle_position(back, h);
      CHECK((same_bits(q.x, x) && same_bits(q.y, y)));
      ++set;
    }
  }
  MESSAGE(set << " handles typed in " << setups.size() << " setups: each bit for bit, saved and read back");

  // A joint is one point: its two copies take the value.
  auto s = make_default_live_setup();
  REQUIRE(s.curve.segments.size() == 2);
  REQUIRE(set_in_room(s, {false, -1, 1, 0}, 0.5, 0.25) == ValuesResult::Done);
  CHECK(same_bits(s.curve.segments[0].control[2].x, 0.5));
  CHECK(same_bits(s.curve.segments[1].control[0].y, 0.25));

  // Past the room: on its edge, and said.
  const auto r = room();
  CHECK(set_in_room(s, {false, -1, 0, 1}, 0.0, 100.0) == ValuesResult::Clamped);
  CHECK(s.curve.segments[0].control[1].y == r.y_max);
  CHECK(set_in_room(s, {false, -1, 0, 1}, -1e9, -100.0) == ValuesResult::Clamped);
  CHECK(s.curve.segments[0].control[1].x == r.x_min);
  CHECK(set_in_room(s, {false, -1, 9, 1}, 0.0, 0.0) == ValuesResult::NoSuchHandle);
}

TEST_CASE("B7.7: 1000 random typed values never give the engine an invalid line") {
  std::mt19937_64 rng(2026);
  std::uniform_real_distribution<double> d(-14.0, 14.0);
  auto s = make_default_live_setup();
  int clamped = 0;
  for (int i = 0; i < 1000; ++i) {
    // Every few values, a point added (the line grows to several pieces).
    if (i % 50 == 0) {
      split_line_piece(s.curve, static_cast<int>(rng() % s.curve.segments.size()), 0.5);
    }
    const int n = static_cast<int>(s.curve.segments.size());
    const HandleRef h = rng() % 10 == 0
                            ? HandleRef{true, static_cast<int>(rng() % 2), -1, -1}
                            : HandleRef{false, -1, static_cast<int>(rng() % n),
                                        static_cast<int>(rng() % 3)};
    char text[64];
    std::snprintf(text, sizeof(text), "%.6f", d(rng));
    double x = 0.0;
    REQUIRE(parse_coordinate(text, x));
    const double y = d(rng);
    const auto res = set_in_room(s, h, x, y);
    REQUIRE((res == ValuesResult::Done || res == ValuesResult::Clamped));
    clamped += res == ValuesResult::Clamped ? 1 : 0;
    normalise(s);
    REQUIRE(line_valid(s.curve));
    // Every joint shared bit for bit.
    for (std::size_t k = 1; k < s.curve.segments.size(); ++k) {
      REQUIRE(same_bits(s.curve.segments[k].control[0].x, s.curve.segments[k - 1].control[2].x));
      REQUIRE(same_bits(s.curve.segments[k].control[0].y, s.curve.segments[k - 1].control[2].y));
    }
  }
  // Played twice: the same MIDI.
  std::uint64_t h1 = 0, h2 = 0;
  play_hits(s, 8.0, h1);
  play_hits(s, 8.0, h2);
  CHECK(h1 == h2);
  MESSAGE("1000 values typed, " << clamped << " brought into the room; "
                                << s.curve.segments.size() << " pieces; replayed twice: same MIDI");
}

TEST_CASE("B7.7: steps snapped onto the time grid keep time as B7.5's Steps in time") {
  // B7.5's Steps in time, each step but the centre's moved off its height (as a hand would
  // leave it), then each of its points snapped back as a drag snaps them: within 4 px
  // (≈ 0.095 world units at 1×). Every ball's contacts then land on its
  // period's grid, as B7.5's do.
  struct Run {
    double fall;
    double bpm;
    int steps;
  };
  const Run runs[] = {{2.0, 120.0, 4}, {1.0, 96.0, 6}, {4.0, 177.5, 8}, {0.5, 60.0, 3}};
  double worst_t = 0.0;
  double worst_y = 0.0;
  long contacts = 0;
  for (const auto& r : runs) {
    LiveSetup s = make_default_live_setup();
    s.tempo.lock = true;
    s.tempo.fall_beats = r.fall;
    s.tempo.bpm = r.bpm;
    REQUIRE(apply_line_shape(s, LineShape::StepsInTime, r.steps) == ShapeResult::Done);
    CAPTURE(r.steps);
    const LiveSetup b75 = s;
    // The steps' heights, as B7.5 laid them (under each ball).
    std::vector<double> floor(static_cast<std::size_t>(r.steps));
    std::vector<double> hs;
    for (int i = 0; i < r.steps; ++i) {
      line_heights_at(s.curve, s.balls[static_cast<std::size_t>(i)].init.x0, hs);
      REQUIRE(hs.size() == 1);
      floor[static_cast<std::size_t>(i)] = hs[0];
    }
    // Moved off: every control at step i's height (i >= 1) raised by 0.4 of the way to the
    // grid's next height above it (n + 1) (at most 0.09: within the snap), as a hand leaves it.
    std::vector<TimeStep> grid;
    time_grid(s, 0.0, grid);
    std::vector<std::pair<std::size_t, int>> moved;
    for (std::size_t seg = 0; seg < s.curve.segments.size(); ++seg) {
      for (int c = 0; c < 3; ++c) {
        auto& p = s.curve.segments[seg].control[static_cast<std::size_t>(c)];
        for (int i = 1; i < r.steps; ++i) {
          if (std::fabs(p.y - floor[static_cast<std::size_t>(i)]) < 1e-9) {
            const auto k = static_cast<std::size_t>(i);
            const double gap = k + 1 < grid.size() ? grid[k + 1].y - grid[k].y : 1.0;
            p.y += std::min(0.09, 0.4 * gap);
            moved.emplace_back(seg, c);
            break;
          }
        }
      }
    }
    REQUIRE(!moved.empty());
    // Each moved point snapped as a drag snaps it, on the grid as the drag's start saw it.
    const LiveSetup before = s;
    for (const auto& [seg, c] : moved) {
      auto& p = s.curve.segments[seg].control[static_cast<std::size_t>(c)];
      time_grid(before, p.x, grid);
      TimeStep hit;
      REQUIRE(nearest_time_step(grid, p.y, 0.095, hit));
      p.y = hit.y;
    }
    normalise(s);
    REQUIRE(line_valid(s.curve));
    for (int i = 0; i < r.steps; ++i) {
      line_heights_at(s.curve, s.balls[static_cast<std::size_t>(i)].init.x0, hs);
      REQUIRE(hs.size() == 1);
      worst_y = std::max(worst_y, std::fabs(hs[0] - floor[static_cast<std::size_t>(i)]));
    }
    std::uint64_t h1 = 0, h2 = 0, h75 = 0;
    const auto hits = play_hits(s, 60.0, h1);
    play_hits(s, 60.0, h2);
    CHECK(h1 == h2);
    const auto hits75 = play_hits(b75, 60.0, h75);
    for (int i = 0; i < r.steps; ++i) {
      const double P = r.fall / steps_in_time_ratio(i);
      long k = 0;
      long k75 = 0;
      for (const auto& h : hits) {
        if (h.ball == i) {
          worst_t = std::max(worst_t, std::fabs(h.t - (static_cast<double>(k) + 0.5) * P));
          ++k;
        }
      }
      for (const auto& h : hits75) {
        k75 += h.ball == i ? 1 : 0;
      }
      CAPTURE(i);
      CHECK(k == k75); // as many contacts as B7.5's
      contacts += k;
    }
  }
  MESSAGE(contacts << " contacts in 4 hand-snapped setups (60 s each): worst time off B7.5's grid "
                   << worst_t * 1e9 << " ns (physics); steps within " << worst_y
                   << " world units of B7.5's");
  CHECK(worst_t < 1e-6);
  CHECK(worst_y < 1e-12);
}

TEST_CASE("B7.7: the time grid") {
  auto s = make_default_live_setup();
  s.line_p0 = {-3.0, 6.0};
  s.line_p1 = {3.0, 6.0};
  const auto ref = tempo_lock_reference(s);
  REQUIRE(ref.ok());
  std::vector<TimeStep> grid;
  time_grid(s, 2.5, grid);
  REQUIRE(grid.size() == static_cast<std::size_t>(kTimeGridSteps));
  for (int n = 1; n <= kTimeGridSteps; ++n) {
    const auto& g = grid[static_cast<std::size_t>(n - 1)];
    CHECK(g.n == n);
    // A drop of H / n² lasts 1 / n of the centre's.
    CHECK(std::sqrt((6.0 - g.y) / ref.height) == doctest::Approx(1.0 / n).epsilon(1e-12));
  }
  TimeStep hit;
  CHECK(nearest_time_step(grid, grid[2].y + 0.01, 0.05, hit));
  CHECK(hit.n == 3);
  CHECK_FALSE(nearest_time_step(grid, grid[0].y + 1.0, 0.05, hit));
  // No line under the ball line at the centre: no grid.
  auto high = s;
  high.line_p0 = {-3.0, -5.0};
  high.line_p1 = {3.0, -5.0};
  time_grid(high, 0.0, grid);
  CHECK(grid.empty());
}
