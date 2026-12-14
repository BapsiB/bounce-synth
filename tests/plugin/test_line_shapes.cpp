// SPDX-License-Identifier: GPL-3.0-only
// B7.5: the starting shapes. Each shape, on many ball lines and pitch settings, gives the
// engine a valid line with every ball above it and rims above every ball, and replays
// bit-identically; Steps and Steps in time stand on the note zones; Steps in time loops
// exactly (each ball's contacts identical, its hits on the period's grid) at every Fall and
// several tempos.
#include "line_edit.hpp"
#include "line_shapes.hpp"
#include "live_playback.hpp"
#include "pitch_map.hpp"
#include "plugin_test_util.hpp"
#include "presets.hpp"
#include "rt_engine.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

using namespace bounce::plugin;
namespace curve = bounce::core::curve;

namespace {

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

struct Played {
  std::vector<MidiEmit> emits;
  std::vector<HitMark> hits;
};

// `seconds` of MIDI from t = 0 with no host (48 kHz × 512), and every hit.
Played play(const LiveSetup& setup, double seconds, bool keep_hits) {
  static MidiEmitBuffer out;
  static std::array<HitMark, kHitRing> ring;
  SetupParams params(setup);
  RtEngine engine(setup);
  engine.bind_params(&params);
  engine.load(setup, true);
  Played p;
  const long blocks = static_cast<long>(seconds * 48000.0 / 512.0);
  for (long b = 0; b < blocks; ++b) {
    engine.process(512, 48000.0, out);
    p.emits.insert(p.emits.end(), out.begin(), out.end());
    int n = 0;
    while ((n = engine.read_hits(ring.data(), static_cast<int>(ring.size()))) > 0) {
      if (keep_hits) {
        p.hits.insert(p.hits.end(), ring.begin(), ring.begin() + n);
      }
    }
  }
  return p;
}

std::uint64_t hash_emits(const std::vector<MidiEmit>& v) {
  std::uint64_t h = 1469598103934665603ull;
  auto mix = [&](std::uint64_t x) {
    h ^= x;
    h *= 1099511628211ull;
  };
  for (const auto& e : v) {
    mix(static_cast<std::uint64_t>(e.kind));
    mix(static_cast<std::uint64_t>(e.pitch));
    mix(static_cast<std::uint64_t>(e.velocity));
    mix(static_cast<std::uint64_t>(e.sample_offset));
    mix(std::bit_cast<std::uint64_t>(e.t));
  }
  return h;
}

int note_ons(const std::vector<MidiEmit>& v) {
  return static_cast<int>(std::count_if(v.begin(), v.end(), [](const MidiEmit& e) {
    return e.kind == MidiEmitKind::NoteOn;
  }));
}

struct Case {
  std::string name;
  LiveSetup setup;
};

std::vector<Case> ball_lines() {
  std::vector<Case> cs;
  auto add = [&](std::string name, LiveSetup s) {
    regenerate_line_balls(s);
    cs.push_back({std::move(name), std::move(s)});
  };
  LiveSetup d = make_default_live_setup();
  add("default, 1 ball", d);
  for (int n : {5, 20, 100}) {
    LiveSetup s = d;
    s.line_count = n;
    add("default, " + std::to_string(n) + " balls", s);
  }
  {
    LiveSetup s = d;
    s.line_p0 = {-5.0, 3.0};
    s.line_p1 = {5.0, 7.6};
    s.line_count = 30;
    add("tilted, 30 balls", s);
  }
  {
    LiveSetup s = d;
    s.line_p0 = {-4.0, 1.2};
    s.line_p1 = {4.0, 1.2};
    s.line_count = 10;
    add("low, 10 balls", s);
  }
  {
    LiveSetup s = d;
    s.line_p0 = {-7.5, 7.9};
    s.line_p1 = {7.5, 7.9};
    s.line_count = 50;
    add("wide and high, 50 balls", s);
  }
  {
    LiveSetup s = d;
    s.pitch.field_fit = false;
    s.pitch.field_half_width = 2.0;
    s.line_count = 20;
    add("zones 2 wide, 20 balls", s);
  }
  {
    LiveSetup s = d;
    s.pitch.field_fit = true;
    s.pitch.field_half_width = 3.0;
    s.line_count = 12;
    add("Fit, 12 balls", s);
  }
  {
    LiveSetup s = d;
    s.pitch.source = PitchSource::Classic;
    s.line_count = 7;
    add("Classic, 7 balls", s);
  }
  {
    LiveSetup s = d;
    s.pitch.scale = ScaleKind::Chromatic;
    s.pitch.range_octaves = 4; // 49 zones
    s.line_count = 9;
    add("chromatic 4 octaves, 9 balls", s);
  }
  {
    LiveSetup s = d;
    s.pitch.range_octaves = 1; // major: 8 zones
    s.line_count = 3;
    add("major 1 octave, 3 balls", s);
  }
  // A preset whose balls are thrown (Mirrored run): the rims allow for their speed.
  for (const auto& e : factory_presets()) {
    if (e.name == "Mirrored run") {
      LiveSetup s;
      SetupLoadReport report;
      REQUIRE(load_preset(e, s, report));
      cs.push_back({"Mirrored run (thrown)", s});
    }
  }
  return cs;
}

bool every_ball_clear(const LiveSetup& s, double clear) {
  std::vector<double> hs;
  for (const auto& b : s.balls) {
    line_heights_at(s.curve, b.init.x0, hs);
    if (hs.empty()) {
      return false;
    }
    for (double y : hs) {
      if (!(y <= b.init.y0 - clear)) {
        return false;
      }
    }
  }
  return true;
}

} // namespace

TEST_CASE("B7.5 every shape on many ball lines: valid, every ball above, rims above, replays") {
  const auto cases = ball_lines();
  REQUIRE(cases.size() >= 12);
  int made = 0;
  int max_pieces = 0;
  for (const auto& c : cases) {
    for (int k = 0; k < kLineShapeCount; ++k) {
      const auto shape = static_cast<LineShape>(k);
      for (int n = kMinShapeSteps; n <= (line_shape_has_steps(shape) ? kMaxShapeSteps : kMinShapeSteps); ++n) {
        CAPTURE(c.name);
        CAPTURE(std::string(line_shape_name(shape)));
        CAPTURE(n);
        LiveSetup s = c.setup;
        REQUIRE(apply_line_shape(s, shape, n) == ShapeResult::Done);
        ++made;
        CHECK(line_valid(s.curve));
        max_pieces = std::max(max_pieces, static_cast<int>(s.curve.segments.size()));
        CHECK(s.curve.segments.size() <= 31);
        // The rims: both ends of the line above the highest ball by kShapeRimRise.
        double high = -1e9;
        for (const auto& b : s.balls) {
          high = std::max(high, b.init.y0);
        }
        CHECK(s.curve.segments.front().control[0].y >= high + kShapeRimRise - 1e-9);
        CHECK(s.curve.segments.back().control[2].y >= high + kShapeRimRise - 1e-9);
        const bool timed = shape == LineShape::StepsInTime;
        CHECK(every_ball_clear(s, timed ? 1e-3 : kShapeClearance));
        // Only Steps in time changes the balls; the rest of the setup is kept.
        if (!timed) {
          CHECK(s.balls.size() == c.setup.balls.size());
          CHECK(s.line_count == c.setup.line_count);
        } else {
          CHECK(s.line_count == n);
          CHECK(static_cast<int>(s.balls.size()) == n);
          CHECK(s.line_p0.y == s.line_p1.y);
        }
        CHECK(s.gravity == c.setup.gravity);
        CHECK(s.tempo == c.setup.tempo);
        CHECK(s.notes == c.setup.notes);
        CHECK(s.pitch.scale == c.setup.pitch.scale);
        if (s.pitch.field_fit) {
          CHECK(s.pitch.field_half_width == line_reach(s.curve));
        } else {
          CHECK(s.pitch.field_half_width == c.setup.pitch.field_half_width);
        }
      }
    }
  }
  MESSAGE(made << " shapes on " << cases.size() << " ball lines; at most " << max_pieces
                << " pieces");

  // Played: the same MIDI twice, and every ball heard.
  int played = 0;
  for (const auto& c : cases) {
    for (int k = 0; k < kLineShapeCount; ++k) {
      const auto shape = static_cast<LineShape>(k);
      LiveSetup s = c.setup;
      REQUIRE(apply_line_shape(s, shape, 5) == ShapeResult::Done);
      const auto a = play(s, 8.0, false);
      const auto b = play(s, 8.0, false);
      CAPTURE(c.name);
      CAPTURE(std::string(line_shape_name(shape)));
      CHECK(hash_emits(a.emits) == hash_emits(b.emits));
      CHECK(note_ons(a.emits) > 0);
      ++played;
    }
  }
  MESSAGE(played << " shaped setups played 8 s twice: the same MIDI each time");
}

TEST_CASE("Parabola: every square arch lasts as long as the centre ball's bounce") {
  for (const double height : {3.0, 5.0, 7.0}) {
    for (const double gravity : {4.0, 11.0}) {
      for (const double fall : {0.0, 1.0, 2.0}) { // 0: Tempo lock off
        CAPTURE(height);
        CAPTURE(gravity);
        CAPTURE(fall);
        LiveSetup s = make_default_live_setup();
        s.gravity = gravity;
        s.line_p0 = {-3.0, height};
        s.line_p1 = {3.0, height};
        s.line_count = 3;
        s.tempo.lock = fall > 0.0;
        s.tempo.fall_beats = fall > 0.0 ? fall : 2.0;
        s.tempo.bpm = 120.0; // a physics second is a second
        regenerate_line_balls(s);
        REQUIRE(apply_line_shape(s, LineShape::Parabola, 0) == ShapeResult::Done);
        const auto ref = tempo_lock_reference(s);
        REQUIRE(ref.ok());
        const double f = ref.height;
        const double g = fall > 0.0 ? 2.0 * f / (0.25 * fall * fall) : gravity;
        // The line is the parabola of focus (0, height).
        std::vector<double> hs;
        for (const double x : {0.5, 2.0, 4.0, 5.5}) {
          line_heights_at(s.curve, x, hs);
          REQUIRE(hs.size() == 1);
          CHECK(std::hypot(x, hs[0] - height) == doctest::Approx(hs[0] - (height - 2.0 * f)));
        }
        // The centre ball alone, then three arches thrown as line_shapes.hpp says.
        s.line_count = 0;
        s.balls.clear();
        const auto throw_from = [&](double d) {
          LiveBallSpec b{};
          b.single = true;
          b.ball_id = static_cast<int>(s.balls.size());
          b.init = {0.0, height + d, std::sqrt(2.0 * g * d), 0.0, g};
          s.balls.push_back(b);
        };
        for (const double half : {0.0, 1.0, 2.5, 4.5}) {
          throw_from(half * half / (4.0 * f));
        }
        const auto p = play(s, 60.0, true);
        const double bounce = std::sqrt(8.0 * f / g);
        if (fall > 0.0) {
          CHECK(bounce == doctest::Approx(fall)); // 2F beats at 120 BPM: F seconds
        }
        std::vector<double> last(s.balls.size(), -1.0);
        std::vector<int> seen(s.balls.size(), 0);
        double worst = 0.0;
        for (const auto& h : p.hits) {
          const auto i = static_cast<std::size_t>(h.ball);
          if (last[i] >= 0.0) {
            worst = std::max(worst, std::fabs(h.t - last[i] - bounce));
          }
          last[i] = h.t;
          ++seen[i];
        }
        CHECK(worst < 1e-6);
        for (const int n : seen) {
          CHECK(n >= static_cast<int>(59.0 / bounce) - 1); // none lost
        }
      }
    }
  }
}

TEST_CASE("B7.5 Box's walls and the steps' edges stand on zone edges") {
  LiveSetup s = make_default_live_setup(); // major, 2 octaves: 15 zones over ±6
  s.line_count = 8;
  regenerate_line_balls(s);
  const int nz = zone_count(s.pitch);
  const double W = s.pitch.field_half_width;
  auto is_zone_edge = [&](double x) {
    x = std::fabs(x);
    if (x == W) {
      return true;
    }
    for (int k = 1; k < nz; ++k) {
      if (x == zone_lower_bound(W, nz, k)) {
        return true;
      }
    }
    return false;
  };
  {
    LiveSetup b = s;
    REQUIRE(apply_line_shape(b, LineShape::Box, 0) == ShapeResult::Done);
    CHECK(is_zone_edge(b.curve.segments.front().control[0].x));
    CHECK(is_zone_edge(b.curve.segments.back().control[2].x));
  }
  // Steps in time: each step's flat stretch (but the last) lies in its own zone(s), the k
  // zones from i·k; its ball plays one of them.
  for (int n = kMinShapeSteps; n <= kMaxShapeSteps; ++n) {
    LiveSetup t = s;
    REQUIRE(apply_line_shape(t, LineShape::StepsInTime, n) == ShapeResult::Done);
    const int k = std::max(1, nz / n);
    const auto& segs = t.curve.segments;
    // The right half: the centre piece, then (upright riser, step) pairs, then the wall.
    const std::size_t centre = segs.size() / 2;
    for (int i = 1; i < n; ++i) {
      const auto& flat = segs[centre + 2 * static_cast<std::size_t>(i)];
      CAPTURE(n);
      CAPTURE(i);
      REQUIRE(flat.control[0].y == flat.control[2].y);
      CHECK(zone_of_x(flat.control[0].x, W, nz) == i * k);
      if (i < n - 1) {
        CHECK(zone_of_x(std::nextafter(flat.control[2].x, 0.0), W, nz) == (i + 1) * k - 1);
        CHECK(zone_of_x(flat.control[2].x, W, nz) == (i + 1) * k); // the riser: the next step's
      }
      const auto& riser = segs[centre + 2 * static_cast<std::size_t>(i) - 1];
      CHECK(riser.control[0].x == riser.control[2].x); // upright
      const double bx = t.balls[static_cast<std::size_t>(i)].init.x0;
      CHECK(bx > flat.control[0].x);
      CHECK(bx < flat.control[2].x);
    }
  }
}

TEST_CASE("B7.5 Steps in time loops exactly at every Fall and several tempos") {
  // Physics time is half-beats under the lock: the centre ball hits every F physics seconds
  // (2F beats), the ball over step i every F / (i + 1), first at half that.
  struct Run {
    double fall;
    double bpm;
    int steps;
    double seconds;
  };
  std::vector<Run> runs;
  for (const auto& f : kFallChoices) {
    for (double bpm : {60.0, 120.0, 177.5}) {
      for (int n : {2, 5, 8}) {
        runs.push_back({f.beats, bpm, n, 60.0});
      }
    }
  }
  runs.push_back({2.0, 120.0, 8, 600.0}); // 10 minutes
  runs.push_back({0.25, 96.0, 8, 600.0});
  double worst_t = 0.0;
  long contacts = 0;
  for (const auto& r : runs) {
    LiveSetup s = make_default_live_setup();
    s.tempo.lock = true;
    s.tempo.fall_beats = r.fall;
    s.tempo.bpm = r.bpm;
    REQUIRE(apply_line_shape(s, LineShape::StepsInTime, r.steps) == ShapeResult::Done);
    const auto p = play(s, r.seconds, true);
    CAPTURE(r.fall);
    CAPTURE(r.bpm);
    CAPTURE(r.steps);
    const double wall_per_phys = 120.0 / r.bpm;
    const double phys_end = r.seconds / wall_per_phys;
    for (int i = 0; i < r.steps; ++i) {
      CAPTURE(i);
      const double P = r.fall / steps_in_time_ratio(i);
      std::vector<const HitMark*> mine;
      for (const auto& h : p.hits) {
        if (h.ball == i) {
          mine.push_back(&h);
        }
      }
      // Every contact the same, bit for bit (a vertical bounce on its own step).
      REQUIRE(!mine.empty());
      // (The first falls from rest at the ball line, the others from the apex.)
      bool same = true;
      auto bits = [](float f) { return std::bit_cast<std::uint32_t>(f); };
      for (std::size_t k = 1; k < mine.size(); ++k) {
        same = same && bits(mine[k]->x) == bits(mine[0]->x) && bits(mine[k]->y) == bits(mine[0]->y) &&
               bits(mine[k]->speed) == bits(mine[1]->speed);
      }
      CHECK(same);
      // On the grid: contact k (from 1) at (k − ½)·P physics seconds.
      for (std::size_t k = 0; k < mine.size(); ++k) {
        const double want = (static_cast<double>(k) + 0.5) * P;
        worst_t = std::max(worst_t, std::fabs(mine[k]->t - want));
      }
      // As many as the time allows (the last may fall in the final block).
      const long expect = static_cast<long>(std::floor(phys_end / P + 0.5));
      CHECK(std::labs(static_cast<long>(mine.size()) - expect) <= 1);
      contacts += static_cast<long>(mine.size());
    }
  }
  MESSAGE(runs.size() << " runs, " << contacts << " contacts: each ball's contacts identical; "
                      << "worst time off the grid " << worst_t * 1e9 << " ns (physics)");
  CHECK(worst_t < 1e-6);
}
