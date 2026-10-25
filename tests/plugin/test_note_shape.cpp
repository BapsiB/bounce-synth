// SPDX-License-Identifier: GPL-3.0-only
// B2.3: note length (Fixed / Until next hit / Air time) and velocity (min, max, curve), and
// one voice per key (D39), as the audio thread plays them. No stuck notes on stop, restart
// or ball removal; the same MIDI on every replay.
#include "note_shape.hpp"
#include "plugin_test_util.hpp"
#include "rt_engine.hpp"

#include <doctest/doctest.h>

#include <algorithm>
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
using bounce::plugin::NoteShape;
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
                           double seconds, int n = 64) {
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
                                       bounce::plugin::kClassicPitchMap, shape, next);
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
