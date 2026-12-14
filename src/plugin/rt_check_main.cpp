// SPDX-License-Identifier: GPL-3.0-only
// B1.1: BounceAudioProcessor::processBlock itself under the real-time trap, driven the
// way JUCE's VST3 and AU wrappers drive it (MIDI buffer reserved before playback, no
// audio channels), while another thread works the editor's side of the processor.
#include "PluginProcessor.hpp"
#include "rt_trap.h"
#include "single_balls.hpp"

#include <juce_events/juce_events.h>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cmath>
#include <cstdio>
#include <vector>
#include <thread>

namespace {

bounce::plugin::LiveSetup bowl_setup(const bounce::plugin::LiveSetup& base, int balls) {
  auto setup = base;
  setup.curve.segments[0].control[0] = {-6.0, 9.0};
  setup.curve.segments[1].control[2] = {6.0, 9.0};
  setup.line_count = balls;
  bounce::plugin::regenerate_line_balls(setup);
  return setup;
}

// B7.9: `k` of the line's balls taken off it and thrown, each its own way.
bounce::plugin::LiveSetup with_singles(bounce::plugin::LiveSetup setup, int k) {
  for (int j = 0; j < k && setup.line_count > 1; ++j) {
    int ball = -1;
    bounce::plugin::take_off_line(setup, 0, {-4.0 + 2.0 * j, 6.0 + 0.5 * j}, ball);
    bounce::plugin::throw_single(setup, ball, {1.5 - 0.75 * j, 0.25 * j});
  }
  return setup;
}

void print_hits(const char* what) {
  std::printf("rt_check: %s alloc=%ld lock=%ld io=%ld", what, bounce_rt_trap_alloc_hits(),
              bounce_rt_trap_lock_hits(), bounce_rt_trap_io_hits());
  for (int i = 0; i < 16; ++i) {
    if (const char* name = bounce_rt_trap_caught(i)) {
      std::printf("%s%s", i == 0 ? " caught=" : ",", name);
    }
  }
  std::printf("\n");
}

// B1.2: MIDI of `seconds` of processBlock from t = 0, hashed (bytes and sample positions).
struct MidiRun {
  long note_on = 0;
  long note_off = 0;
  std::uint64_t hash = 1469598103934665603ull;
};

MidiRun run_midi(bounce::plugin::BounceAudioProcessor& proc, double sr, int block,
                 double seconds) {
  juce::AudioBuffer<float> buffer(0, block);
  juce::MidiBuffer midi;
  midi.ensureSize(2048);
  MidiRun r;
  const long blocks = static_cast<long>(seconds * sr / block);
  for (long b = 0; b < blocks; ++b) {
    proc.processBlock(buffer, midi);
    for (const auto meta : midi) {
      const auto* d = meta.data;
      ((d[0] & 0xF0) == 0x90 && d[2] > 0) ? ++r.note_on : ++r.note_off;
      for (int k = 0; k < meta.numBytes; ++k) {
        r.hash = (r.hash ^ d[k]) * 1099511628211ull;
      }
      r.hash = (r.hash ^ static_cast<std::uint64_t>(b * block + meta.samplePosition)) *
               1099511628211ull;
    }
  }
  return r;
}

// Save → a new instance → restore → Play: the same MIDI over 60 s as the saved one.
bool state_round_trip() {
  constexpr double kSr = 48000.0;
  constexpr int kBlock = 128;
  bool ok = true;
  for (int balls : {1, 10, 100}) {
    juce::MemoryBlock state;
    MidiRun a;
    bounce::plugin::PitchMap pitch{};
    {
      bounce::plugin::BounceAudioProcessor saved;
      saved.setRateAndBufferSizeDetails(kSr, kBlock);
      saved.prepareToPlay(kSr, kBlock);
      auto setup = bowl_setup(saved.getSetup(), balls);
      setup.gravity = 9.0 + 0.1 * balls;
      for (auto& b : setup.balls) {
        b.init.g = setup.gravity;
      }
      saved.setSetup(setup);
      if (balls == 10) {
        // B2.7: the Pitch parameters are saved with the setup and come back as parameters.
        auto set = [&](const char* id, float v) {
          auto* p = saved.parameters().getParameter(id);
          p->setValueNotifyingHost(p->convertTo0to1(v));
        };
        set(bounce::plugin::param_id::kRoot, 55.0f);
        set(bounce::plugin::param_id::kScale, 3.0f); // Dorian
        set(bounce::plugin::param_id::kRange, 3.0f);
        set(bounce::plugin::param_id::kTranspose, -3.0f);
      }
      pitch = saved.pitchMap();
      saved.getStateInformation(state);
      saved.play();
      a = run_midi(saved, kSr, kBlock, 60.0);
    }
    bounce::plugin::BounceAudioProcessor restored;
    restored.setRateAndBufferSizeDetails(kSr, kBlock);
    restored.prepareToPlay(kSr, kBlock);
    restored.setStateInformation(state.getData(), static_cast<int>(state.getSize()));
    const auto report = restored.lastRestoreReport();
    juce::MemoryBlock again;
    restored.getStateInformation(again);
    restored.play();
    const auto b = run_midi(restored, kSr, kBlock, 60.0);
    const bool same = a.note_on == b.note_on && a.note_off == b.note_off && a.hash == b.hash &&
                      state == again && report.error.empty() && report.notes.empty() &&
                      restored.setupSerial() == 1 && restored.pitchMap() == pitch &&
                      (balls != 10 || (pitch.root == 55 && pitch.transpose == -3));
    std::printf("rt_check: state balls=%d bytes=%zu version=%d 60 s note_on=%ld/%ld "
                "hash=%llx/%llx state_again=%s pitch root=%d scale=%d range=%d transpose=%d %s\n",
                balls, state.getSize(), report.version, a.note_on, b.note_on,
                static_cast<unsigned long long>(a.hash), static_cast<unsigned long long>(b.hash),
                state == again ? "same" : "DIFFERENT", restored.pitchMap().root,
                static_cast<int>(restored.pitchMap().scale), restored.pitchMap().range_octaves,
                restored.pitchMap().transpose, same ? "SAME" : "DIFFER");
    ok = ok && same && a.note_on > 0;
  }
  // Not a setup: the current one stays.
  bounce::plugin::BounceAudioProcessor proc;
  const auto before = bounce::plugin::setup_to_json(proc.getSetup());
  const char junk[] = "<VST3 junk>";
  proc.setStateInformation(junk, static_cast<int>(sizeof(junk) - 1));
  proc.setStateInformation(nullptr, 0);
  const bool kept = bounce::plugin::setup_to_json(proc.getSetup()) == before &&
                    proc.setupSerial() == 0 && !proc.lastRestoreReport().error.empty();
  std::printf("rt_check: state junk refused, setup kept: %s (%s)\n", kept ? "yes" : "NO",
              proc.lastRestoreReport().error.c_str());
  return ok && kept;
}

long hits() {
  return bounce_rt_trap_alloc_hits() + bounce_rt_trap_lock_hits() + bounce_rt_trap_io_hits();
}

// B1.3: host automation as JUCE's VST3 and AU wrappers deliver it: parameter values set
// with setValue() on the audio thread, between blocks (the wrappers then notify JUCE's own
// listeners; Bounce registers none and reads the values in processBlock). The trap is
// armed around the setValue calls and processBlock alike.
struct AutomationRun {
  MidiRun midi;
  long hits = 0;
};

AutomationRun automation_run(bool automate) {
  constexpr double kSr = 48000.0;
  constexpr int kBlock = 32;
  constexpr long kBlocks = static_cast<long>(60.0 * kSr / kBlock);
  bounce::plugin::BounceAudioProcessor proc;
  proc.setRateAndBufferSizeDetails(kSr, kBlock);
  proc.prepareToPlay(kSr, kBlock);
  proc.setSetup(bowl_setup(proc.getSetup(), 30));
  auto& params = proc.parameters();
  auto* gravity = params.getParameter(bounce::plugin::param_id::kGravity);
  auto* balls = params.getParameter(bounce::plugin::param_id::kBalls);
  auto* run = params.getParameter(bounce::plugin::param_id::kRun);
  juce::AudioBuffer<float> buffer(0, kBlock);
  juce::MidiBuffer midi;
  midi.ensureSize(2048);
  AutomationRun r;
  bounce_rt_trap_reset();
  bounce_rt_trap_arm();
  for (long b = 0; b < kBlocks; ++b) {
    if (b == 0) {
      run->setValue(1.0f);
    }
    if (automate) {
      if (b % 750 == 0) { // every 0.5 s: gravity 6 … 24
        gravity->setValue(gravity->convertTo0to1(6.0f + 2.0f * static_cast<float>((b / 750) % 10)));
      }
      if (b == 45000) { // 30 s: Balls 50 (waits for the next start), Run off …
        balls->setValue(balls->convertTo0to1(50.0f));
        run->setValue(0.0f);
      }
      if (b == 46500) { // … and on again at 31 s: from t = 0 with 50 balls
        run->setValue(1.0f);
      }
    }
    proc.processBlock(buffer, midi);
    for (const auto meta : midi) {
      const auto* d = meta.data;
      ((d[0] & 0xF0) == 0x90 && d[2] > 0) ? ++r.midi.note_on : ++r.midi.note_off;
      for (int k = 0; k < meta.numBytes; ++k) {
        r.midi.hash = (r.midi.hash ^ d[k]) * 1099511628211ull;
      }
      r.midi.hash = (r.midi.hash ^ static_cast<std::uint64_t>(b * kBlock + meta.samplePosition)) *
                    1099511628211ull;
    }
  }
  bounce_rt_trap_disarm();
  r.hits = hits();
  const auto& shown = proc.pullDisplay();
  std::printf("rt_check: automation %s 60 s alloc=%ld lock=%ld io=%ld note_on=%ld hash=%llx "
              "balls_shown=%d display t=%.3f\n",
              automate ? "on " : "off", bounce_rt_trap_alloc_hits(), bounce_rt_trap_lock_hits(),
              bounce_rt_trap_io_hits(), r.midi.note_on,
              static_cast<unsigned long long>(r.midi.hash), shown.ball_count, shown.play_time);
  return r;
}

// B7.9: single balls on the audio thread. 30 balls, 4 of them single and thrown; Balls
// lowered below the single balls (2: the newest wait out of play), raised (40: back as they
// were, the line holds 36) and lowered again (3), each started afresh with Run off and on.
// The trap is armed throughout.
AutomationRun singles_run() {
  constexpr double kSr = 48000.0;
  constexpr int kBlock = 32;
  constexpr long kPerS = static_cast<long>(kSr / kBlock);
  constexpr long kBlocks = 40 * kPerS;
  bounce::plugin::BounceAudioProcessor proc;
  proc.setRateAndBufferSizeDetails(kSr, kBlock);
  proc.prepareToPlay(kSr, kBlock);
  auto setup = with_singles(bowl_setup(proc.getSetup(), 30), 4);
  setup.balls.front().motion.shift_beats = 0.5;
  setup.balls.back().motion = {-1.25, 8.5};
  proc.setSetup(setup);
  auto& params = proc.parameters();
  auto* balls = params.getParameter(bounce::plugin::param_id::kBalls);
  auto* run = params.getParameter(bounce::plugin::param_id::kRun);
  juce::AudioBuffer<float> buffer(0, kBlock);
  juce::MidiBuffer midi;
  midi.ensureSize(2048);
  AutomationRun r;
  bounce_rt_trap_reset();
  bounce_rt_trap_arm();
  for (long b = 0; b < kBlocks; ++b) {
    const auto at = [&](long sec, float count) {
      if (b == sec * kPerS) {
        balls->setValue(balls->convertTo0to1(count));
        run->setValue(0.0f);
      }
      if (b == sec * kPerS + kPerS / 2) {
        run->setValue(1.0f);
      }
    };
    if (b == 0) {
      run->setValue(1.0f);
    }
    at(10, 2.0f);
    at(20, 40.0f);
    at(30, 3.0f);
    proc.processBlock(buffer, midi);
    for (const auto meta : midi) {
      const auto* d = meta.data;
      ((d[0] & 0xF0) == 0x90 && d[2] > 0) ? ++r.midi.note_on : ++r.midi.note_off;
      for (int k = 0; k < meta.numBytes; ++k) {
        r.midi.hash = (r.midi.hash ^ d[k]) * 1099511628211ull;
      }
      r.midi.hash = (r.midi.hash ^ static_cast<std::uint64_t>(b * kBlock + meta.samplePosition)) *
                    1099511628211ull;
    }
  }
  bounce_rt_trap_disarm();
  r.hits = hits();
  const auto& shown = proc.pullDisplay();
  const auto kept = proc.getSetup();
  std::printf("rt_check: single balls 40 s alloc=%ld lock=%ld io=%ld note_on=%ld hash=%llx "
              "balls_shown=%d; the setup: %zu balls, %d single, %zu out of play\n",
              bounce_rt_trap_alloc_hits(), bounce_rt_trap_lock_hits(), bounce_rt_trap_io_hits(),
              r.midi.note_on, static_cast<unsigned long long>(r.midi.hash), shown.ball_count,
              kept.balls.size(), bounce::plugin::single_count(kept), kept.spare_singles.size());
  return r;
}

bool single_balls_audio() {
  const auto a = singles_run();
  const auto b = singles_run();
  const bool same = a.midi.hash == b.midi.hash && a.midi.note_on == b.midi.note_on;
  std::printf("rt_check: single balls replay %s\n", same ? "SAME" : "DIFFER");
  return same && a.hits == 0 && b.hits == 0 && a.midi.note_on > 0;
}

bool host_automation() {
  const auto a = automation_run(true);
  const auto b = automation_run(true);
  const auto plain = automation_run(false);
  const bool same = a.midi.hash == b.midi.hash && a.midi.note_on == b.midi.note_on;
  const bool heard = a.midi.hash != plain.midi.hash;
  std::printf("rt_check: automation replay %s, differs from no automation: %s\n",
              same ? "SAME" : "DIFFER", heard ? "yes" : "NO");
  return same && heard && a.hits == 0 && b.hits == 0 && plain.hits == 0 && a.midi.note_on > 0;
}

// B1.4: a host's transport as JUCE's wrappers report it (PositionInfo from the playhead,
// read in processBlock): a 4-bar loop on bars 5–8 at 120 BPM, Restart every 2 bars, 60 s
// (7.5 passes) then 1 s stopped, in 448-sample blocks (they do not divide the loop). The
// trap is armed throughout. Returns the hash of the whole run; checks every pass alike.
class FakePlayHead final : public juce::AudioPlayHead {
public:
  PositionInfo info;
  juce::Optional<PositionInfo> getPosition() const override { return info; }
};

struct LoopRun {
  MidiRun midi;
  long hits = 0;
  bool passes_alike = false;
  int passes = 0;
  std::uint64_t restarts = 0;
  long sounding_at_end = 0;
};

// B2.6: `tempo`: the same run with Tempo lock on (Fall 2 beats), Quantize 1/16, Swing 60 %.
LoopRun loop_run(bool tempo) {
  constexpr double kSr = 48000.0;
  constexpr int kBlock = 448;
  constexpr double kBpm = 120.0;
  constexpr double kLoopStart = 16.0;
  constexpr double kLoopEnd = 32.0;
  constexpr std::int64_t kPass = 384000; // 16 quarters
  constexpr std::int64_t kPlay = 60 * 48000;
  constexpr std::int64_t kTotal = kPlay + 48000;
  bounce::plugin::BounceAudioProcessor proc;
  proc.setRateAndBufferSizeDetails(kSr, kBlock);
  proc.prepareToPlay(kSr, kBlock);
  proc.setSetup(bowl_setup(proc.getSetup(), 40));
  auto* restart = proc.parameters().getParameter(bounce::plugin::param_id::kRestartBars);
  restart->setValueNotifyingHost(restart->convertTo0to1(2.0f)); // index 2: "2 bars"
  if (tempo) {
    auto& ps = proc.parameters();
    ps.getParameter(bounce::plugin::param_id::kTempoLock)->setValueNotifyingHost(1.0f);
    auto* quantize = ps.getParameter(bounce::plugin::param_id::kQuantize);
    quantize->setValueNotifyingHost(quantize->convertTo0to1(3.0f)); // index 3: "1/16"
    auto* swing = ps.getParameter(bounce::plugin::param_id::kSwing);
    swing->setValueNotifyingHost(swing->convertTo0to1(60.0f));
  }
  FakePlayHead head;
  proc.setPlayHead(&head);
  juce::AudioBuffer<float> buffer(0, kBlock);
  juce::MidiBuffer midi;
  midi.ensureSize(2048);

  struct Ev {
    std::int64_t at;
    std::uint8_t b0, b1, b2;
  };
  std::vector<Ev> events;
  events.reserve(40000);
  LoopRun r;
  double ppq = kLoopStart;
  std::int64_t sample = 0;
  bounce_rt_trap_reset();
  bounce_rt_trap_arm();
  while (sample < kTotal) {
    const bool playing = sample < kPlay;
    auto& info = head.info;
    info.setIsPlaying(playing);
    info.setPpqPosition(ppq);
    info.setBpm(kBpm);
    info.setTimeSignature(juce::AudioPlayHead::TimeSignature{4, 4});
    info.setPpqPositionOfLastBarStart(std::floor(ppq / 4.0) * 4.0);
    info.setIsLooping(true);
    info.setLoopPoints(juce::AudioPlayHead::LoopPoints{kLoopStart, kLoopEnd});
    info.setTimeInSamples(sample);
    proc.processBlock(buffer, midi);
    for (const auto meta : midi) {
      const auto* d = meta.data;
      ((d[0] & 0xF0) == 0x90 && d[2] > 0) ? ++r.midi.note_on : ++r.midi.note_off;
      for (int k = 0; k < meta.numBytes; ++k) {
        r.midi.hash = (r.midi.hash ^ d[k]) * 1099511628211ull;
      }
      const auto at = sample + meta.samplePosition;
      r.midi.hash = (r.midi.hash ^ static_cast<std::uint64_t>(at)) * 1099511628211ull;
      if (events.size() < events.capacity()) {
        events.push_back({at, d[0], d[1], d[2]});
      }
    }
    if (playing) {
      ppq += kBlock * kBpm / (60.0 * kSr);
      if (ppq >= kLoopEnd - 1e-9) { // the host wraps inside the block
        ppq = kLoopStart + (ppq - kLoopEnd);
      }
    }
    sample += kBlock;
  }
  bounce_rt_trap_disarm();
  r.hits = hits();

  // Every whole pass alike, relative to its start (the note-offs a wrap sends at the pass's
  // first sample left out: the first pass has none).
  auto pass_hash = [&](std::int64_t from) {
    std::uint64_t h = 1469598103934665603ull;
    for (const auto& e : events) {
      if (e.at < from || e.at >= from + kPass || (e.at == from && (e.b0 & 0xF0) != 0x90)) {
        continue;
      }
      for (const auto byte : {e.b0, e.b1, e.b2}) {
        h = (h ^ byte) * 1099511628211ull;
      }
      h = (h ^ static_cast<std::uint64_t>(e.at - from)) * 1099511628211ull;
    }
    return h;
  };
  const auto first = pass_hash(0);
  r.passes_alike = true;
  for (std::int64_t from = kPass; from + kPass <= kPlay; from += kPass) {
    r.passes_alike = r.passes_alike && pass_hash(from) == first;
    ++r.passes;
  }
  r.sounding_at_end = r.midi.note_on - r.midi.note_off;
  r.restarts = proc.pullDisplay().restarts;
  std::printf("rt_check: host loop bars 5-8, restart 2 bars, %s60 s + stop alloc=%ld lock=%ld "
              "io=%ld note_on=%ld note_off=%ld hash=%llx restarts=%llu passes_alike=%s (%d)\n",
              tempo ? "tempo lock + 1/16 swing 60 %, " : "", bounce_rt_trap_alloc_hits(), bounce_rt_trap_lock_hits(), bounce_rt_trap_io_hits(),
              r.midi.note_on, r.midi.note_off, static_cast<unsigned long long>(r.midi.hash),
              static_cast<unsigned long long>(r.restarts), r.passes_alike ? "yes" : "NO",
              r.passes + 1);
  proc.setPlayHead(nullptr);
  return r;
}

bool host_transport(bool tempo) {
  const auto a = loop_run(tempo);
  const auto b = loop_run(tempo);
  const bool same = a.midi.hash == b.midi.hash && a.midi.note_on == b.midi.note_on;
  std::printf("rt_check: host loop replay %s%s\n", tempo ? "(tempo) " : "",
              same ? "SAME" : "DIFFER");
  // The start, then a restart on every 2-bar line (192000 samples) the host played through:
  // it plays every block that starts before 60 s, so up to sample 6429 × 448 = 2880192,
  // and the line at exactly 60 s falls inside the last playing block: 16 in all.
  const std::uint64_t played = (60 * 48000 + 447) / 448 * 448;
  const std::uint64_t expected = (played - 1) / 192000 + 1;
  return same && a.hits == 0 && b.hits == 0 && a.passes_alike && a.passes >= 6 &&
         a.sounding_at_end == 0 && a.restarts == expected && a.midi.note_on > 0;
}

} // namespace

int main() {
  if (!bounce_rt_trap_available()) {
    std::printf("rt_check: trap unavailable on this platform; skipped\n");
    return 0;
  }
  juce::ScopedJuceInitialiser_GUI juce_init;

  // Positive control: the trap must see JUCE allocate and lock in this process.
  {
    juce::CriticalSection cs;
    bounce_rt_trap_reset();
    bounce_rt_trap_arm();
    {
      juce::MemoryBlock block(64, true);
      const juce::ScopedLock sl(cs);
    }
    bounce_rt_trap_disarm();
    print_hits("control (expect alloc>=1 lock>=1)");
    if (bounce_rt_trap_alloc_hits() < 1 || bounce_rt_trap_lock_hits() < 1) {
      std::printf("rt_check: FAIL trap did not fire on a deliberate allocation and lock\n");
      return 2;
    }
  }

  const bool state_ok = state_round_trip();
  const bool automation_ok = host_automation();
  const bool singles_ok = single_balls_audio(); // B7.9
  const bool transport_ok = host_transport(false);
  const bool tempo_ok = host_transport(true); // B2.6

  constexpr double kSr = 48000.0;
  constexpr int kBlock = 32;
  constexpr long kBlocks = 900000; // 10 min
  bounce::plugin::BounceAudioProcessor proc;
  proc.setRateAndBufferSizeDetails(kSr, kBlock);
  proc.prepareToPlay(kSr, kBlock);
  const auto setup = bowl_setup(proc.getSetup(), 100);
  proc.setSetup(setup);
  proc.play();

  juce::AudioBuffer<float> buffer(0, kBlock); // MIDI effect: no audio channels
  juce::MidiBuffer midi;
  midi.ensureSize(2048); // as JUCE's VST3 and AU wrappers do before playback

  // 1. Ten minutes of processBlock, trap armed throughout.
  long note_on = 0;
  long note_off = 0;
  std::uint64_t hash = 1469598103934665603ull;
  bounce_rt_trap_reset();
  bounce_rt_trap_arm();
  for (long b = 0; b < kBlocks; ++b) {
    proc.processBlock(buffer, midi);
    for (const auto meta : midi) {
      const auto* d = meta.data;
      const bool on = (d[0] & 0xF0) == 0x90 && d[2] > 0;
      on ? ++note_on : ++note_off;
      for (int k = 0; k < meta.numBytes; ++k) {
        hash = (hash ^ d[k]) * 1099511628211ull;
      }
      const auto at = static_cast<std::uint64_t>(b * kBlock + meta.samplePosition);
      hash = (hash ^ at) * 1099511628211ull;
    }
  }
  bounce_rt_trap_disarm();
  const long run_hits = hits();
  print_hits("processBlock 100 balls x 600 s, 32-sample blocks");
  const auto& shown = proc.pullDisplay();
  std::printf("rt_check: note_on=%ld note_off=%ld hash=%llx display t=%.3f collisions=%d "
              "midi_dropped=%llu\n",
              note_on, note_off, static_cast<unsigned long long>(hash), shown.play_time,
              shown.collision_count,
              static_cast<unsigned long long>(proc.midiEventsDropped()));

  // 2. The editor's side of the processor from another thread, while processBlock runs.
  std::atomic<bool> stop{false};
  std::atomic<int> calls{0};
  std::thread editor([&] {
    int i = 0;
    juce::MemoryBlock state;
    while (!stop.load()) {
      switch (i % 6) {
      case 5:
        if (state.getSize() > 0) {
          proc.setStateInformation(state.getData(), static_cast<int>(state.getSize()));
        }
        break;
      case 0: // B7.9: every other one with single balls, thrown
        proc.setSetup(with_singles(bowl_setup(setup, 1 + (i * 7) % 100), (i / 6) % 2 * 3));
        break;
      case 1: proc.play(); break;
      case 2:
        proc.setGravity(5.0 + static_cast<double>(i % 20));
        proc.setBallCount(1 + (i * 13) % 100);
        break;
      case 3: proc.pause(); break;
      default: proc.resetPlay(); break;
      }
      proc.pullDisplay();
      proc.getStateInformation(state);
      calls.fetch_add(1);
      ++i;
      std::this_thread::sleep_for(std::chrono::microseconds(300));
    }
  });
  long blocks2 = 0;
  const auto t_end = std::chrono::steady_clock::now() + std::chrono::seconds(2);
  bounce_rt_trap_reset();
  bounce_rt_trap_arm();
  while (std::chrono::steady_clock::now() < t_end) {
    for (int k = 0; k < 64; ++k) {
      proc.processBlock(buffer, midi);
    }
    blocks2 += 64;
  }
  bounce_rt_trap_disarm();
  const long editor_hits = hits();
  stop.store(true);
  editor.join();
  print_hits("processBlock while the editor side works");
  std::printf("rt_check: editor_calls=%d blocks=%ld\n", calls.load(), blocks2);

  const bool ok = state_ok && automation_ok && singles_ok && transport_ok && tempo_ok && run_hits == 0 && editor_hits == 0 && note_on > 0 && calls.load() > 10 &&
                  proc.midiEventsDropped() == 0;
  std::printf("rt_check: %s\n", ok ? "OK" : "FAIL");
  return ok ? 0 : 1;
}
