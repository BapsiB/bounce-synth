// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include "collision_midi.hpp"
#include "live_playback.hpp"
#include "rt_engine.hpp"

#include <juce_audio_processors/juce_audio_processors.h>

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>

namespace bounce::plugin {

// Threading (B1.1): processBlock only calls RtEngine::process(), which never allocates,
// locks or blocks. Everything else here runs on the message thread (or the host's state
// thread) and talks to the audio thread through RtEngine's lock-free hand-over.
class BounceAudioProcessor : public juce::AudioProcessor {
public:
  BounceAudioProcessor();
  ~BounceAudioProcessor() override = default;

  void prepareToPlay(double sampleRate, int samplesPerBlock) override;
  void releaseResources() override {}
  bool isBusesLayoutSupported(const BusesLayout& layouts) const override;
  void processBlock(juce::AudioBuffer<float>&, juce::MidiBuffer&) override;

  juce::AudioProcessorEditor* createEditor() override;
  bool hasEditor() const override { return true; }

  const juce::String getName() const override { return "Bounce"; }
  bool acceptsMidi() const override { return false; }
  bool producesMidi() const override { return true; }
  bool isMidiEffect() const override { return true; }
  double getTailLengthSeconds() const override { return kNoteGateSeconds; }

  int getNumPrograms() override { return 1; }
  int getCurrentProgram() override { return 0; }
  void setCurrentProgram(int) override {}
  const juce::String getProgramName(int) override { return {}; }
  void changeProgramName(int, const juce::String&) override {}

  void getStateInformation(juce::MemoryBlock& destData) override;
  void setStateInformation(const void* data, int sizeInBytes) override;

  // --- Editor API (message thread) ---
  LiveSetup getSetup() const;
  // Applies at once while stopped; while running, kept for the next Play.
  void setSetup(const LiveSetup& setup);
  void play();
  void pause();
  void resetPlay();
  // Transport as last requested from the editor (the audio thread follows within a block).
  bool isPlaying() const { return transport_running_.load(); }
  double gravity() const;
  void setGravity(double g);

  // Latest picture from the audio thread (poses, time, collision count); also frees
  // programs the audio thread has retired. Call from the editor's timer.
  const DisplaySnapshot& pullDisplay();
  const DisplaySnapshot& display() const { return display_; }
  // True when the display shows the program the latest command asked for.
  bool displayIsCurrent() const { return display_.serial == rt_->last_serial(); }
  // Bumped when the host restores a state, so an open editor reloads its copy.
  std::uint64_t setupSerial() const { return setup_serial_.load(); }
  // What the last setStateInformation found (version, refusal, fields defaulted).
  SetupLoadReport lastRestoreReport() const;
  // MIDI events left out because a block had more than the host's buffer holds.
  std::uint64_t midiEventsDropped() const { return midi_events_dropped_.load(); }

private:
  // Message-side copy of the setup (editor and host state). The audio thread never
  // reads it, so this mutex is never taken in processBlock.
  mutable std::mutex setup_mutex_;
  LiveSetup setup_;
  std::atomic<bool> transport_running_{false};
  std::atomic<std::uint64_t> midi_events_dropped_{0};
  std::atomic<std::uint64_t> setup_serial_{0};
  SetupLoadReport last_restore_; // guarded by setup_mutex_
  static_assert(std::atomic<std::uint64_t>::is_always_lock_free);
  double sample_rate_ = 44100.0;

  std::unique_ptr<RtEngine> rt_;
  MidiEmitBuffer emit_buffer_; // audio thread only
  DisplaySnapshot display_;    // message thread only

  JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(BounceAudioProcessor)
};

} // namespace bounce::plugin
