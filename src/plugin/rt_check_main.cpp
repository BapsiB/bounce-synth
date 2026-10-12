// SPDX-License-Identifier: GPL-3.0-only
// B1.1: BounceAudioProcessor::processBlock itself under the real-time trap, driven the
// way JUCE's VST3 and AU wrappers drive it (MIDI buffer reserved before playback, no
// audio channels), while another thread works the editor's side of the processor.
#include "PluginProcessor.hpp"
#include "rt_trap.h"

#include <juce_events/juce_events.h>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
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
                      restored.setupSerial() == 1;
    std::printf("rt_check: state balls=%d bytes=%zu version=%d 60 s note_on=%ld/%ld "
                "hash=%llx/%llx state_again=%s %s\n",
                balls, state.getSize(), report.version, a.note_on, b.note_on,
                static_cast<unsigned long long>(a.hash), static_cast<unsigned long long>(b.hash),
                state == again ? "same" : "DIFFERENT", same ? "SAME" : "DIFFER");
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
      case 0: proc.setSetup(bowl_setup(setup, 1 + (i * 7) % 100)); break;
      case 1: proc.play(); break;
      case 2: proc.setGravity(5.0 + static_cast<double>(i % 20)); break;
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

  const bool ok = state_ok && run_hits == 0 && editor_hits == 0 && note_on > 0 && calls.load() > 10 &&
                  proc.midiEventsDropped() == 0;
  std::printf("rt_check: %s\n", ok ? "OK" : "FAIL");
  return ok ? 0 : 1;
}
