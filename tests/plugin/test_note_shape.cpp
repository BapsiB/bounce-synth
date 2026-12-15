// SPDX-License-Identifier: GPL-3.0-only
// B2.3: note length (Fixed / Until next hit / Air time) and velocity (min, max, curve), and
// one voice per key (D39), as the audio thread plays them. No stuck notes on stop, restart
// or ball removal; the same MIDI on every replay.
#include "note_shape.hpp"
#include "plugin_test_util.hpp"
#include "presets.hpp"
#include "rt_engine.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <random>
#include <string>
#include <vector>

using bounce::core::events::CollisionEvent;
using bounce::plugin::LengthMode;
using bounce::plugin::LiveSetup;
using bounce::plugin::MidiEmit;
using bounce::plugin::MidiEmitBuffer;
using bounce::plugin::MidiEmitKind;
using bounce::plugin::MidiNoteState;
using bounce::plugin::NextStrike;
using bounce::plugin::NoteShape;
using bounce::plugin::PitchMap;
using bounce::plugin::RtEngine;
using bounce::plugin::RtParamSource;
using bounce::plugin::RtParamValues;
using bounce::plugin::kNoNextHit;
using bounce::plugin::test::keys_balanced;
using bounce::plugin::test::keys_balanced_and_silent;
using bounce::plugin::test::make_bowl;
using bounce::plugin::test::same_bits;

namespace {

constexpr double kSr = 48000.0;

struct Params final : RtParamSource {
  RtParamValues v{};
  RtParamValues read() const noexcept override { return v; }
};

bool same_emits(const std::vector<MidiEmit>& a, const std::vector<MidiEmit>& b) {
  if (a.size() != b.size()) {
    return false;
  }
  for (std::size_t i = 0; i < a.size(); ++i) {
    const auto& x = a[i];
    const auto& y = b[i];
    if (x.kind != y.kind || x.pitch != y.pitch || x.velocity != y.velocity ||
        x.channel != y.channel || x.sample_offset != y.sample_offset || x.ball_id != y.ball_id ||
        !same_bits(x.t, y.t)) {
      return false;
    }
  }
  return true;
}

// A MIDI event at its absolute sample.
struct At {
  long long sample = 0;
  MidiEmit e{};
};

struct Driver {
  RtEngine& engine;
  long long sample = 0;
  std::vector<At> got;
  void run(long long samples, int n) {
    static MidiEmitBuffer out;
    while (samples > 0) {
      const int m = static_cast<int>(std::min<long long>(n, samples));
      engine.process(m, kSr, out);
      for (const auto& e : out) {
        got.push_back({sample + e.sample_offset, e});
      }
      sample += m;
      samples -= m;
    }
  }
  std::vector<MidiEmit> emits() const {
    std::vector<MidiEmit> v;
    for (const auto& a : got) {
      v.push_back(a.e);
    }
    return v;
  }
};

CollisionEvent hit(double t, int ball, double speed, double x = 0.0) {
  CollisionEvent e{};
  e.t = t;
  e.ball_id = ball;
  e.impact_speed = speed;
  e.s = x;
  return e;
}

// The emitter alone, over blocks of `n` samples at 48 kHz, for hand-made hits (Classic pitch:
// ball id → key 60 + id % 24).
std::vector<At> emit_alone(const std::vector<CollisionEvent>& hits,
                           const std::vector<double>& next, const NoteShape& shape,
                           double seconds, int n = 64,
                           const std::vector<NextStrike>& strikes = {},
                           const PitchMap& pitch = bounce::plugin::kClassicPitchMap) {
  static MidiNoteState st;
  st.reset();
  static MidiEmitBuffer out;
  std::vector<At> got;
  const long long blocks = static_cast<long long>(seconds * kSr / n);
  for (long long b = 0; b < blocks; ++b) {
    const double t0 = static_cast<double>(b * n) / kSr;
    const double lo = (static_cast<double>(b * n) - 0.5) / kSr;
    const double hi = (static_cast<double>(b * n + n) - 0.5) / kSr;
    bounce::plugin::emit_midi_for_span(t0, lo, hi, n, kSr, hits, st, out,
                                       pitch, shape, next, strikes);
    for (const auto& e : out) {
      got.push_back({b * n + e.sample_offset, e});
    }
  }
  return got;
}

long long smp(double t) { return std::llround(t * kSr); }

} // namespace

TEST_CASE("B2.3 velocity: the C-003-T1 rule, min, max and curve") {
  // kClassicNoteShape gives clamp(round(8 × speed), 1, 127) bit for bit.
  for (double s = 0.0; s < 20.0; s += 0.0137) {
    CHECK(bounce::plugin::shape_velocity(bounce::plugin::kClassicNoteShape, s) ==
          bounce::plugin::default_map_velocity(s));
  }
  NoteShape n{}; // 1 … 127, linear
  CHECK(bounce::plugin::shape_velocity(n, 0.0) == 1);
  CHECK(bounce::plugin::shape_velocity(n, 15.875) == 127);
  CHECK(bounce::plugin::shape_velocity(n, 500.0) == 127);
  n.velocity_min = 40;
  n.velocity_max = 90;
  int prev = 0;
  for (double s = 0.0; s < 30.0; s += 0.01) {
    const int v = bounce::plugin::shape_velocity(n, s);
    CHECK(v >= 40);
    CHECK(v <= 90);
    CHECK(v >= prev); // harder never softer
    prev = v;
  }
  // Curve: + is louder sooner, − later; the ends stay.
  NoteShape up = n;
  up.velocity_curve = 1.0;
  NoteShape down = n;
  down.velocity_curve = -1.0;
  const double mid = 15.875 / 2.0;
  CHECK(bounce::plugin::shape_velocity(up, mid) > bounce::plugin::shape_velocity(n, mid));
  CHECK(bounce::plugin::shape_velocity(down, mid) < bounce::plugin::shape_velocity(n, mid));
  CHECK(bounce::plugin::shape_velocity(up, 0.0) == 40);
  CHECK(bounce::plugin::shape_velocity(down, 15.875) == 90);
  MESSAGE("40…90 at half speed: curve −1 → " << bounce::plugin::shape_velocity(down, mid)
                                            << ", 0 → " << bounce::plugin::shape_velocity(n, mid)
                                            << ", +1 → " << bounce::plugin::shape_velocity(up, mid));
  // min > max: harder hits play softer. Nothing is invalid: NaN speed, NaN curve.
  NoteShape inv{};
  inv.velocity_min = 120;
  inv.velocity_max = 20;
  CHECK(bounce::plugin::shape_velocity(inv, 0.0) == 120);
  CHECK(bounce::plugin::shape_velocity(inv, 15.875) == 20);
  CHECK(bounce::plugin::shape_velocity(n, std::nan("")) == 40);
  NoteShape bad{};
  bad.velocity_curve = std::nan("");
  bad.length_ms = -3.0;
  bad.air_percent = 1e9;
  bad.velocity_min = -4;
  bad.velocity_max = 400;
  bad.length = static_cast<LengthMode>(9);
  const NoteShape fixed = bounce::plugin::sanitized(bad);
  CHECK(fixed.velocity_curve == 0.0);
  CHECK(fixed.length_ms == bounce::plugin::kMinLengthMs);
  CHECK(fixed.air_percent == bounce::plugin::kMaxAirPercent);
  CHECK(fixed.velocity_min == 0);
  CHECK(fixed.velocity_max == 127);
  CHECK(fixed.length == LengthMode::Fixed);
}

TEST_CASE("a ball's max velocity brings the rule's 1 … 127 down to 1 … max") {
  using bounce::plugin::ball_velocity;
  for (int v = 1; v <= 127; ++v) CHECK(ball_velocity(v, 127) == v); // 127: unchanged
  CHECK(ball_velocity(127, 64) == 64);
  CHECK(ball_velocity(1, 64) == 1);
  CHECK(ball_velocity(64, 64) == 33);
  for (int v = 1; v <= 127; ++v) CHECK(ball_velocity(v, 1) == 1);
  int last = 0;
  for (int v = 1; v <= 127; ++v) { // still louder with speed, never past the max
    const int c = ball_velocity(v, 40);
    CHECK(c >= last);
    CHECK(c <= 40);
    last = c;
  }
  CHECK(last == 40);
}

TEST_CASE("a ball's max velocity: the emitter caps that ball's notes only") {
  const std::vector<CollisionEvent> hits{hit(0.010, 0, 20.0), hit(0.010, 1, 20.0),
                                         hit(0.300, 0, 8.0), hit(0.300, 1, 8.0)};
  const std::vector<double> next(hits.size(), kNoNextHit);
  NoteShape shape{};
  const auto plain = emit_alone(hits, next, shape, 1.0);
  // The same hits with ball 1 capped at 50 (caps by ball id).
  static MidiNoteState st;
  st.reset();
  static MidiEmitBuffer out;
  const std::array<int, 2> caps{127, 50};
  std::vector<At> capped;
  constexpr int n = 64;
  for (long long b = 0; b < static_cast<long long>(kSr / n); ++b) {
    const double t0 = static_cast<double>(b * n) / kSr;
    bounce::plugin::emit_midi_for_span(t0, (b * n - 0.5) / kSr, (b * n + n - 0.5) / kSr, n, kSr,
                                       hits, st, out, bounce::plugin::kClassicPitchMap, shape,
                                       next, {}, caps);
    for (const auto& e : out) capped.push_back({b * n + e.sample_offset, e});
  }
  REQUIRE(plain.size() == capped.size());
  int ons = 0;
  for (std::size_t i = 0; i < plain.size(); ++i) {
    const auto& a = plain[i];
    const auto& c = capped[i];
    CHECK(a.sample == c.sample);
    CHECK(a.e.pitch == c.e.pitch);
    if (a.e.kind != MidiEmitKind::NoteOn) continue;
    ++ons;
    CHECK(c.e.velocity == (a.e.ball_id == 1 ? bounce::plugin::ball_velocity(a.e.velocity, 50)
                                            : a.e.velocity));
  }
  CHECK(ons == 4);
}

TEST_CASE("a ball's max velocity through RtEngine: the same notes at the same samples, softer") {
  auto run = [](int cap) {
    auto setup = make_bowl(4, 9.0);
    setup.balls[2].motion.velocity_max = cap;
    RtEngine engine(setup);
    Params p;
    p.v.ball_count = 4;
    p.v.run = true;
    engine.bind_params(&p);
    Driver d{engine};
    d.run(static_cast<long long>(4.0 * kSr), 256);
    return d.got;
  };
  const auto loud = run(127);
  const auto soft = run(20);
  REQUIRE(loud.size() == soft.size());
  int capped = 0;
  for (std::size_t i = 0; i < loud.size(); ++i) {
    CHECK(loud[i].sample == soft[i].sample);
    CHECK(loud[i].e.pitch == soft[i].e.pitch);
    if (loud[i].e.kind != MidiEmitKind::NoteOn) continue;
    const bool ball2 = loud[i].e.ball_id == 2;
    capped += ball2 ? 1 : 0;
    CHECK(soft[i].e.velocity ==
          (ball2 ? bounce::plugin::ball_velocity(loud[i].e.velocity, 20) : loud[i].e.velocity));
  }
  CHECK(capped > 0);
}

TEST_CASE("B2.3 length: Fixed, Until next hit, Air time, each at its sample") {
  // Ball 0 hits at 0.1, 0.4 and 0.5 s, then nothing is known (it leaves the line).
  const std::vector<CollisionEvent> hits{hit(0.1, 0, 5.0), hit(0.4, 0, 5.0), hit(0.5, 0, 5.0)};
  const std::vector<double> next{0.4, 0.5, kNoNextHit};
  auto offs = [](const std::vector<At>& got) {
    std::vector<long long> v;
    for (const auto& a : got) {
      if (a.e.kind == MidiEmitKind::NoteOff) {
        v.push_back(a.sample);
      }
    }
    return v;
  };
  SUBCASE("Fixed 250 ms: cut by the ball's next hit, else 250 ms") {
    NoteShape s{};
    s.length_ms = 250.0;
    const auto got = emit_alone(hits, next, s, 1.0);
    // 0.1 → 0.35; 0.4 → cut at 0.5 by the ball's next hit (a ball is one voice); 0.5 → 0.75.
    CHECK(offs(got) == std::vector<long long>{smp(0.35), smp(0.5), smp(0.75)});
  }
  SUBCASE("Until next hit: legato, the off on the next on's sample, before it") {
    NoteShape s{};
    s.length = LengthMode::NextHit;
    s.length_ms = 80.0; // the fallback, for the last hit
    const auto got = emit_alone(hits, next, s, 1.0);
    CHECK(offs(got) == std::vector<long long>{smp(0.4), smp(0.5), smp(0.58)});
    for (std::size_t i = 0; i + 1 < got.size(); ++i) {
      if (got[i].e.kind == MidiEmitKind::NoteOn) {
        continue;
      }
      if (got[i + 1].sample == got[i].sample) {
        CHECK(got[i + 1].e.kind == MidiEmitKind::NoteOn); // off, then the next on
      }
    }
    // The offs are the scheduled ones at the next hit's time, not cuts.
    CHECK(same_bits(got[1].e.t, 0.4));
  }
  SUBCASE("Air time 50 %: half the flight to the next hit") {
    NoteShape s{};
    s.length = LengthMode::AirTime;
    s.air_percent = 50.0;
    s.length_ms = 30.0;
    const auto got = emit_alone(hits, next, s, 1.0);
    CHECK(offs(got) == std::vector<long long>{smp(0.25), smp(0.45), smp(0.53)});
  }
  SUBCASE("every note lasts at least 5 ms") {
    NoteShape s{};
    s.length = LengthMode::AirTime;
    s.air_percent = 5.0;
    const std::vector<CollisionEvent> close{hit(0.1, 0, 5.0), hit(0.11, 0, 5.0)};
    const auto got = emit_alone(close, {0.11, kNoNextHit}, s, 0.5);
    REQUIRE(offs(got).size() == 2);
    CHECK(offs(got)[0] == smp(0.105));
  }
  for (const auto mode : {LengthMode::Fixed, LengthMode::NextHit, LengthMode::AirTime}) {
    NoteShape s{};
    s.length = mode;
    std::map<int, int> left;
    std::vector<MidiEmit> e;
    for (const auto& a : emit_alone(hits, next, s, 6.0)) {
      e.push_back(a.e);
    }
    CHECK(keys_balanced_and_silent(e));
  }
}

TEST_CASE("B2.3 one voice per key (D39): retrigger, twins, a ball twice on one sample") {
  NoteShape s{};
  s.length_ms = 1000.0;
  auto ons_offs = [](const std::vector<At>& got) {
    int on = 0;
    int off = 0;
    for (const auto& a : got) {
      (a.e.kind == MidiEmitKind::NoteOn ? on : off) += 1;
    }
    return std::make_pair(on, off);
  };
  auto as_emits = [](const std::vector<At>& got) {
    std::vector<MidiEmit> v;
    for (const auto& a : got) {
      v.push_back(a.e);
    }
    return v;
  };
  SUBCASE("retrigger: a second ball on a sounding key ends it, and only its own off follows") {
    // Balls 0 and 24 both play key 60 under Classic.
    const auto got = emit_alone({hit(0.1, 0, 5.0), hit(0.3, 24, 5.0)}, {}, s, 2.0);
    REQUIRE(got.size() == 4);
    CHECK((got[0].e.kind == MidiEmitKind::NoteOn && got[0].e.ball_id == 0));
    CHECK((got[1].e.kind == MidiEmitKind::NoteOff && got[1].sample == smp(0.3) &&
           got[1].e.ball_id == 0));
    CHECK((got[2].e.kind == MidiEmitKind::NoteOn && got[2].sample == smp(0.3) &&
           got[2].e.ball_id == 24));
    CHECK((got[3].e.kind == MidiEmitKind::NoteOff && got[3].sample == smp(1.3)));
    CHECK(keys_balanced_and_silent(as_emits(got)));
  }
  SUBCASE("twins: one note, lasting to the later off") {
    NoteShape a = s;
    a.length = LengthMode::NextHit;
    const auto got = emit_alone({hit(0.1, 0, 5.0), hit(0.1 + 1e-9, 24, 9.0)}, {0.6, 0.9}, a, 2.0);
    CHECK(ons_offs(got) == std::make_pair(1, 1));
    CHECK(got.back().sample == smp(0.9));
    CHECK(keys_balanced_and_silent(as_emits(got)));
  }
  SUBCASE("a ball twice on one sample: one note") {
    const auto got = emit_alone({hit(0.1, 0, 5.0), hit(0.1, 0, 6.0)}, {}, s, 2.0);
    CHECK(ons_offs(got) == std::make_pair(1, 1));
    CHECK(keys_balanced_and_silent(as_emits(got)));
  }
  SUBCASE("a ball's new note on another key ends its old one; another ball's is left") {
    // Ball 0 (key 60) then ball 1 (key 61), then ball 0 again on key 60 via Classic: its own.
    const auto got = emit_alone({hit(0.1, 0, 5.0), hit(0.2, 1, 5.0), hit(0.3, 0, 5.0)}, {}, s, 2.0);
    CHECK(ons_offs(got) == std::make_pair(3, 3));
    CHECK(keys_balanced_and_silent(as_emits(got)));
  }
}

TEST_CASE("repeats: a ball back on its own note's key within 30 ms strikes no new note") {
  auto as_emits = [](const std::vector<At>& got) {
    std::vector<MidiEmit> v;
    for (const auto& a : got) {
      v.push_back(a.e);
    }
    return v;
  };
  // A corner: hits at 0.1 and 0.112 s, then the ball comes back at 0.6 s.
  const std::vector<double> next{0.112, 0.6, kNoNextHit};
  for (const auto mode : {LengthMode::Fixed, LengthMode::NextHit, LengthMode::AirTime}) {
    for (const bool quiet_first : {true, false}) {
      for (const int block : {64, 480, 4800}) {
        CAPTURE(static_cast<int>(mode));
        CAPTURE(quiet_first);
        CAPTURE(block);
        NoteShape s{};
        s.length = mode;
        s.length_ms = 8.0; // shorter than the gap: the note is held across it all the same
        const double a = quiet_first ? 4.0 : 9.0;
        const double b = quiet_first ? 9.0 : 4.0;
        const auto got = emit_alone({hit(0.1, 0, a), hit(0.112, 0, b), hit(0.6, 0, 6.0)}, next, s,
                                    1.0, block, {{0.0, b}, {}, {}});
        REQUIRE(got.size() == 4); // two notes, not three
        CHECK(keys_balanced_and_silent(as_emits(got)));
        CHECK(got[0].sample == smp(0.1));
        CHECK(got[0].e.velocity == bounce::plugin::shape_velocity(s, 9.0)); // the louder
        const double off = mode == LengthMode::NextHit ? 0.6
                           : mode == LengthMode::Fixed ? 0.112 + 0.008
                                                       : 0.112 + 0.5 * (0.6 - 0.112);
        CHECK(got[1].e.kind == MidiEmitKind::NoteOff);
        CHECK(got[1].sample == smp(off));
        CHECK(got[2].sample == smp(0.6));
        CHECK(got[2].e.velocity == bounce::plugin::shape_velocity(s, 6.0));
      }
    }
  }
  auto ons = [](const std::vector<At>& got) {
    std::vector<long long> v;
    for (const auto& a : got) {
      if (a.e.kind == MidiEmitKind::NoteOn) {
        v.push_back(a.sample);
      }
    }
    return v;
  };
  NoteShape s{};
  s.length_ms = 1000.0;
  SUBCASE("30 ms is the limit") {
    CHECK(ons(emit_alone({hit(0.1, 0, 5.0), hit(0.1295, 0, 5.0)}, {}, s, 1.0)).size() == 1);
    CHECK(ons(emit_alone({hit(0.1, 0, 5.0), hit(0.1305, 0, 5.0)}, {}, s, 1.0)).size() == 2);
  }
  SUBCASE("two balls on one key, however close, are two notes") {
    CHECK(ons(emit_alone({hit(0.1, 0, 5.0), hit(0.11, 24, 5.0)}, {}, s, 1.0)).size() == 2);
  }
  SUBCASE("one ball on two keys is two notes, and the first keeps its own velocity") {
    const PitchMap zones{}; // Position: x picks the key
    const auto got = emit_alone({hit(0.1, 0, 4.0, 0.1), hit(0.11, 0, 9.0, 3.0)}, {0.11, kNoNextHit},
                                s, 1.0, 64, {{3.0, 9.0}, {}}, zones);
    REQUIRE(ons(got).size() == 2);
    CHECK(got[0].e.velocity == bounce::plugin::shape_velocity(s, 4.0));
    // The same x on the other side of the centre is the same key: one note.
    CHECK(ons(emit_alone({hit(0.1, 0, 4.0, 0.1), hit(0.11, 0, 9.0, -0.1)}, {0.11, kNoNextHit}, s,
                         1.0, 64, {{-0.1, 9.0}, {}}, zones))
              .size() == 1);
  }
  SUBCASE("a ball that rattles strikes again every 30 ms, and is never silent") {
    std::vector<CollisionEvent> hits;
    std::vector<double> after;
    std::vector<NextStrike> strikes;
    for (int i = 0; i < 40; ++i) {
      hits.push_back(hit(0.1 + 0.007 * i, 0, 5.0));
      after.push_back(i < 39 ? 0.1 + 0.007 * (i + 1) : kNoNextHit);
      strikes.push_back(i < 39 ? NextStrike{0.0, 5.0} : NextStrike{});
    }
    NoteShape legato{};
    legato.length = LengthMode::NextHit;
    const auto got = emit_alone(hits, after, legato, 1.0, 64, strikes);
    CHECK(keys_balanced_and_silent(as_emits(got)));
    const auto at = ons(got);
    REQUIRE(at.size() == 8); // every fifth hit: 35 ms
    for (std::size_t i = 1; i < at.size(); ++i) {
      CHECK(at[i] - at[i - 1] == doctest::Approx(0.035 * kSr).epsilon(0.001));
    }
    for (std::size_t i = 1; i + 1 < got.size(); i += 2) {
      CHECK(got[i].sample == got[i + 1].sample); // each off on the next on
    }
  }
}

TEST_CASE("repeats: a ball's next strike is read ahead as it then happens, in every preset") {
  // `within` long enough for every next hit: each prediction against the event that came.
  int compared = 0;
  double worst_s = 0.0;
  double worst_speed = 0.0;
  for (const auto& entry : bounce::plugin::factory_presets()) {
    CAPTURE(entry.name);
    LiveSetup setup;
    bounce::plugin::SetupLoadReport report;
    REQUIRE(bounce::plugin::load_preset(entry, setup, report));
    bounce::plugin::LivePlayback pb;
    pb.reset(setup);
    std::array<double, bounce::plugin::kMaxStepsPerAdvance> next{};
    std::array<NextStrike, bounce::plugin::kMaxStepsPerAdvance> strikes{};
    std::map<int, NextStrike> expected;
    int unknown = 0;
    for (int b = 1; b <= 60 * 375; ++b) { // 60 s in blocks of 128 samples
      pb.clear_diag_events();
      pb.advance_to(b * 128 / kSr);
      pb.diag_next_hits(next);
      pb.diag_next_strikes(next, 1e9, strikes);
      const auto evs = pb.diag_events();
      for (std::size_t i = 0; i < evs.size(); ++i) {
        const auto& e = evs[i];
        if (const auto it = expected.find(e.ball_id); it != expected.end()) {
          worst_s = std::max(worst_s, std::fabs(it->second.s - e.s));
          worst_speed = std::max(worst_speed, std::fabs(it->second.impact_speed - e.impact_speed));
          ++compared;
        }
        expected.erase(e.ball_id);
        if (strikes[i].known()) {
          expected[e.ball_id] = strikes[i];
        } else {
          unknown += std::isfinite(next[i]) ? 1 : 0;
        }
      }
    }
    CHECK(unknown == 0);
  }
  MESSAGE(compared << " strikes read ahead: worst " << worst_s << " in x, " << worst_speed
                   << " in speed");
  CHECK(compared > 5000);
  CHECK(worst_s < 1e-9);
  CHECK(worst_speed < 1e-7);
}

TEST_CASE("repeats: Golden thread plays its corner once, whatever the host's blocks") {
  int grid = 0; // kGridChoices: off
  SUBCASE("as it is") {}
  SUBCASE("quantized to 1/16") { grid = 3; }
  for (const auto& entry : bounce::plugin::factory_presets()) {
    if (entry.name != "Golden thread") {
      continue;
    }
    LiveSetup setup;
    bounce::plugin::SetupLoadReport report;
    REQUIRE(bounce::plugin::load_preset(entry, setup, report));
    // As the plugin plays it: the Tempo lock runs the physics clock at 138 / 120, and the
    // 30 ms are the listener's.
    REQUIRE(setup.tempo.lock);
    auto run = [&](int block) {
      RtEngine engine(setup);
      Params p;
      p.v.run = true;
      p.v.ball_count = 1;
      p.v.notes = setup.notes;
      p.v.tempo = setup.tempo;
      p.v.tempo.quantize = grid;
      engine.bind_params(&p);
      Driver d{engine};
      d.run(static_cast<long long>(300.0 * kSr), block);
      p.v.run = false;
      d.run(4096, block);
      CHECK(keys_balanced_and_silent(d.emits()));
      return d.got;
    };
    const auto a = run(64);
    const auto b = run(1024);
    REQUIRE(a.size() == b.size());
    bool same = true;
    std::map<int, long long> last;
    long long closest = 1LL << 60;
    for (std::size_t i = 0; i < a.size(); ++i) {
      same = same && a[i].sample == b[i].sample && a[i].e.kind == b[i].e.kind &&
             a[i].e.pitch == b[i].e.pitch && a[i].e.velocity == b[i].e.velocity;
      if (a[i].e.kind == MidiEmitKind::NoteOn) {
        if (const auto it = last.find(a[i].e.pitch); it != last.end()) {
          closest = std::min(closest, a[i].sample - it->second);
        }
        last[a[i].e.pitch] = a[i].sample;
      }
    }
    CHECK(same);
    CHECK(closest >= static_cast<long long>(0.030 * kSr) - 1);
    CHECK(a.size() / 2 > 400);
    MESSAGE("Golden thread, 5 min: " << a.size() / 2 << " notes, one key twice at the closest "
                                     << 1000.0 * static_cast<double>(closest) / kSr << " ms apart");
  }
}

TEST_CASE("B2.3 each mode on a 100-ball bowl: no stuck notes, same MIDI on replay") {
  // RtEngine with bound parameters, as processBlock runs it: Position pitch (twins share
  // keys), each length mode, a velocity curve. Then: stop and start again, fewer balls
  // (balls removed take effect at the next start), more, a setup loaded while running.
  struct Mode {
    LengthMode length;
    double ms;
    double air;
    double curve;
  };
  const Mode modes[] = {{LengthMode::Fixed, 100.0, 50.0, 0.0},
                        {LengthMode::Fixed, 1500.0, 50.0, 0.5},
                        {LengthMode::NextHit, 100.0, 50.0, -0.5},
                        {LengthMode::AirTime, 100.0, 30.0, 0.0},
                        {LengthMode::AirTime, 4000.0, 100.0, 1.0}};
  for (const auto& m : modes) {
    CAPTURE(static_cast<int>(m.length));
    CAPTURE(m.ms);
    auto script = [&](int block) {
      const auto setup = make_bowl(100, 9.0);
      RtEngine engine(setup);
      Params p;
      p.v.ball_count = 100;
      p.v.notes.length = m.length;
      p.v.notes.length_ms = m.ms;
      p.v.notes.air_percent = m.air;
      p.v.notes.velocity_min = 20;
      p.v.notes.velocity_max = 110;
      p.v.notes.velocity_curve = m.curve;
      engine.bind_params(&p);
      Driver d{engine};
      p.v.run = true;
      d.run(static_cast<long long>(8.0 * kSr), block);
      p.v.run = false; // stop
      d.run(4096, block);
      std::map<int, int> left;
      const bool stop_clean = keys_balanced(d.emits(), &left) && left.empty();
      p.v.run = true; // start again
      d.run(static_cast<long long>(3.0 * kSr), block);
      p.v.ball_count = 30; // balls removed: at the next start
      d.run(static_cast<long long>(1.0 * kSr), block);
      p.v.run = false;
      d.run(4096, block);
      p.v.run = true;
      d.run(static_cast<long long>(3.0 * kSr), block);
      p.v.ball_count = 100;
      p.v.notes.length = LengthMode::NextHit; // changed while notes sound
      d.run(static_cast<long long>(1.0 * kSr), block);
      engine.load(make_bowl(7, 8.0), true); // a new setup while running ends the notes
      d.run(static_cast<long long>(2.0 * kSr), block);
      p.v.run = false;
      d.run(4096, block);
      return std::make_pair(d, stop_clean);
    };
    const auto [a, stop_clean] = script(64);
    const auto [b, stop_clean_b] = script(64);
    std::string why;
    CHECK(stop_clean);
    CHECK(keys_balanced_and_silent(a.emits(), &why));
    INFO(why);
    CHECK(same_emits(a.emits(), b.emits()));
    // Another block size: the same notes at the same samples (B1.4's window rule).
    const auto [c, stop_clean_c] = script(480);
    bool same_samples = a.got.size() == c.got.size();
    for (std::size_t i = 0; same_samples && i < a.got.size(); ++i) {
      same_samples = a.got[i].sample == c.got[i].sample && a.got[i].e.pitch == c.got[i].e.pitch &&
                     a.got[i].e.kind == c.got[i].e.kind &&
                     a.got[i].e.velocity == c.got[i].e.velocity;
    }
    CHECK(same_samples);
    int ons = 0;
    double held = 0.0;
    std::map<int, double> on_t;
    int vmin = 127;
    int vmax = 0;
    for (const auto& x : a.got) {
      const int key = x.e.pitch;
      if (x.e.kind == MidiEmitKind::NoteOn) {
        ++ons;
        on_t[key] = static_cast<double>(x.sample) / kSr;
        vmin = std::min(vmin, x.e.velocity);
        vmax = std::max(vmax, x.e.velocity);
      } else {
        held += static_cast<double>(x.sample) / kSr - on_t[key];
      }
    }
    CHECK(ons > 500);
    CHECK(vmin >= 20);
    CHECK(vmax <= 110);
    MESSAGE("mode " << static_cast<int>(m.length) << " (" << m.ms << " ms, air " << m.air
                    << " %, curve " << m.curve << "), 18 s with stops and restarts: " << ons
                    << " notes, mean length " << 1000.0 * held / ons << " ms, velocities "
                    << vmin << "…" << vmax << ", replay identical, 64 vs 480-sample blocks "
                    << std::string(same_samples ? "identical" : "DIFFER"));
  }
}

TEST_CASE("B2.3 a ball's notes in each mode follow its flight") {
  // One ball bouncing in the bowl, no other ball: every note is that ball's.
  for (const auto mode : {LengthMode::NextHit, LengthMode::AirTime}) {
    const auto setup = make_bowl(1, 9.0);
    RtEngine engine(setup);
    Params p;
    p.v.ball_count = 1;
    p.v.run = true;
    p.v.notes.length = mode;
    p.v.notes.air_percent = 40.0;
    engine.bind_params(&p);
    Driver d{engine};
    d.run(static_cast<long long>(40.0 * kSr), 256);
    std::vector<long long> on_at;
    std::vector<long long> off_at;
    for (const auto& a : d.got) {
      (a.e.kind == MidiEmitKind::NoteOn ? on_at : off_at).push_back(a.sample);
    }
    REQUIRE(on_at.size() > 5);
    int checked = 0;
    for (std::size_t i = 0; i + 1 < on_at.size() && i < off_at.size(); ++i) {
      const double flight = static_cast<double>(on_at[i + 1] - on_at[i]);
      if (mode == LengthMode::NextHit) {
        CHECK(off_at[i] == on_at[i + 1]);
      } else {
        CHECK(std::llabs(off_at[i] - on_at[i] - std::llround(0.4 * flight)) <= 1);
      }
      ++checked;
    }
    MESSAGE(std::string(mode == LengthMode::NextHit ? "Until next hit" : "Air time 40 %")
            << ": " << checked << " notes checked against the ball's next hit");
  }
}

TEST_CASE("B2.3 note length and velocity are saved with the setup (version 5)") {
  using bounce::plugin::parse_setup_json;
  using bounce::plugin::setup_to_json;
  using bounce::plugin::SetupLoadReport;
  std::mt19937_64 rng(0xB23);
  std::uniform_real_distribution<double> u(0.0, 1.0);
  for (int i = 0; i < 300; ++i) {
    auto setup = bounce::plugin::make_default_live_setup();
    NoteShape n{};
    n.length = static_cast<LengthMode>(static_cast<int>(u(rng) * 3.0));
    n.length_ms = 5.0 + u(rng) * 3995.0;
    n.air_percent = 5.0 + u(rng) * 95.0;
    n.velocity_min = 1 + static_cast<int>(u(rng) * 126.0);
    n.velocity_max = 1 + static_cast<int>(u(rng) * 126.0);
    n.velocity_curve = u(rng) * 2.0 - 1.0;
    setup.notes = n;
    const auto text = setup_to_json(setup);
    LiveSetup back;
    SetupLoadReport report;
    REQUIRE_MESSAGE(parse_setup_json(text, back, report), report.error);
    CHECK(report.notes.empty());
    CHECK(back.notes == setup.notes);
    CHECK(setup_to_json(back) == text);
  }
  const auto text = setup_to_json(bounce::plugin::make_default_live_setup());
  CHECK(text.find(R"("notes": {"length": "fixed", "length_ms": 100, "air_percent": 50, )"
                  R"("velocity_min": 1, "velocity_max": 127, "velocity_curve": 0})") !=
        std::string::npos);
  // Versions 1–4 have no block: the defaults.
  for (const char* old : {R"({"schema": "bounce-plugin-setup-v1"})",
                          R"({"schema": "bounce-plugin-setup", "version": 4})"}) {
    LiveSetup out;
    SetupLoadReport report;
    REQUIRE(parse_setup_json(old, out, report));
    CHECK(out.notes == NoteShape{});
    CHECK(report.notes.empty());
  }
  // Unusable fields fall back one by one, with a note each.
  LiveSetup out;
  SetupLoadReport report;
  REQUIRE(parse_setup_json(R"({"schema": "bounce-plugin-setup", "version": 5,
    "notes": {"length": "forever", "length_ms": 0, "air_percent": 300, "velocity_min": 0,
              "velocity_max": 12.5, "velocity_curve": "steep"}})",
                           out, report));
  for (const auto& n : report.notes) {
    MESSAGE("note: " << n);
  }
  CHECK(report.notes.size() == 5); // velocity_min 0 is clamped to 1, not refused
  CHECK(out.notes == NoteShape{});
}

TEST_CASE("B2.4 deferred: Bounce sends on one MIDI channel, channel 1") {
  // B2.4 (channel per ball, CC) is Later (the user: "just one for now"). Until
  // then every event the audio thread sends is on JUCE channel 0, which processBlock sends as
  // MIDI channel 1: note-ons, note-offs from lengths, retriggers (D39), stops and restarts.
  long events = 0;
  for (const auto mode : {LengthMode::Fixed, LengthMode::NextHit, LengthMode::AirTime}) {
    const auto setup = make_bowl(100, 9.0);
    RtEngine engine(setup);
    Params p;
    p.v.ball_count = 100;
    p.v.notes.length = mode;
    engine.bind_params(&p);
    Driver d{engine};
    p.v.run = true;
    d.run(static_cast<long long>(6.0 * kSr), 128);
    p.v.run = false; // the stop's note-offs
    d.run(1024, 128);
    p.v.run = true;
    d.run(static_cast<long long>(2.0 * kSr), 128);
    engine.load(make_bowl(9, 8.0), true); // the notes ended by a new setup
    d.run(static_cast<long long>(2.0 * kSr), 128);
    for (const auto& a : d.got) {
      CHECK(a.e.channel == bounce::plugin::kDefaultMidiChannel);
    }
    events += static_cast<long>(d.got.size());
  }
  CHECK(bounce::plugin::kDefaultMidiChannel == 0); // JUCE 0 = MIDI channel 1
  CHECK(events > 1000);
  MESSAGE(events << " MIDI events, all on channel 1");
}
