// SPDX-License-Identifier: GPL-3.0-only
// A ball put on the drawn line rolls (curve_roll.hpp): it is found on the line, follows it as
// the line changes, is saved and read back; played, it swings in a bowl and plays a note only
// as it rolls into another zone, the same whatever the blocks; at rest at the bottom it is
// silent; in Next hit mode its notes join (legato), else they keep the Fixed length. The
// editor's drag is checked in bounce-editor-check.
#include "curve_roll.hpp"
#include "plugin_test_util.hpp"
#include "presets.hpp"
#include "rt_engine.hpp"
#include "single_balls.hpp"

#include <doctest/doctest.h>

#include <cmath>
#include <vector>

using namespace bounce::plugin;
using bounce::core::curve::Vec2;
using test::same_bits;

namespace {

// The default setup (its bowl: two pieces meeting level at (0, 0.5)) with one single ball,
// put on the line at the point nearest `at`, and no ball line ball.
LiveSetup rolling_setup(Vec2 at) {
  auto s = make_default_live_setup();
  int b = -1;
  REQUIRE(add_single(s, at, b) == BallEditResult::Done);
  REQUIRE(put_on_curve(s, b, at) == BallEditResult::Done);
  place_balls(s, 1); // the single ball only
  REQUIRE(s.balls.size() == 1);
  REQUIRE(s.balls[0].on_curve);
  return s;
}

struct Hit {
  double t, x, speed;
};

// What the playback reports for `seconds`, advanced in steps of `step` seconds.
std::vector<Hit> hits(const LiveSetup& s, double seconds, double step) {
  LivePlayback pb;
  pb.reset(s);
  std::vector<Hit> out;
  for (double t = step; t <= seconds; t += step) {
    pb.clear_diag_events();
    pb.advance_to(t);
    for (const auto& e : pb.diag_events()) {
      out.push_back({e.t, e.s, e.impact_speed});
    }
  }
  return out;
}

int zone(const LiveSetup& s, double x) {
  const auto m = sanitized(s.pitch);
  return zone_of_x(x, m.field_half_width, zone_count(m));
}

} // namespace

TEST_CASE("the line's nearest point, and the point at an exact x") {
  const auto s = make_default_live_setup();
  const auto bottom = nearest_curve_point(s.curve, {0.0, 3.0});
  REQUIRE(bottom.found);
  CHECK(std::abs(bottom.at.x) < 1e-9);
  CHECK(std::abs(bottom.at.y - 0.5) < 1e-9);
  CHECK(std::abs(bottom.tangent.y) < 1e-6); // level there
  CHECK(can_sit(bottom));

  const auto at = curve_point_at_x(s.curve, -2.5, 10.0);
  REQUIRE(at.found);
  CHECK(same_bits(at.at.x, -2.5));
  CHECK(std::abs(nearest_curve_point(s.curve, at.at).distance) < 1e-9);

  // An upright line holds no ball.
  LiveSetup wall = s;
  wall.curve.segments = {bounce::core::curve::compile_quadratic_bezier({0, 0}, {0, 1}, {0, 2})};
  CHECK_FALSE(can_sit(nearest_curve_point(wall.curve, {0.1, 1.0})));
}

TEST_CASE("a single ball put on the line, thrown along it, moved off it") {
  auto s = make_default_live_setup();
  int b = -1;
  REQUIRE(add_single(s, {-3.0, 3.0}, b) == BallEditResult::Done);
  REQUIRE(throw_single(s, b, {2.0, 5.0}) == BallEditResult::Done);
  REQUIRE(put_on_curve(s, b, {-3.0, 1.8}) == BallEditResult::Done);
  const auto& ball = s.balls[static_cast<std::size_t>(b)];
  CHECK(ball.on_curve);
  const auto p = nearest_curve_point(s.curve, {ball.init.x0, ball.init.y0});
  CHECK(p.distance < 1e-9);
  // The throw now lies along the line.
  CHECK(std::abs(ball.init.vx * p.tangent.y - ball.init.vy * p.tangent.x) < 1e-9);
  REQUIRE(throw_single(s, b, {0.0, 4.0}) == BallEditResult::Done);
  CHECK(std::abs(ball.init.vx * p.tangent.y - ball.init.vy * p.tangent.x) < 1e-9);
  CHECK(put_on_curve(s, b, {ball.init.x0, ball.init.y0}) == BallEditResult::Unchanged);

  REQUIRE(move_single(s, b, {1.0, 4.0}) == BallEditResult::Done);
  CHECK_FALSE(s.balls[static_cast<std::size_t>(b)].on_curve);

  // Only a single ball goes on the line.
  CHECK(put_on_curve(s, 0, {0.0, 0.6}) == BallEditResult::NotSingle);
}

TEST_CASE("a ball on the line follows it as it changes") {
  auto s = rolling_setup({-3.0, 2.0});
  const auto before = s.balls[0];
  recompute_domain(s); // the line unchanged: the ball kept bit for bit
  CHECK(same_bits(s.balls[0].init.x0, before.init.x0));
  CHECK(same_bits(s.balls[0].init.y0, before.init.y0));

  s.curve.segments[0].control[1].y -= 1.0; // the left piece dips
  recompute_domain(s);
  const auto& b = s.balls[0];
  CHECK(b.on_curve);
  CHECK(nearest_curve_point(s.curve, {b.init.x0, b.init.y0}).distance < 1e-9);
  CHECK(b.init.y0 < before.init.y0);
}

TEST_CASE("a ball on the line is saved and read back; a ball line's never is") {
  auto s = rolling_setup({-3.0, 2.0});
  const auto text = setup_to_json(s);
  CHECK(text.find("\"on_curve\": true") != std::string::npos);
  LiveSetup back;
  SetupLoadReport report;
  REQUIRE(parse_setup_json(text, back, report));
  REQUIRE(back.balls.size() == 1);
  CHECK(back.balls[0].on_curve);
  CHECK(same_bits(back.balls[0].init.x0, s.balls[0].init.x0));
  CHECK(same_bits(back.balls[0].init.y0, s.balls[0].init.y0));

  auto lined = make_default_live_setup();
  auto json = setup_to_json(lined);
  const auto at = json.find("\"restitution\": 1");
  REQUIRE(at != std::string::npos);
  json.insert(at, "\"on_curve\": true, ");
  REQUIRE(parse_setup_json(json, back, report));
  CHECK_FALSE(back.balls[0].on_curve);
}

TEST_CASE("a ball on the line swings in the bowl, a note only in each new zone") {
  const auto s = rolling_setup({-3.0, 2.0});
  const double x0 = s.balls[0].init.x0;
  const auto played = hits(s, 20.0, 512.0 / 48000.0);
  REQUIRE(played.size() > 20);
  int prev = zone(s, x0);
  double lo = 0.0, hi = 0.0;
  bool fast = false;
  for (const auto& h : played) {
    const int z = zone(s, h.x);
    CHECK(z != prev); // a note only where the note changes
    prev = z;
    lo = std::min(lo, h.x);
    hi = std::max(hi, h.x);
    CHECK(h.speed > 0.0);
    fast = fast || h.speed > 3.0;
  }
  // As far either way as it started (its energy kept), and fast in the middle.
  CHECK(lo < x0 + 0.5);
  CHECK(lo >= x0 - 1e-3);
  CHECK(hi > -x0 - 0.5);
  CHECK(hi <= -x0 + 1e-3);
  CHECK(fast);
}

TEST_CASE("a rolling ball plays the same whatever the blocks") {
  const auto s = rolling_setup({-2.2, 2.0});
  const auto a = hits(s, 6.0, 64.0 / 48000.0);
  const auto b = hits(s, 6.0, 4096.0 / 48000.0);
  REQUIRE(a.size() == b.size());
  for (std::size_t i = 0; i < a.size(); ++i) {
    CHECK(same_bits(a[i].t, b[i].t));
    CHECK(same_bits(a[i].x, b[i].x));
    CHECK(same_bits(a[i].speed, b[i].speed));
  }
}

TEST_CASE("a ball on the line at the bowl's bottom stays silent") {
  const auto s = rolling_setup({0.0, 0.5});
  CHECK(hits(s, 10.0, 512.0 / 48000.0).empty());
}

TEST_CASE("a rolling ball's notes reach the MIDI, each on another key than the last") {
  const auto s = rolling_setup({-3.0, 2.0});
  RtEngine engine(s);
  engine.load(s, true);
  static MidiEmitBuffer out;
  std::vector<int> keys;
  for (int i = 0; i < static_cast<int>(10.0 * 48000.0 / 512.0); ++i) {
    engine.process(512, 48000.0, out);
    for (const auto& e : out) {
      if (e.kind == MidiEmitKind::NoteOn) {
        keys.push_back(e.pitch);
      }
    }
  }
  REQUIRE(keys.size() > 10);
  for (std::size_t i = 1; i < keys.size(); ++i) {
    CHECK(keys[i] != keys[i - 1]);
  }
}

namespace {
struct Emitted {
  MidiEmitKind kind;
  int pitch;
  long sample; // from the start
};

std::vector<Emitted> midi(const LiveSetup& s, double seconds) {
  RtEngine engine(s);
  engine.load(s, true);
  static MidiEmitBuffer out;
  std::vector<Emitted> got;
  const int blocks = static_cast<int>(seconds * 48000.0 / 512.0);
  for (int b = 0; b < blocks; ++b) {
    engine.process(512, 48000.0, out);
    for (const auto& e : out) {
      got.push_back({e.kind, e.pitch, 512L * b + e.sample_offset});
    }
  }
  return got;
}
} // namespace

TEST_CASE("in Next hit mode a rolling ball plays legato: each note ends as the next begins") {
  auto s = rolling_setup({-3.0, 2.0});
  s.notes.length = LengthMode::NextHit;
  const auto got = midi(s, 10.0);
  int ons = 0, joined = 0;
  long last_on = -1;
  int last_pitch = -1;
  for (std::size_t i = 0; i < got.size(); ++i) {
    if (got[i].kind != MidiEmitKind::NoteOn) {
      continue;
    }
    ++ons;
    if (last_pitch >= 0) {
      // Just before it, on its sample: the previous note's off. Nothing ends that note sooner.
      const bool off_here = i > 0 && got[i - 1].kind == MidiEmitKind::NoteOff &&
                            got[i - 1].pitch == last_pitch && got[i - 1].sample == got[i].sample;
      bool early = false;
      for (std::size_t j = 0; j + 1 < i; ++j) {
        early = early || (got[j].kind == MidiEmitKind::NoteOff && got[j].pitch == last_pitch &&
                          got[j].sample > last_on);
      }
      joined += off_here && !early ? 1 : 0;
    }
    last_on = got[i].sample;
    last_pitch = got[i].pitch;
  }
  MESSAGE(ons << " notes, " << joined << " joined to the one before");
  REQUIRE(ons > 10);
  CHECK(joined == ons - 1);
}

TEST_CASE("in Fixed and Air time modes a rolling ball's notes keep the Fixed length") {
  for (const auto mode : {LengthMode::Fixed, LengthMode::AirTime}) {
    auto s = rolling_setup({-3.0, 2.0});
    s.notes.length = mode;
    s.notes.length_ms = 20.0; // shorter than the time between two zones
    const auto got = midi(s, 10.0);
    int ons = 0, fixed = 0;
    for (std::size_t i = 0; i < got.size(); ++i) {
      if (got[i].kind != MidiEmitKind::NoteOn) {
        continue;
      }
      ++ons;
      for (std::size_t j = i + 1; j < got.size(); ++j) {
        if (got[j].kind == MidiEmitKind::NoteOff && got[j].pitch == got[i].pitch) {
          fixed += std::abs(got[j].sample - got[i].sample - 960) <= 1 ? 1 : 0; // 20 ms
          break;
        }
      }
    }
    REQUIRE(ons > 10);
    CHECK(fixed == ons);
  }
}


TEST_CASE("on Golden thread's corner a ball bounces, dropped or put on the line: it never falls") {
  // Its line is a right-angled V with its point at (0, -0.5). A ball that met the point came
  // off one wall alone, straight under the other, and fell (the engine's corner_bounce()).
  LiveSetup s;
  SetupLoadReport report;
  for (const auto& e : factory_presets()) {
    if (e.name == "Golden thread") {
      REQUIRE(load_preset(e, s, report));
    }
  }
  REQUIRE(s.balls.size() == 1);
  const double low = -0.5 - 1e-9;

  // Dropped on the centre from rest: straight back up, every time, to where it was dropped.
  LiveSetup dropped = s;
  REQUIRE(move_single(dropped, 0, {0.0, 5.9}) == BallEditResult::Done);
  const auto played = hits(dropped, 60.0, 512.0 / 48000.0);
  const double period = 2.0 * std::sqrt(2.0 * 6.4 / s.gravity);
  CHECK(played.size() == static_cast<std::size_t>(60.0 / period + 0.5));
  for (std::size_t i = 0; i < played.size(); ++i) {
    CHECK(same_bits(played[i].x, 0.0));
    CHECK(std::abs(played[i].t - (static_cast<double>(i) + 0.5) * period) < 1e-9);
  }

  // Put on the line there (as the editor's snap to the centre does): it stays, silent.
  LiveSetup put = s;
  const auto point = curve_point_at_x(put.curve, 0.0, 0.0);
  REQUIRE(point.found);
  REQUIRE(put_on_curve(put, 0, point.at) == BallEditResult::Done);
  CHECK(hits(put, 20.0, 512.0 / 48000.0).empty());
  for (const auto& ball : {dropped, put}) {
    LivePlayback pb;
    pb.reset(ball);
    for (double t = 0.01; t <= 20.0; t += 0.01) {
      pb.advance_to(t);
      const auto at = pb.pose(0, t).pos;
      CHECK(std::abs(at.x) < 1e-12);
      CHECK(at.y >= low);
    }
  }
}
