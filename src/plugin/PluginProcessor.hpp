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

// B1.3: host parameters. IDs are part of saved host projects and automation: never rename.
namespace param_id {
inline constexpr const char* kGravity = "gravity";
inline constexpr const char* kBalls = "balls";
inline constexpr const char* kRun = "run";
inline constexpr const char* kFollowHost = "follow_host"; // B1.4
inline constexpr const char* kRestartBars = "restart_bars"; // B1.4
} // namespace param_id
inline constexpr float kGravityMin = 1.0f;
inline constexpr float kGravityMax = 30.0f;
inline constexpr float kGravityStep = 0.01f;
inline constexpr float kGravityDefault = 11.0f;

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

  // --- Host parameters (B1.3) ---
  // Gravity, Balls and Run. Gravity and Balls are the setup's gravity and line count (the
  // saved state keeps them there); Run is the transport and is not saved. The audio thread
  // reads them at every block (RtEngine::bind_params).
  juce::AudioProcessorValueTreeState& parameters() { return params_; }

  // --- Editor API (message thread) ---
  // The setup, with Gravity and Balls as the parameters hold them now.
  LiveSetup getSetup() const;
  // Sets Gravity and Balls from the setup. Applies at once while stopped; while running,
  // kept for the next start.
  void setSetup(const LiveSetup& setup);
  // B1.4: Follow host and Restart every (saved with the setup). With Follow host on and a
  // host that reports a song position, the host's transport drives and Run is not used.
  bool followHost() const { return follow_param_->get(); }
  int restartBars() const { return restart_bars_from_index(restart_param_->getIndex()); }
  // True when the host's transport drives Bounce (from the audio thread's latest
  // picture; the Standalone app never has a host transport).
  bool hostInCharge() const { return display_.host_in_charge; }
  // Run on: from t = 0 with the current setup, Gravity and Balls.
  void play();
  // Run off: stops where it is (the next Play starts again from t = 0).
  void pause();
  // Run off, back to t = 0.
  void resetPlay();
  // Whether the balls run: the host's transport when it is in charge (B1.4), else the Run
  // parameter (the audio thread follows within a block). Message thread.
  bool isPlaying() const {
    return display_.host_in_charge ? display_.host_playing : run_param_->get();
  }
  double gravity() const { return static_cast<double>(gravity_param_->get()); }
  int ballCount() const { return balls_param_->get(); }
  // Sets the Gravity parameter: while running, each ball takes it at its next contact.
  void setGravity(double g);
  void setBallCount(int n);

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
  // Reads the parameters' atomics: what the audio thread sees of them.
  class ParamSource final : public RtParamSource {
  public:
    ParamSource(const juce::AudioParameterFloat& g, const juce::AudioParameterInt& n,
                const juce::AudioParameterBool& run, const juce::AudioParameterBool& follow,
                const juce::AudioParameterChoice& restart)
        : gravity_(g), balls_(n), run_(run), follow_(follow), restart_(restart) {}
    RtParamValues read() const noexcept override;

  private:
    const juce::AudioParameterFloat& gravity_;
    const juce::AudioParameterInt& balls_;
    const juce::AudioParameterBool& run_;
    const juce::AudioParameterBool& follow_;
    const juce::AudioParameterChoice& restart_;
  };
  // B1.4: the host's transport as JUCE's playhead gives it, for one block. Audio thread.
  HostPosition readHostPosition() const noexcept;

  static juce::AudioProcessorValueTreeState::ParameterLayout createParameterLayout();
  // setup_ takes Gravity and Balls from the parameters (balls placed afresh on the line
  // when the count differs). Caller holds setup_mutex_.
  void syncSetupFromParamsLocked();
  // The parameters take the setup's gravity (clamped to the range) and line count. Not
  // under setup_mutex_: the host may be called back. Returns false if gravity was clamped.
  bool pushSetupToParams(double gravity, int line_count);
  void pushTransportToParams(bool follow_host, int restart_bars);
  static void setParam(juce::RangedAudioParameter& p, float value);

  juce::AudioProcessorValueTreeState params_;
  juce::AudioParameterFloat* gravity_param_ = nullptr;
  juce::AudioParameterInt* balls_param_ = nullptr;
  juce::AudioParameterBool* run_param_ = nullptr;
  juce::AudioParameterBool* follow_param_ = nullptr;
  juce::AudioParameterChoice* restart_param_ = nullptr;
  std::unique_ptr<ParamSource> param_source_;

  // Message-side copy of the setup (editor and host state). The audio thread never
  // reads it, so this mutex is never taken in processBlock.
  mutable std::mutex setup_mutex_;
  LiveSetup setup_;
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
