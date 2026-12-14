// SPDX-License-Identifier: GPL-3.0-only
// B2.6: Tempo lock and output quantize (D36). The lock's reference fall lands on the beat
// with no drift (10 minutes), at any tempo and through tempo changes; quantized notes sit on
// the host's grid, never before their hit and at most one grid gap after; the same host
// position gives the same MIDI however the host cuts its blocks; no note is left sounding.
#include "host_transport.hpp"
#include "plugin_test_util.hpp"
#include "rt_engine.hpp"
#include "tempo.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <map>
#include <memory>
#include <random>
#include <set>
#include <string>
#include <tuple>
#include <vector>

using bounce::plugin::BeatClock;
using bounce::plugin::DisplaySnapshot;
using bounce::plugin::HostPosition;
using bounce::plugin::LengthMode;
using bounce::plugin::LiveSetup;
using bounce::plugin::LivePlayback;
using bounce::plugin::LockProblem;
using bounce::plugin::MidiEmit;
using bounce::plugin::MidiEmitBuffer;
using bounce::plugin::MidiEmitKind;
using bounce::plugin::NoteShape;
using bounce::plugin::RtEngine;
using bounce::plugin::RtParamSource;
using bounce::plugin::RtParamValues;
using bounce::plugin::SetupLoadReport;
using bounce::plugin::TempoSettings;
using bounce::plugin::test::keys_balanced_and_silent;
using bounce::plugin::test::make_bowl;
using bounce::plugin::test::same_bits;

namespace {

// Parameters as the processor gives them (set between blocks, on the test's one thread).
struct Params final : RtParamSource {
  double gravity = 11.0;
  bool run = false;
  int balls = 1;
  bool follow = true;
  NoteShape notes{};
  TempoSettings tempo{};
  RtParamValues read() const noexcept override {
    RtParamValues v;
    v.gravity = gravity;
    v.run = run;
    v.ball_count = balls;
    v.follow_host = follow;
    v.notes = notes;
    v.tempo = tempo;
    return v;
  }
};

// A host whose song position is exact: ppq = base + (sample − base sample) × bpm / (60 sr).
struct Host {
  double sr = 48000.0;
  double bpm = 120.0;
  bool playing = false;
  bool give_position = true;
  bool give_tempo = true;
  double ppq_base = 0.0;
  std::int64_t sample_base = 0;
  std::int64_t sample = 0;

  double per_sample() const { return bpm / (60.0 * sr); }
  double ppq_at(std::int64_t s) const {
    return ppq_base + static_cast<double>(s - sample_base) * per_sample();
  }
  void set_bpm(double b) {
    ppq_base = ppq_at(sample);
    sample_base = sample;
    bpm = b;
  }
  void locate(double ppq) {
    ppq_base = ppq;
    sample_base = sample;
  }
  HostPosition at() const {
    HostPosition hp;
    hp.has_position = give_position;
    hp.has_tempo = give_tempo;
    hp.playing = playing;
    hp.ppq = ppq_at(sample);
    hp.bpm = bpm;
    hp.has_bar_start = true;
    hp.bar_start_ppq = std::floor(hp.ppq / 4.0) * 4.0;
    return hp;
  }
};

struct AbsEmit {
  MidiEmit e;
  std::int64_t sample = 0; // from the run's first block
  double ppq = 0.0;        // the host's position at that sample
};

struct Driver {
  RtEngine& engine;
  Host& host;
  MidiEmitBuffer out;
  std::vector<AbsEmit> emits;
  DisplaySnapshot shown;

  // `samples` samples in blocks of `n` (or the sizes `sizes` cycles through).
  void run(std::int64_t samples, int n, const std::vector<int>& sizes = {}) {
    std::int64_t done = 0;
    std::size_t k = 0;
    while (done < samples) {
      int len = sizes.empty() ? n : sizes[k++ % sizes.size()];
      len = static_cast<int>(std::min<std::int64_t>(len, samples - done));
      const HostPosition hp = host.at();
      engine.process(len, host.sr, out, &hp);
      for (const auto& e : out) {
        const std::int64_t s = host.sample + e.sample_offset;
        emits.push_back({e, s, host.ppq_at(s)});
      }
      if (host.playing) {
        host.sample += len;
      } else {
        host.sample_base += len; // a stopped host keeps its position
        host.sample += len;
      }
      done += len;
    }
    engine.read_display(shown);
  }

  std::vector<AbsEmit> ons() const {
    std::vector<AbsEmit> r;
    for (const auto& x : emits) {
      if (x.e.kind == MidiEmitKind::NoteOn) {
        r.push_back(x);
      }
    }
    return r;
  }
  std::vector<MidiEmit> plain() const {
    std::vector<MidiEmit> r;
    for (const auto& x : emits) {
      r.push_back(x.e);
    }
    return r;
  }
};

bool same_streams(const std::vector<AbsEmit>& a, const std::vector<AbsEmit>& b, std::string* why) {
  if (a.size() != b.size()) {
    *why = "sizes " + std::to_string(a.size()) + " vs " + std::to_string(b.size());
    return false;
  }
  for (std::size_t i = 0; i < a.size(); ++i) {
    const auto& x = a[i].e;
    const auto& y = b[i].e;
    if (a[i].sample != b[i].sample || x.kind != y.kind || x.pitch != y.pitch ||
        x.velocity != y.velocity || x.channel != y.channel || x.ball_id != y.ball_id) {
      *why = "event " + std::to_string(i) + ": sample " + std::to_string(a[i].sample) + " vs " +
             std::to_string(b[i].sample);
      return false;
    }
  }
  return true;
}

// The setup with the default single ball at the centre, or `n` balls on the default line.
LiveSetup setup_with(int n) {
  LiveSetup s = bounce::plugin::make_default_live_setup();
  s.line_count = n;
  bounce::plugin::regenerate_line_balls(s);
  return s;
}

// ---- 10 minutes of a locked drop ------------------------------------------------------

struct LockRun {
  int count = 0;
  int off_grid = 0;          // note-ons not on the sample of their beat
  double worst_samples = 0.0; // |sample − ideal sample|
  double worst_t = 0.0;       // |physics time − ideal physics time|, seconds
};

// The default ball (dropped at the centre) with the lock on: its k-th hit is the end of
// the reference fall, (2k + 1) × fall beats after the host's start (at ppq 0).
// Landings at odd multiples of `fall` beats strictly inside `beats`.
int odd_landings(double beats, double fall) {
  int n = 0;
  while ((2.0 * n + 1.0) * fall < beats - 1e-9) {
    ++n;
  }
  return n;
}

LockRun locked_drop(double sr, double bpm, double fall, double seconds, int block) {
  Params params;
  params.tempo.lock = true;
  params.tempo.fall_beats = fall;
  RtEngine engine(setup_with(1));
  engine.bind_params(&params);
  Host host;
  host.sr = sr;
  host.bpm = bpm;
  host.playing = true;
  Driver d{engine, host};
  d.run(static_cast<std::int64_t>(seconds * sr), block);
  LockRun r;
  const double samples_per_beat = 60.0 * sr / bpm;
  for (const auto& x : d.ons()) {
    const double beats = (2.0 * r.count + 1.0) * fall;
    const double ideal = beats * samples_per_beat;
    const double err = std::abs(static_cast<double>(x.sample) - ideal);
    r.worst_samples = std::max(r.worst_samples, err);
    r.worst_t = std::max(r.worst_t, std::abs(x.e.t - beats * 0.5)); // physics t: half-beats
    if (x.sample != static_cast<std::int64_t>(std::llround(ideal))) {
      ++r.off_grid;
    }
    ++r.count;
  }
  return r;
}

} // namespace

TEST_CASE("B2.6 grid: the first grid line at or after a position, with swing") {
  using bounce::plugin::next_grid_line;
  CHECK(next_grid_line(0.0, 0.25, 50.0) == 0.0);
  CHECK(next_grid_line(0.1, 0.25, 50.0) == 0.25);
  CHECK(next_grid_line(0.25, 0.25, 50.0) == 0.25);
  CHECK(next_grid_line(0.25 + 1e-12, 0.25, 50.0) == 0.25); // rounding never costs a step
  CHECK(next_grid_line(0.26, 0.25, 50.0) == 0.5);
  CHECK(next_grid_line(0.26, 0.25, 60.0) == doctest::Approx(0.3)); // swung off-step
  CHECK(next_grid_line(0.31, 0.25, 60.0) == 0.5);
  CHECK(next_grid_line(0.2, 1.0 / 3.0, 50.0) == doctest::Approx(1.0 / 3.0));
  CHECK(next_grid_line(-0.1, 0.25, 50.0) == 0.0);

  // Delay-only, less than one gap, on a grid line: 20 000 random positions per grid.
  std::mt19937_64 rng(2606);
  std::uniform_real_distribution<double> pos(-8.0, 4000.0);
  std::uniform_real_distribution<double> sw(50.0, 75.0);
  for (int gi = 1; gi < static_cast<int>(bounce::plugin::kGridChoices.size()); ++gi) {
    const double step = bounce::plugin::grid_step_beats(gi);
    for (int i = 0; i < 20000; ++i) {
      const double p = pos(rng);
      const double s = sw(rng);
      const double g = next_grid_line(p, step, s);
      const double gap = 2.0 * step * std::max(s, 100.0 - s) / 100.0;
      REQUIRE(g >= p - bounce::plugin::kGridSlackBeats);
      REQUIRE(g - p < gap + 1e-9);
      const double pair = 2.0 * step;
      const double in_pair = g - std::floor(g / pair + 1e-9) * pair;
      const bool on_line = std::abs(in_pair) < 1e-6 || std::abs(in_pair - pair) < 1e-6 ||
                           std::abs(in_pair - pair * s / 100.0) < 1e-6;
      REQUIRE(on_line);
    }
  }

  // In physics time: never earlier than the hit.
  const BeatClock clock{0.0, 1.3, 2.0}; // started at ppq 1.3, half-beats
  CHECK(bounce::plugin::quantize_time(clock, 0.0, 0.25, 50.0) == doctest::Approx(0.1));
  CHECK(bounce::plugin::quantize_time(clock, 0.1, 0.25, 50.0) >= 0.1);
  CHECK(bounce::plugin::quantize_time(clock, 0.37, 0.0, 50.0) == 0.37); // off
}

TEST_CASE("B2.6 lock: the reference fall and its gravity") {
  using bounce::plugin::tempo_lock_reference;
  // The default setup: ball line at y = 7, the line's floor at y = 0.5 under the centre.
  const auto ref = tempo_lock_reference(setup_with(1));
  REQUIRE(ref.ok());
  CHECK(ref.height == 6.5);
  CHECK(bounce::plugin::lock_gravity(6.5, 2.0) == 13.0);   // 2 beats at 120 BPM: 1 s
  CHECK(bounce::plugin::lock_gravity(6.5, 1.0) == 52.0);   // 1 beat: 0.5 s
  CHECK(bounce::plugin::lock_time_scale(90.0) == 0.75);

  // A ball line that stops short of the centre is extended to it.
  LiveSetup s = setup_with(3);
  s.line_p0 = {1.0, 7.0};
  s.line_p1 = {5.0, 9.0};
  CHECK(tempo_lock_reference(s).height == doctest::Approx(6.0));

  // Under the line at the centre: no fall to measure.
  s = setup_with(1);
  s.line_p0 = {-5.0, 0.2};
  s.line_p1 = {5.0, 0.2};
  CHECK(tempo_lock_reference(s).problem == LockProblem::NoLineBelow);
  // A line that does not reach the centre.
  s = setup_with(1);
  for (auto& seg : s.curve.segments) {
    for (auto& c : seg.control) {
      c.x = 2.0 + std::abs(c.x);
    }
  }
  CHECK(!tempo_lock_reference(s).ok());
}

TEST_CASE("B2.6 Done when: at 120 BPM a locked drop lands on the beat for 10 min, zero drift") {
  for (const double fall : {1.0, 2.0, 0.5}) {
    const LockRun r = locked_drop(48000.0, 120.0, fall, 600.0, 512);
    MESSAGE("120 BPM, 48 kHz, fall " << fall << " beats, 10 min: " << r.count
                                     << " landings, off their beat's sample: " << r.off_grid
                                     << ", worst |sample - beat| " << r.worst_samples
                                     << " samples, worst |t - ideal| " << r.worst_t << " s");
    CHECK(r.count == odd_landings(1200.0, fall));
    CHECK(r.off_grid == 0);
    CHECK(r.worst_t < 1e-9);
  }
  // Other tempos and rates: the same pattern in beats.
  for (const auto& [sr, bpm] : std::vector<std::pair<double, double>>{
           {44100.0, 90.0}, {96000.0, 174.0}, {44100.0, 137.0}, {48000.0, 61.3}}) {
    const LockRun r = locked_drop(sr, bpm, 1.0, 600.0, 480);
    MESSAGE(bpm << " BPM, " << sr << " Hz, fall 1 beat, 10 min: " << r.count
                << " landings, worst |sample - beat| " << r.worst_samples << " samples");
    CHECK(r.count == odd_landings(600.0 * bpm / 60.0, 1.0));
    CHECK(r.worst_samples <= 0.5 + 1e-6);
    CHECK(r.worst_t < 1e-9);
  }
}

TEST_CASE("B2.6 lock: the drop stays on the beat through tempo changes") {
  Params params;
  params.tempo.lock = true;
  params.tempo.fall_beats = 1.0;
  RtEngine engine(setup_with(1));
  engine.bind_params(&params);
  Host host;
  host.playing = true;
  Driver d{engine, host};
  d.run(static_cast<std::int64_t>(16.0 * host.sr), 256); // 8 bars at 120
  host.set_bpm(90.0);
  d.run(static_cast<std::int64_t>(30.0 * host.sr), 256);
  host.set_bpm(151.5);
  d.run(static_cast<std::int64_t>(30.0 * host.sr), 333);
  double worst = 0.0; // samples between a landing and the odd beat it belongs on
  int n = 0;
  for (const auto& x : d.ons()) {
    // The note-on's song position against the odd beat it belongs on, in samples at the
    // tempo of that stretch (32 beats at 120, 45 at 90, then 151.5).
    const double beat = 2.0 * n + 1.0;
    const double bpm = x.ppq <= 32.0 + 1e-9 ? 120.0 : (x.ppq <= 77.0 + 1e-9 ? 90.0 : 151.5);
    worst = std::max(worst, std::abs(x.ppq - beat) * 60.0 * host.sr / bpm);
    ++n;
  }
  MESSAGE(n << " landings over 120 → 90 → 151.5 BPM, worst distance to their beat "
            << worst << " samples");
  CHECK(n == odd_landings(32.0 + 45.0 + 75.75, 1.0)); // beats 1, 3, … 151
  CHECK(worst <= 0.5 + 1e-6);
}

TEST_CASE("B2.6 lock: without a host tempo, the Tempo parameter; unmeasurable: free") {
  // Standalone: no song position, no tempo. Run drives; Tempo 90 BPM.
  Params params;
  params.tempo.lock = true;
  params.tempo.fall_beats = 1.0;
  params.tempo.bpm = 90.0;
  RtEngine engine(setup_with(1));
  engine.bind_params(&params);
  Host host;
  host.give_position = false;
  host.give_tempo = false;
  Driver d{engine, host};
  d.run(4800, 480); // a stopped app
  const std::int64_t start = host.sample;
  params.run = true;
  d.run(static_cast<std::int64_t>(60.0 * host.sr), 480);
  int k = 0;
  for (const auto& x : d.ons()) {
    CHECK(x.sample - start == static_cast<std::int64_t>((2 * k + 1) * 32000)); // 1 beat at 90
    ++k;
  }
  CHECK(k == 45);
  CHECK(d.shown.lock_active);
  CHECK(!d.shown.bpm_from_host);
  CHECK(d.shown.bpm == 90.0);
  CHECK(d.shown.gravity == 52.0);

  // The ball line under the line at the centre: the lock cannot measure its fall, the
  // physics stays free (Gravity), and the display says why.
  LiveSetup low = setup_with(5);
  low.line_p0 = {-5.0, 0.3};
  low.line_p1 = {5.0, 0.3};
  std::vector<AbsEmit> runs[2];
  for (int locked = 0; locked < 2; ++locked) {
    Params p2;
    p2.balls = 5;
    p2.tempo.lock = locked == 1;
    RtEngine e2(low);
    e2.bind_params(&p2);
    Host h2;
    h2.playing = true;
    Driver d2{e2, h2};
    d2.run(static_cast<std::int64_t>(20.0 * h2.sr), 512);
    runs[locked] = d2.emits;
    if (locked == 1) {
      CHECK(d2.shown.lock_on);
      CHECK(!d2.shown.lock_active);
      CHECK(d2.shown.lock_problem == LockProblem::NoLineBelow);
    }
  }
  std::string why;
  CHECK_MESSAGE(same_streams(runs[0], runs[1], &why), why);
}

namespace {

struct GridCase {
  int grid;       // index into kGridChoices
  double swing;   // %
  const char* name;
};

// Every raw hit of a run (the physics alone), per ball.
std::map<int, std::vector<bounce::core::events::CollisionEvent>> raw_hits(const LiveSetup& setup,
                                                                          double seconds) {
  LivePlayback pb;
  pb.reset(setup);
  pb.restart_with(setup.gravity, setup.line_count);
  std::map<int, std::vector<bounce::core::events::CollisionEvent>> by_ball;
  for (const auto& ev : bounce::plugin::test::run_events(pb, seconds, 0.01)) {
    by_ball[ev.ball_id].push_back(ev);
  }
  return by_ball;
}

} // namespace

TEST_CASE("B2.6 Done when: quantized notes are on the grid, never early, at most one gap late") {
  const int n_balls = 15;
  const LiveSetup setup = setup_with(n_balls);
  const double seconds = 60.0;
  const auto raw = raw_hits(setup, seconds);
  for (const GridCase gc : {GridCase{3, 50.0, "1/16"}, GridCase{3, 62.5, "1/16 swing 62.5 %"},
                            GridCase{6, 50.0, "1/8 T"}, GridCase{4, 50.0, "1/32"},
                            GridCase{5, 70.0, "1/4 T swing 70 %"}, GridCase{1, 50.0, "1/4"}}) {
    Params params;
    params.balls = n_balls;
    params.notes.length = LengthMode::NextHit;
    params.tempo.quantize = gc.grid;
    params.tempo.swing = gc.swing;
    RtEngine engine(setup);
    engine.bind_params(&params);
    Host host;
    host.playing = true;
    Driver d{engine, host};
    d.run(static_cast<std::int64_t>(seconds * host.sr), 480);
    host.playing = false; // the host stops: every note ends
    d.run(4800, 480);

    const double step = bounce::plugin::grid_step_beats(gc.grid);
    const double pair_samples = 2.0 * step * 24000.0; // 120 BPM, 48 kHz
    const BeatClock clock{0.0, 0.0, 2.0};               // free physics at 120: 2 beats per s
    int ons = 0;
    int off_grid = 0;
    int unmatched = 0;
    double worst_delay = 0.0; // beats
    std::set<std::tuple<int, std::int64_t>> sounded; // (pitch, sample) of each note-on
    for (const auto& x : d.ons()) {
      ++ons;
      const double in_pair = std::fmod(static_cast<double>(x.sample), pair_samples);
      const double mid = pair_samples * gc.swing / 100.0;
      if (!(std::abs(in_pair) < 0.5 + 1e-6 || std::abs(in_pair - pair_samples) < 0.5 + 1e-6 ||
            std::abs(in_pair - mid) < 0.5 + 1e-6)) {
        ++off_grid;
      }
      sounded.insert({x.e.pitch, x.sample});
      // Its hit: a raw hit of the same ball whose quantized time is the note's, bit for bit.
      bool found = false;
      for (const auto& ev : raw.at(x.e.ball_id)) {
        const double q = bounce::plugin::quantize_time(clock, ev.t, step, gc.swing);
        if (same_bits(q, x.e.t)) {
          found = true;
          worst_delay = std::max(worst_delay, (q - ev.t) * 2.0);
          CHECK(q >= ev.t);
          break;
        }
      }
      unmatched += found ? 0 : 1;
    }
    // Every raw hit sounds: as its own note, or one already on its key at that sample
    // (a twin, D39), or it is merged into its ball's earlier hit on the same grid line.
    int silent_hits = 0;
    int merged = 0;
    int hits = 0;
    for (const auto& [ball, evs] : raw) {
      double prev_q = -1.0;
      for (const auto& ev : evs) {
        const double q = bounce::plugin::quantize_time(clock, ev.t, step, gc.swing);
        if (q > seconds - 1.0) {
          break;
        }
        ++hits;
        if (q == prev_q) {
          ++merged;
          continue;
        }
        prev_q = q;
        const auto s = static_cast<std::int64_t>(std::llround(q * host.sr));
        const int pitch = bounce::plugin::map_pitch(setup.pitch, ev);
        silent_hits += sounded.count({pitch, s}) == 0 ? 1 : 0;
      }
    }
    std::string why;
    const bool balanced = keys_balanced_and_silent(d.plain(), &why);
    MESSAGE(std::string(gc.name) << ": " << ons << " notes from " << hits << " hits ("
                                 << merged << " merged on their ball's grid line); off the grid "
                                 << off_grid << ", without their hit " << unmatched
                                 << ", hits not sounding " << silent_hits << ", worst delay " << worst_delay << " beats (step " << step
                    << ")");
    CHECK(ons > 100);
    CHECK(off_grid == 0);
    CHECK(unmatched == 0);
    CHECK(silent_hits == 0);
    CHECK(worst_delay < 2.0 * step * std::max(gc.swing, 100.0 - gc.swing) / 100.0);
    CHECK_MESSAGE(balanced, why);
  }
}

TEST_CASE("B2.6 determinism: the same MIDI twice and whatever the host's block sizes") {
  const LiveSetup setup = make_bowl(9, 6.0);
  auto once = [&](int block, const std::vector<int>& sizes, double start_ppq) {
    Params params;
    params.balls = 9;
    params.notes.length = LengthMode::AirTime;
    params.tempo.lock = true;
    params.tempo.fall_beats = 2.0;
    params.tempo.quantize = 3; // 1/16
    params.tempo.swing = 58.0;
    RtEngine engine(setup);
    engine.bind_params(&params);
    Host host;
    host.bpm = 97.0;
    host.locate(start_ppq);
    host.playing = true;
    Driver d{engine, host};
    d.run(static_cast<std::int64_t>(90.0 * host.sr), block, sizes);
    return d.emits;
  };
  const auto a = once(512, {}, 0.0);
  const auto b = once(512, {}, 0.0);
  std::string why;
  CHECK_MESSAGE(same_streams(a, b, &why), why);
  for (const auto& sizes : std::vector<std::vector<int>>{{64}, {480}, {17, 512, 333, 1024, 3}}) {
    const auto c = once(sizes.front(), sizes.size() > 1 ? sizes : std::vector<int>{}, 0.0);
    CHECK_MESSAGE(same_streams(a, c, &why), why);
  }
  MESSAGE(a.size() << " MIDI events in 90 s (9 balls, locked at 97 BPM, 1/16 swing 58 %), "
                      "identical twice and over block sizes 64, 480, 512 and {17, 512, 333, "
                      "1024, 3}");

  // A host that starts mid-bar: the notes sit on its grid, not on the start.
  const auto m = once(512, {}, 1.3);
  int off = 0;
  for (const auto& x : m) {
    if (x.e.kind == MidiEmitKind::NoteOn) {
      const double pair_pos = std::fmod(x.ppq, 0.5);
      const double per_sample = 97.0 / (60.0 * 48000.0);
      const bool on_line = std::abs(pair_pos) < per_sample || std::abs(pair_pos - 0.5) < per_sample ||
                           std::abs(pair_pos - 0.29) < per_sample;
      off += on_line ? 0 : 1;
    }
  }
  CHECK(off == 0);
}

TEST_CASE("B2.6 no stuck notes: quantize and lock through stops, restarts and switches") {
  const LiveSetup setup = setup_with(24);
  for (const auto mode : {LengthMode::Fixed, LengthMode::NextHit, LengthMode::AirTime}) {
    Params params;
    params.balls = 24;
    params.notes.length = mode;
    params.notes.length_ms = 900.0;
    params.tempo.quantize = 1; // 1/4: long waits
    params.tempo.swing = 75.0;
    RtEngine engine(setup);
    engine.bind_params(&params);
    Host host;
    host.playing = true;
    Driver d{engine, host};
    d.run(static_cast<std::int64_t>(7.3 * host.sr), 512);
    host.playing = false; // stop with notes waiting and sounding
    d.run(9600, 512);
    host.playing = true; // start again elsewhere
    host.locate(13.37);
    params.tempo.lock = true;
    d.run(static_cast<std::int64_t>(5.1 * host.sr), 256);
    host.locate(40.0); // a jump: restart
    d.run(static_cast<std::int64_t>(3.0 * host.sr), 256);
    params.tempo.quantize = 0; // quantize off while notes wait
    d.run(static_cast<std::int64_t>(2.0 * host.sr), 256);
    host.set_bpm(200.0);
    params.tempo.quantize = 7;
    d.run(static_cast<std::int64_t>(4.0 * host.sr), 128);
    host.playing = false;
    d.run(9600, 512);
    std::string why;
    CHECK_MESSAGE(keys_balanced_and_silent(d.plain(), &why), why);
    int ons = 0;
    for (const auto& x : d.emits) {
      ons += x.e.kind == MidiEmitKind::NoteOn ? 1 : 0;
    }
    CHECK(ons > 50);
  }
}

TEST_CASE("B2.6 setup: tempo settings saved (version 6) and read back; older setups load off") {
  LiveSetup s = setup_with(3);
  s.tempo.lock = true;
  s.tempo.fall_beats = 0.5;
  s.tempo.bpm = 133.25;
  s.tempo.quantize = 6;
  s.tempo.swing = 61.5;
  const std::string json = bounce::plugin::setup_to_json(s);
  // Written with the current version (6 at B2.6, 7 since B5.7's view block).
  const std::string version =
      "\"version\": " + std::to_string(bounce::plugin::kSetupSchemaVersion);
  CHECK(json.find(version) != std::string::npos);
  LiveSetup back;
  SetupLoadReport report;
  REQUIRE(bounce::plugin::parse_setup_json(json, back, report));
  CHECK(report.notes.empty());
  CHECK(back.tempo == s.tempo);

  // A version-5 state (B2.3) has no tempo block: lock and quantize off.
  std::string v5 = json;
  v5.replace(v5.find(version), version.size(), "\"version\": 5");
  const auto at = v5.find("  \"tempo\"");
  v5.erase(at, v5.find('\n', at) - at + 1);
  REQUIRE(bounce::plugin::parse_setup_json(v5, back, report));
  CHECK(back.tempo == TempoSettings{});

  // Unusable fields fall back one by one, each with a note.
  std::string bad = json;
  bad.replace(bad.find("\"fall_beats\": 0.5"), 17, "\"fall_beats\": 3");
  bad.replace(bad.find("\"quantize\": \"1/8t\""), 18, "\"quantize\": \"1/5\"");
  REQUIRE(bounce::plugin::parse_setup_json(bad, back, report));
  CHECK(report.notes.size() == 2);
  CHECK(back.tempo.fall_beats == TempoSettings{}.fall_beats);
  CHECK(back.tempo.quantize == 0);
  CHECK(back.tempo.bpm == 133.25);
}

TEST_CASE("A half-cycle shift puts level drops in opposition at the first sample and across tempo changes") {
  auto s = setup_with(2);
  for (auto& piece : s.curve.segments) {
    for (auto& p : piece.control) p.y = 0.5;
  }
  Params params;
  params.balls = 2;
  params.tempo.lock = true;
  params.tempo.fall_beats = 2.0;
  params.tempo.quantize = 2;
  for (double shift : {-2.0, 2.0}) {
    s.balls[1].motion.shift_beats = shift;
    auto engine = std::make_unique<RtEngine>(s);
    engine->bind_params(&params);
    Host host;
    host.playing = true;
    host.bpm = 90;
    Driver run{*engine, host};
    run.run(32000, 127);
    CHECK(run.shown.poses[0].pos.y == doctest::Approx(run.shown.poses[1].pos.y));
    CHECK(run.shown.motion[0].vy == doctest::Approx(-run.shown.motion[1].vy));
    run.run(32000, 512);
    CHECK(run.shown.poses[0].pos.y == doctest::Approx(0.5));
    CHECK(run.shown.poses[1].pos.y == doctest::Approx(7));
    host.set_bpm(120);
    run.run(192000, 32, {17, 512, 101});
    const auto ons = run.ons();
    REQUIRE(ons.size() == 5);
    for (int i = 0; i < 5; ++i) {
      CHECK(ons[i].e.ball_id == 1 - i % 2);
      CHECK(ons[i].ppq == doctest::Approx(2.0 * i));
    }
    host.locate(0);
    run.run(64, 64);
    REQUIRE(run.ons().size() == 6);
    CHECK(run.ons().back().e.ball_id == 1);
    CHECK(run.ons().back().ppq == doctest::Approx(0.0));
  }
}

TEST_CASE("Free shifts use host beats and per-ball gravity, with no change to the other ball") {
  auto s = setup_with(2);
  s.balls[1].motion.gravity = 13;
  s.balls[1].init.vx = -0.5; // a non-periodic trajectory
  Params params;
  params.balls = 2;
  params.tempo.bpm = 150;
  std::vector<AbsEmit> original;
  for (double shift : {0.0, 0.25, -0.25}) {
    s.balls[1].motion.shift_beats = shift;
    auto engine = std::make_unique<RtEngine>(s);
    engine->bind_params(&params);
    Host host;
    host.playing = true;
    host.bpm = 60;
    Driver run{*engine, host};
    run.run(4800, 64);
    CHECK(run.shown.motion[1].gravity == 13.0);
    CHECK(run.shown.motion[0].gravity == params.gravity);
    CHECK(run.shown.poses[1].pos.x == doctest::Approx(5.0 - 0.5 * std::max(0.0, 0.1 - shift)));
    run.run(144000, 128);
    const auto ons = run.ons();
    if (shift == 0) original = ons;
    for (int ball : {0, 1}) {
      const auto match = [=](const auto& hit) { return hit.e.ball_id == ball; };
      const auto a = std::find_if(original.begin(), original.end(), match);
      const auto b = std::find_if(ons.begin(), ons.end(), match);
      REQUIRE(a != original.end());
      REQUIRE(b != ons.end());
      CHECK(b->sample - a->sample == (ball == 1 ? shift * 48000 : 0));
    }
  }
}
