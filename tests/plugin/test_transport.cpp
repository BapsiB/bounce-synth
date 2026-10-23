// SPDX-License-Identifier: GPL-3.0-only
// B1.4: following the host's transport — start from rest, stop, jumps, loops, N-bar
// restarts — and its determinism: the same host start position gives the same MIDI.
#include "host_transport.hpp"
#include "plugin_test_util.hpp"
#include "rt_engine.hpp"

#include <doctest/doctest.h>

#include <atomic>
#include <cmath>
#include <cstdint>
#include <map>
#include <string>
#include <tuple>
#include <vector>

using bounce::plugin::CueKind;
using bounce::plugin::CueList;
using bounce::plugin::CueReason;
using bounce::plugin::DisplaySnapshot;
using bounce::plugin::HostFollower;
using bounce::plugin::HostPosition;
using bounce::plugin::LiveSetup;
using bounce::plugin::MidiEmit;
using bounce::plugin::MidiEmitBuffer;
using bounce::plugin::MidiEmitKind;
using bounce::plugin::RtEngine;
using bounce::plugin::RtParamSource;
using bounce::plugin::RtParamValues;
using bounce::plugin::SetupLoadReport;
using bounce::plugin::test::make_bowl;
using bounce::plugin::test::same_bits;

namespace {

constexpr double kSr = 48000.0;

struct Params final : RtParamSource {
  std::atomic<double> gravity{11.0};
  std::atomic<bool> run{false};
  std::atomic<int> balls{1};
  std::atomic<bool> follow{true};
  std::atomic<int> restart_bars{0};
  RtParamValues read() const noexcept override {
    RtParamValues v;
    v.gravity = gravity.load();
    v.run = run.load();
    v.ball_count = balls.load();
    v.follow_host = follow.load();
    v.restart_bars = restart_bars.load();
    return v;
  }
};

// A host: tempo, 4/4 unless set, a loop it wraps inside a block (or, with split_at_loop,
// by cutting the block at the loop's end, as some hosts do).
struct FakeHost {
  double bpm = 120.0;
  int num = 4;
  int den = 4;
  bool playing = false;
  double ppq = 0.0;
  bool looping = false;
  double loop_start = 0.0;
  double loop_end = 0.0;
  bool split_at_loop = false;

  double bar_len() const { return num * 4.0 / den; }
  double per_sample() const { return bpm / (60.0 * kSr); }
  HostPosition at() const {
    HostPosition hp;
    hp.has_position = true;
    hp.playing = playing;
    hp.ppq = ppq;
    hp.bpm = bpm;
    hp.has_bar_start = true;
    hp.bar_start_ppq = std::floor(ppq / bar_len()) * bar_len();
    hp.ts_numerator = num;
    hp.ts_denominator = den;
    hp.looping = looping;
    hp.loop_start_ppq = loop_start;
    hp.loop_end_ppq = loop_end;
    return hp;
  }
  // The block length the host uses now, for a nominal `n`.
  int block(int n) const {
    if (!split_at_loop || !playing || !looping || ppq >= loop_end) {
      return n;
    }
    const double to_end = std::round((loop_end - ppq) / per_sample());
    return to_end >= 1.0 && to_end < n ? static_cast<int>(to_end) : n;
  }
  void advance(int n) {
    if (!playing) {
      return;
    }
    const bool inside = looping && ppq < loop_end;
    ppq += n * per_sample();
    if (inside && ppq >= loop_end - 1e-9) {
      ppq = loop_start + (ppq - loop_end);
      if (std::abs(ppq - loop_start) < 1e-9) {
        ppq = loop_start;
      }
    }
  }
};

// A MIDI event with its sample counted from the run's first block.
struct AbsEmit {
  MidiEmit e;
  std::int64_t sample = 0;
};

struct Driver {
  RtEngine& engine;
  FakeHost& host;
  std::int64_t sample = 0;
  MidiEmitBuffer out;
  std::vector<AbsEmit> emits;
  bool pass_host = true;

  // Runs `samples` samples in blocks of `n` (or the sizes `sizes` cycles through).
  void run(std::int64_t samples, int n, const std::vector<int>& sizes = {}) {
    std::int64_t done = 0;
    std::size_t k = 0;
    while (done < samples) {
      int want = sizes.empty() ? n : sizes[k++ % sizes.size()];
      want = static_cast<int>(std::min<std::int64_t>(want, samples - done));
      const int len = host.block(want);
      const HostPosition hp = host.at();
      engine.process(len, kSr, out, pass_host ? &hp : nullptr);
      for (const auto& e : out) {
        emits.push_back({e, sample + e.sample_offset});
      }
      host.advance(len);
      sample += len;
      done += len;
    }
  }
};

bool same_midi(const MidiEmit& a, const MidiEmit& b) {
  return a.kind == b.kind && a.pitch == b.pitch && a.velocity == b.velocity &&
         a.channel == b.channel && a.ball_id == b.ball_id;
}

// Same events at the same samples, relative to each stream's origin.
bool same_stream(const std::vector<AbsEmit>& a, std::int64_t a0, const std::vector<AbsEmit>& b,
                 std::int64_t b0, std::string* why = nullptr) {
  if (a.size() != b.size()) {
    if (why) {
      *why = "sizes " + std::to_string(a.size()) + " vs " + std::to_string(b.size());
    }
    return false;
  }
  for (std::size_t i = 0; i < a.size(); ++i) {
    if (!same_midi(a[i].e, b[i].e) || a[i].sample - a0 != b[i].sample - b0) {
      if (why) {
        *why = "event " + std::to_string(i) + ": sample " + std::to_string(a[i].sample - a0) +
               " vs " + std::to_string(b[i].sample - b0);
      }
      return false;
    }
  }
  return true;
}

std::vector<AbsEmit> slice(const std::vector<AbsEmit>& all, std::int64_t from, std::int64_t to) {
  std::vector<AbsEmit> out;
  for (const auto& x : all) {
    if (x.sample >= from && x.sample < to) {
      out.push_back(x);
    }
  }
  return out;
}

// Drops the note-offs at the slice's first sample (the notes a restart there ended).
std::vector<AbsEmit> body(const std::vector<AbsEmit>& part, std::int64_t from) {
  std::vector<AbsEmit> out;
  for (const auto& x : part) {
    if (!(x.sample == from && x.e.kind == MidiEmitKind::NoteOff)) {
      out.push_back(x);
    }
  }
  return out;
}

// Notes still sounding after a stream: (channel, pitch, ball) → count.
std::map<std::tuple<int, int, int>, int> sounding(const std::vector<AbsEmit>& s) {
  std::map<std::tuple<int, int, int>, int> on;
  for (const auto& x : s) {
    const auto key = std::make_tuple(x.e.channel, x.e.pitch, x.e.ball_id);
    if (x.e.kind == MidiEmitKind::NoteOn) {
      ++on[key];
    } else if (on[key] > 0) {
      --on[key];
    }
  }
  for (auto it = on.begin(); it != on.end();) {
    it = it->second == 0 ? on.erase(it) : std::next(it);
  }
  return on;
}

int count_kind(const std::vector<AbsEmit>& s, MidiEmitKind k) {
  int n = 0;
  for (const auto& x : s) {
    n += x.e.kind == k ? 1 : 0;
  }
  return n;
}

struct Rig {
  LiveSetup setup;
  Params params;
  RtEngine engine;
  FakeHost host;
  Driver drive;
  explicit Rig(int balls)
      : setup(make_bowl(balls, 9.0, 11.0)), engine(setup), drive{engine, host} {
    params.balls = balls;
    engine.bind_params(&params);
  }
  DisplaySnapshot display() {
    DisplaySnapshot d;
    engine.read_display(d);
    return d;
  }
};

} // namespace

TEST_CASE("B1.4 HostFollower: start, bar restarts on their sample, stop") {
  HostFollower f;
  CueList cues;
  HostPosition hp;
  hp.has_position = true;
  hp.bpm = 120.0; // 1 quarter = 24000 samples at 48 kHz; a 4/4 bar = 96000
  hp.ppq = 3.5;
  hp.playing = false;
  f.plan(hp, 512, kSr, 1, cues);
  CHECK(cues.count == 0); // stopped from the start: nothing to stop

  hp.playing = true;
  f.plan(hp, 512, kSr, 1, cues);
  REQUIRE(cues.count == 1);
  CHECK(cues.items[0].kind == CueKind::Start);
  CHECK(cues.items[0].sample == 0);
  CHECK(f.bar_number() == 1);

  // Bar 2 starts at ppq 4: 12000 samples after ppq 3.5, in block 23 at sample 224.
  int bars_cues = 0;
  for (int b = 1; b < 60; ++b) {
    hp.ppq = 3.5 + b * 512.0 / 24000.0;
    f.plan(hp, 512, kSr, 1, cues);
    for (const auto& c : cues) {
      CHECK(c.kind == CueKind::Restart);
      CHECK(c.reason == CueReason::Bars);
      CHECK(b == 23);
      CHECK(c.sample == 224);
      ++bars_cues;
    }
  }
  CHECK(bars_cues == 1);
  CHECK(f.bar_number() == 2);

  hp.playing = false;
  f.plan(hp, 512, kSr, 1, cues);
  REQUIRE(cues.count == 1);
  CHECK(cues.items[0].kind == CueKind::Stop);
}

TEST_CASE("B1.4 HostFollower: sections of N bars, 3/4 and 6/8, count-in, tempo changes") {
  struct Case {
    int num, den, bars;
    double start_ppq;
  };
  for (const Case c : {Case{4, 4, 2, 0.0}, Case{3, 4, 4, 1.0}, Case{6, 8, 1, 0.25},
                       Case{4, 4, 1, -4.0} /* a one-bar count-in */}) {
    CAPTURE(c.num);
    CAPTURE(c.den);
    CAPTURE(c.bars);
    HostFollower f;
    CueList cues;
    FakeHost h;
    h.num = c.num;
    h.den = c.den;
    h.ppq = c.start_ppq;
    h.playing = true;
    const double section = c.bars * h.bar_len(); // quarters
    std::vector<double> at; // ppq of each Bars cue
    for (int b = 0; b < 4000; ++b) {
      h.bpm = 120.0 + 40.0 * std::sin(b * 0.01); // the tempo moves all the time
      const auto hp = h.at();
      f.plan(hp, 480, kSr, c.bars, cues);
      for (const auto& cue : cues) {
        if (b == 0) {
          CHECK(cue.kind == CueKind::Start);
          continue;
        }
        REQUIRE(cue.kind == CueKind::Restart); // no false jumps from the tempo
        CHECK(cue.reason == CueReason::Bars);
        at.push_back(hp.ppq + cue.sample * hp.bpm / (60.0 * kSr));
      }
      h.advance(480);
    }
    REQUIRE(at.size() > 5);
    for (double p : at) {
      const double k = p / section;
      CHECK(std::abs(k - std::round(k)) * section < 0.002); // on a section line (< 1 sample)
    }
    for (std::size_t i = 1; i < at.size(); ++i) {
      CHECK(std::abs(at[i] - at[i - 1] - section) < 2e-4); // within 2 samples (cues are whole samples)
    }
  }
}

TEST_CASE("B1.4 the same host start position twice gives the same MIDI") {
  // Bar 3, beat 2.5; restart every 2 bars on, so restarts also fall inside blocks.
  for (const int restart : {0, 2}) {
    CAPTURE(restart);
    Rig r(30);
    r.params.restart_bars = restart;
    r.host.ppq = 9.5;
    r.drive.run(4800, 512); // stopped: nothing
    CHECK(r.drive.emits.empty());

    const auto take = [&](std::int64_t seconds) {
      r.host.ppq = 9.5;
      r.host.playing = true;
      const std::int64_t from = r.drive.sample;
      r.drive.run(seconds * 48000, 512);
      r.host.playing = false;
      r.drive.run(2048, 512); // the stop ends what sounds
      return std::make_pair(from, slice(r.drive.emits, from, r.drive.sample));
    };
    const auto [a0, a] = take(30);
    const auto [b0, b] = take(30);
    std::string why;
    MESSAGE("restart " << restart << ": 30 s, note_on=" << count_kind(a, MidiEmitKind::NoteOn));
    CHECK(count_kind(a, MidiEmitKind::NoteOn) > 300);
    CHECK(same_stream(a, a0, b, b0, &why));
    INFO(why);
    CHECK(sounding(a).empty()); // the stop ended every note
    CHECK(sounding(b).empty());

    // Another engine, another host cutting its blocks differently (64 … 1024 samples,
    // changing all the time): the same MIDI at the same samples.
    Rig s(30);
    s.params.restart_bars = restart;
    s.host.ppq = 9.5;
    s.host.playing = true;
    s.drive.run(30 * 48000, 0, {64, 1024, 333, 128, 777, 1000, 32, 512});
    s.host.playing = false;
    s.drive.run(2048, 256);
    CHECK(same_stream(a, a0, s.drive.emits, 0, &why));
    INFO(why);
  }
}

TEST_CASE("B1.4 a looped 4-bar region restarts cleanly on every pass") {
  for (const bool split : {false, true}) {
    for (const int restart : {0, 4, 1}) {
      CAPTURE(split);
      CAPTURE(restart);
      Rig r(40);
      r.params.restart_bars = restart;
      r.host.looping = true;
      r.host.loop_start = 16.0; // bars 5–8: one 4-bar section
      r.host.loop_end = 32.0;
      r.host.split_at_loop = split;
      r.host.ppq = 16.0;
      r.host.playing = true;
      const std::int64_t pass = 384000; // 16 quarters at 120 BPM, 48 kHz
      const int passes = 6;
      r.drive.run(passes * pass, 448); // 448 does not divide the loop
      const auto d = r.display();
      const int starts = restart == 1 ? 4 : 1; // (re)starts per pass: the wrap, bar lines
      CHECK(d.restarts == static_cast<std::uint64_t>(passes * starts));

      const auto first = body(slice(r.drive.emits, 0, pass), 0);
      // B2.3: > 150, no longer > 300: the bowl's mirrored twins play one note (D39).
      CHECK(count_kind(first, MidiEmitKind::NoteOn) > 150);
      int ended_at_wraps = 0;
      for (int k = 1; k < passes; ++k) {
        const std::int64_t from = k * pass;
        const auto part = slice(r.drive.emits, from, from + pass);
        std::string why;
        CHECK(same_stream(first, 0, body(part, from), from, &why));
        INFO("pass " << k << ": " << why);
        // Cleanly: the notes sounding at the wrap end there, and only those.
        const auto before = sounding(slice(r.drive.emits, 0, from));
        int offs_at_wrap = 0;
        for (const auto& x : part) {
          offs_at_wrap += (x.sample == from && x.e.kind == MidiEmitKind::NoteOff) ? 1 : 0;
        }
        int sounding_before = 0;
        for (const auto& [key, n] : before) {
          sounding_before += n;
        }
        CHECK(offs_at_wrap == sounding_before);
        CHECK(sounding(slice(r.drive.emits, 0, from + 1)).empty());
        ended_at_wraps += offs_at_wrap;
      }
      MESSAGE("split=" << split << " restart=" << restart << ": pass note_on="
                       << count_kind(first, MidiEmitKind::NoteOn)
                       << ", notes ended at the wraps=" << ended_at_wraps);
    }
  }
}

TEST_CASE("B1.4 N-bar restarts replay each section, tempo changes alone never restart") {
  Rig r(25);
  r.params.restart_bars = 2;
  r.host.ppq = 0.0;
  r.host.playing = true;
  const std::int64_t section = 192000; // 2 bars at 120 BPM
  r.drive.run(6 * section, 500);
  const auto first = body(slice(r.drive.emits, 0, section), 0);
  for (int k = 1; k < 6; ++k) {
    std::string why;
    CHECK(same_stream(first, 0, body(slice(r.drive.emits, k * section, (k + 1) * section),
                                     k * section),
                      k * section, &why));
    INFO(why);
  }
  CHECK(r.display().restarts == 6);

  Rig t(25); // restarts off, tempo moving: one start, nothing else
  t.host.playing = true;
  for (int b = 0; b < 2000; ++b) {
    t.host.bpm = 100.0 + 60.0 * std::sin(b * 0.02);
    t.drive.run(512, 512);
  }
  CHECK(t.display().restarts == 1);
}

TEST_CASE("B1.4 a jump while playing restarts from rest; stop stops and ends the notes") {
  Rig r(20);
  r.host.playing = true;
  r.host.ppq = 0.0;
  r.drive.run(10 * 48000, 256);
  auto d = r.display();
  CHECK(d.running);
  CHECK(d.restarts == 1);
  CHECK(d.play_time == doctest::Approx(10.0));

  // The user moves the playhead to bar 9 while it plays.
  r.host.ppq = 32.0;
  const std::int64_t jump = r.drive.sample;
  r.drive.run(5 * 48000, 256);
  d = r.display();
  CHECK(d.restarts == 2);
  CHECK(d.last_restart == CueReason::Jump);
  CHECK(d.play_time == doctest::Approx(5.0));
  CHECK(sounding(slice(r.drive.emits, 0, jump + 1)).empty());

  // From rest: what follows the jump is a fresh start's MIDI.
  Rig fresh(20);
  fresh.host.playing = true;
  fresh.host.ppq = 32.0;
  fresh.drive.run(5 * 48000, 256);
  std::string why;
  CHECK(same_stream(body(slice(r.drive.emits, jump, r.drive.sample), jump), jump,
                    fresh.drive.emits, 0, &why));
  INFO(why);

  // Stop: ended at its first sample, then silence; the balls stay where they are.
  r.host.playing = false;
  const std::int64_t stop = r.drive.sample;
  r.drive.run(2 * 48000, 256);
  const auto after = slice(r.drive.emits, stop, r.drive.sample);
  for (const auto& x : after) {
    CHECK(x.e.kind == MidiEmitKind::NoteOff);
    CHECK(x.sample == stop);
  }
  CHECK(sounding(r.drive.emits).empty());
  d = r.display();
  CHECK(!d.running);
  CHECK(d.host_in_charge);
  CHECK(!d.host_playing);
  CHECK(d.play_time == doctest::Approx(5.0)); // stopped where it was, 5 s after the jump
}

TEST_CASE("B1.4 Run drives without a host position or with Follow host off") {
  SUBCASE("no host (the Standalone app)") {
    Rig r(10);
    r.drive.pass_host = false;
    r.drive.run(48000, 512);
    CHECK(r.drive.emits.empty());
    r.params.run = true;
    r.drive.run(10 * 48000, 512);
    CHECK(count_kind(r.drive.emits, MidiEmitKind::NoteOn) > 20);
    CHECK(!r.display().host_in_charge);
  }
  SUBCASE("a host with a transport, Follow host off") {
    Rig r(10);
    r.params.follow = false;
    r.host.playing = true;
    r.drive.run(5 * 48000, 512);
    CHECK(r.drive.emits.empty()); // the host plays, Run is off
    r.params.run = true;
    r.drive.run(5 * 48000, 512);
    CHECK(count_kind(r.drive.emits, MidiEmitKind::NoteOn) > 10);
    CHECK(!r.display().host_in_charge);
  }
  SUBCASE("Follow host turned on while Run plays and the host is stopped: stops") {
    Rig r(10);
    r.params.follow = false;
    r.params.run = true;
    r.drive.run(5 * 48000, 512);
    CHECK(r.display().running);
    r.params.follow = true;
    r.drive.run(512, 512);
    const auto d = r.display();
    CHECK(d.host_in_charge);
    CHECK(!d.running);
    CHECK(sounding(r.drive.emits).empty());
  }
  SUBCASE("Run alone, Follow host on but the host gives no position") {
    Rig r(10);
    r.params.run = true;
    MidiEmitBuffer out;
    HostPosition none; // has_position false
    int ons = 0;
    for (int b = 0; b < 1000; ++b) {
      r.engine.process(480, kSr, out, &none);
      for (const auto& e : out) {
        ons += e.kind == MidiEmitKind::NoteOn ? 1 : 0;
      }
    }
    CHECK(ons > 10);
  }
}

TEST_CASE("B1.4 Follow host and Restart every are saved with the setup") {
  auto setup = make_bowl(7, 9.0, 11.0);
  setup.follow_host = false;
  setup.restart_bars = 4;
  LiveSetup back;
  SetupLoadReport report;
  REQUIRE(bounce::plugin::parse_setup_json(bounce::plugin::setup_to_json(setup), back, report));
  CHECK(report.notes.empty());
  CHECK(!back.follow_host);
  CHECK(back.restart_bars == 4);

  // A version-2 state (B1.2/B1.3) has none: the defaults, without a note.
  REQUIRE(bounce::plugin::parse_setup_json(
      R"({"schema": "bounce-plugin-setup", "version": 2, "gravity": 9})", back, report));
  CHECK(back.follow_host);
  CHECK(back.restart_bars == 0);
  CHECK(report.notes.empty());

  REQUIRE(bounce::plugin::parse_setup_json(
      R"({"schema": "bounce-plugin-setup", "version": 3,
          "transport": {"follow_host": 1, "restart_bars": 3}})",
      back, report));
  CHECK(back.follow_host);
  CHECK(back.restart_bars == 0);
  CHECK(report.notes.size() == 2);
}
