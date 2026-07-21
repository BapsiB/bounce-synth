// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include "collision_midi.hpp"
#include "live_playback.hpp"

#include <juce_audio_processors/juce_audio_processors.h>

#include <atomic>
#include <mutex>
#include <vector>

namespace bounce::plugin {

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
  void setSetup(const LiveSetup& setup);
  void play();
  void pause();
  void resetPlay();
  bool isPlaying() const { return playing_.load(); }
  double playTime() const { return play_time_.load(); }
  int collisionCount() const { return collision_count_.load(); }
  LiveBallPose ballPose(int index) const;
  int ballCount() const;
  double gravity() const;
  void setGravity(double g);

  // UI paint sync only — does NOT advance physics (processBlock owns advance/MIDI).
  void syncEditorDisplay();

private:
  mutable std::mutex mutex_;
  LiveSetup setup_;
  LivePlayback playback_;
  std::atomic<bool> playing_{false};
  std::atomic<double> play_time_{0.0};
  std::atomic<int> collision_count_{0};
  double sample_rate_ = 44100.0;

  std::vector<PendingNoteOff> pending_offs_;
  std::vector<ActiveBallNote> active_notes_;
  std::vector<MidiEmit> emit_scratch_;

  JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(BounceAudioProcessor)
};

} // namespace bounce::plugin
