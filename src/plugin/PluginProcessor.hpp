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
inline constexpr const char* kNoteLength = "note_length";       // B2.3
inline constexpr const char* kLengthMs = "length_ms";           // B2.3
inline constexpr const char* kAirPercent = "air_percent";       // B2.3
inline constexpr const char* kVelocityMin = "velocity_min";     // B2.3
inline constexpr const char* kVelocityMax = "velocity_max";     // B2.3
inline constexpr const char* kVelocityCurve = "velocity_curve"; // B2.3
inline constexpr const char* kTempoLock = "tempo_lock";         // B2.6
inline constexpr const char* kFall = "fall_beats";              // B2.6
inline constexpr const char* kTempo = "tempo_bpm";              // B2.6
inline constexpr const char* kQuantize = "quantize";            // B2.6
inline constexpr const char* kSwing = "swing";                  // B2.6
inline constexpr const char* kPitchSource = "pitch_source";     // B2.7
inline constexpr const char* kRoot = "root";                    // B2.7
inline constexpr const char* kScale = "scale";                  // B2.7
inline constexpr const char* kRange = "range_octaves";          // B2.7
inline constexpr const char* kTranspose = "transpose";          // B2.7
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
  double getTailLengthSeconds() const override { return 0.0; } // no audio (decision 27)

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
  // B1.8 (tools): how many setups setSetup has handed to the audio side so far.
  std::uint64_t setupStageCount() const { return setup_stages_.load(std::memory_order_relaxed); }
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
  // B5.4: the hits since the last call (up to `max`, oldest first), for the dust and the
  // struck spots. Message thread.
  int pullHits(HitMark* out, int max) { return rt_->read_hits(out, max); }
  // True when the display shows the program the latest command asked for.
  bool displayIsCurrent() const { return display_.serial == rt_->last_serial(); }
  // B2.7: the mapping in use now: the setup's, with the Pitch parameters (the zones the
  // editor draws).
  PitchMap pitchMap() const;
  // B7.3: the Custom scale's notes (bit i: i semitones above the Root; bit 0 always on).
  // Not a host parameter: saved with the setup and the host's state, read by the audio
  // thread at each block like the Pitch parameters, so the next hits follow a change.
  // setCustomMask tells the host the state changed (no parameter moved). Message thread.
  std::uint16_t customMask() const noexcept { return custom_mask_.load(std::memory_order_relaxed); }
  void setCustomMask(std::uint16_t mask);
  // B7.11: the note zones' width, |x| from 0 to W (world units), or W fitted to the line's
  // outermost reach. Like the Custom notes: setup state (saved with the setup, presets and
  // the host's state), no host parameter; the audio thread reads W at each block, so the
  // next hits follow. With fit, W comes from the line (and follows it in setSetup); without,
  // W = max(w, kMinFieldHalfWidth). Tells the host its state changed. Message thread.
  void setZoneWidth(double w, bool fit);
  // A note zone's note set by hand (double-click on its name under the paper): MIDI note
  // `note` (0 … 127) for zone `zone`, or the scale's note again when `note` is negative.
  // Like the Custom notes: setup state, no host parameter; the audio thread reads the zones'
  // notes at each block, so the next hits follow. Tells the host its state changed. Message
  // thread.
  void setZoneNote(int zone, int note);
  double zoneWidth() const noexcept { return field_half_width_.load(std::memory_order_relaxed); }
  // B5.7: the editor's paper, orbit trace and size, saved with the setup (setSetup keeps
  // them as they are). Message thread.
  ViewPrefs viewPrefs() const;
  void setViewPrefs(const ViewPrefs& view);
  // Bumped when the host restores a state, so an open editor reloads its copy.
  std::uint64_t setupSerial() const { return setup_serial_.load(); }
  // What the last setStateInformation found (version, refusal, fields defaulted).
  SetupLoadReport lastRestoreReport() const;

  // --- B6.1: presets (message thread) ---
  // Loads a parsed preset as a host restore does (stopped at t = 0, the parameters set from
  // it), keeping the editor's size; it becomes the current preset, not edited.
  void loadPreset(LiveSetup setup);
  // The preset the setup came from (empty name: none), with its sum as loaded or saved.
  PresetTag presetTag() const;
  // Names the current setup (after Save as…): it becomes that preset, not edited.
  void setPresetTag(PresetTag tag);
  // True when the setup no longer plays as its preset did (any parameter or the line, the
  // balls; not the view). Formats the setup: call it a few times a second at most.
  bool presetEdited() const;
  // MIDI events left out because a block had more than the host's buffer holds.
  std::uint64_t midiEventsDropped() const { return midi_events_dropped_.load(); }

  // B1.7: each block's cost, measured only while an editor's PerfLog asks (BOUNCE_PERF_LOG).
  // The audio thread is the only writer; takeBlockStats (message thread) reads and clears.
  struct BlockStats {
    std::uint64_t blocks = 0, cpu_ns_sum = 0, cpu_ns_max = 0, wall_ns_max = 0;
    std::uint64_t over_cpu = 0, over_wall = 0; // blocks longer than their audio
    int last_samples = 0;
  };
  void setBlockTiming(bool on) noexcept { block_timing_.store(on, std::memory_order_relaxed); }
  BlockStats takeBlockStats() noexcept;

private:
  // Reads the parameters' atomics: what the audio thread sees of them.
  class ParamSource final : public RtParamSource {
  public:
    explicit ParamSource(const BounceAudioProcessor& p) : p_(p) {}
    RtParamValues read() const noexcept override;

  private:
    const BounceAudioProcessor& p_;
  };
  // B1.4: the host's transport as JUCE's playhead gives it, for one block. Audio thread.
  HostPosition readHostPosition() const noexcept;

  static juce::AudioProcessorValueTreeState::ParameterLayout createParameterLayout();
  // setup_ takes Gravity and Balls from the parameters (balls placed afresh on the line
  // when the count differs). Caller holds setup_mutex_.
  void syncSetupFromParamsLocked();
  // The parameters take the setup's gravity (clamped to the range) and line count. Not
  // under setup_mutex_: the host may be called back. Returns false if gravity was clamped.
  bool pushSetupToParams(double gravity, int ball_total);
  void pushTransportToParams(bool follow_host, int restart_bars);
  // B2.3: note length and velocity, from and to their parameters. noteShapeFromParams()
  // only loads atomics: the audio thread calls it.
  NoteShape noteShapeFromParams() const noexcept;
  void pushNotesToParams(const NoteShape& notes);
  // B2.6: Tempo lock, Fall, Tempo, Quantize, Swing; the same pattern.
  TempoSettings tempoFromParams() const noexcept;
  void pushTempoToParams(const TempoSettings& tempo);
  // B2.7: Pitch source, Root, Scale, Range, Transpose; the same pattern.
  PitchParams pitchFromParams() const noexcept;
  void pushPitchToParams(const PitchMap& pitch);
  static void setParam(juce::RangedAudioParameter& p, float value);
  // getSetup() with setup_mutex_ held by the caller.
  LiveSetup getSetupLocked() const;
  // B1.2 / B6.1: a parsed setup takes the place of the current one (stopped, at t = 0).
  void applyRestored(LiveSetup restored, SetupLoadReport& report);

  juce::AudioProcessorValueTreeState params_;
  juce::AudioParameterFloat* gravity_param_ = nullptr;
  juce::AudioParameterInt* balls_param_ = nullptr;
  juce::AudioParameterBool* run_param_ = nullptr;
  juce::AudioParameterBool* follow_param_ = nullptr;
  juce::AudioParameterChoice* restart_param_ = nullptr;
  juce::AudioParameterChoice* length_mode_param_ = nullptr; // B2.3
  juce::AudioParameterFloat* length_ms_param_ = nullptr;
  juce::AudioParameterFloat* air_param_ = nullptr;
  juce::AudioParameterInt* vel_min_param_ = nullptr;
  juce::AudioParameterInt* vel_max_param_ = nullptr;
  juce::AudioParameterFloat* vel_curve_param_ = nullptr;
  juce::AudioParameterBool* lock_param_ = nullptr; // B2.6
  juce::AudioParameterChoice* fall_param_ = nullptr;
  juce::AudioParameterFloat* tempo_param_ = nullptr;
  juce::AudioParameterChoice* quantize_param_ = nullptr;
  juce::AudioParameterFloat* swing_param_ = nullptr;
  juce::AudioParameterChoice* source_param_ = nullptr; // B2.7
  juce::AudioParameterInt* root_param_ = nullptr;
  juce::AudioParameterChoice* scale_param_ = nullptr;
  juce::AudioParameterInt* range_param_ = nullptr;
  juce::AudioParameterInt* transpose_param_ = nullptr;
  std::unique_ptr<ParamSource> param_source_;

  // Message-side copy of the setup (editor and host state). The audio thread never
  // reads it, so this mutex is never taken in processBlock.
  mutable std::mutex setup_mutex_;
  LiveSetup setup_;
  std::atomic<std::uint64_t> midi_events_dropped_{0};
  std::atomic<std::uint64_t> setup_serial_{0};
  std::atomic<std::uint64_t> setup_stages_{0}; // B1.8: setSetup calls (counted for tools)
  std::atomic<bool> block_timing_{false};
  std::atomic<std::uint16_t> custom_mask_{kAllSemitones}; // B7.3; the audio thread reads it
  static_assert(std::atomic<std::uint16_t>::is_always_lock_free);
  std::atomic<double> field_half_width_{kDefaultFieldHalfWidth}; // B7.11; the audio thread reads it
  static_assert(std::atomic<double>::is_always_lock_free);
  // The zones set by hand (PitchMap::zone_notes); the audio thread reads them. One zone's
  // change is one store: a block reads each zone as it was or as it is.
  std::array<std::atomic<std::int16_t>, kMaxZones> zone_notes_{};
  static_assert(std::atomic<std::int16_t>::is_always_lock_free);
  void storeZoneNotes(const ZoneNotes& notes) noexcept;
  std::atomic<std::uint64_t> blk_count_{0}, blk_cpu_sum_{0}, blk_cpu_max_{0}, blk_wall_max_{0},
      blk_over_cpu_{0}, blk_over_wall_{0};
  std::atomic<int> blk_samples_{0};
  void recordBlock(std::uint64_t cpu_ns, std::uint64_t wall_ns, int samples) noexcept;
  SetupLoadReport last_restore_; // guarded by setup_mutex_
  static_assert(std::atomic<std::uint64_t>::is_always_lock_free);
  double sample_rate_ = 44100.0;

  std::unique_ptr<RtEngine> rt_;
  MidiEmitBuffer emit_buffer_; // audio thread only
  DisplaySnapshot display_;    // message thread only

  JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(BounceAudioProcessor)
};

} // namespace bounce::plugin
