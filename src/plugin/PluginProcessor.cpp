// SPDX-License-Identifier: GPL-3.0-only
#include "PluginProcessor.hpp"
#include "PluginEditor.hpp"

namespace bounce::plugin {

BounceAudioProcessor::BounceAudioProcessor()
    // MIDI effect: no audio I/O required (silence if a host still presents buffers).
    : AudioProcessor(BusesProperties()) {
  setup_ = make_default_live_setup();
  sync_shared_controls(setup_);
  recompute_domain(setup_);
  playback_.reset(setup_);
}

void BounceAudioProcessor::prepareToPlay(double sampleRate, int) {
  sample_rate_ = sampleRate > 0.0 ? sampleRate : 44100.0;
}

bool BounceAudioProcessor::isBusesLayoutSupported(const BusesLayout& layouts) const {
  // MIDI FX: accept empty / disabled buses; if audio is present, allow mono/stereo out.
  if (layouts.getMainInputChannelSet() == juce::AudioChannelSet::disabled() &&
      layouts.getMainOutputChannelSet() == juce::AudioChannelSet::disabled()) {
    return true;
  }
  if (layouts.getMainOutputChannelSet() != juce::AudioChannelSet::mono() &&
      layouts.getMainOutputChannelSet() != juce::AudioChannelSet::stereo() &&
      layouts.getMainOutputChannelSet() != juce::AudioChannelSet::disabled()) {
    return false;
  }
  if (layouts.getMainInputChannelSet() != juce::AudioChannelSet::disabled() &&
      layouts.getMainInputChannelSet() != layouts.getMainOutputChannelSet()) {
    return false;
  }
  return true;
}

void BounceAudioProcessor::processBlock(juce::AudioBuffer<float>& buffer,
                                        juce::MidiBuffer& midi) {
  juce::ScopedNoDenormals noDenormals;
  buffer.clear();
  midi.clear();

  if (!playing_.load()) {
    return;
  }

  const int n = buffer.getNumSamples();
  if (n <= 0 || sample_rate_ <= 0.0) {
    return;
  }

  std::lock_guard<std::mutex> lock(mutex_);
  if (!playing_.load()) {
    return;
  }

  const double block_start = play_time_.load();
  const double block_dur = static_cast<double>(n) / sample_rate_;
  const double block_end = block_start + block_dur;

  playback_.clear_diag_events();
  playback_.advance_to(block_end);
  const auto& collisions = playback_.diag_events();

  emit_midi_for_block(block_start, n, sample_rate_, collisions, pending_offs_, active_notes_,
                      emit_scratch_);

  for (const auto& e : emit_scratch_) {
    if (e.kind == MidiEmitKind::NoteOn) {
      midi.addEvent(juce::MidiMessage::noteOn(e.channel + 1, e.pitch,
                                              static_cast<juce::uint8>(e.velocity)),
                    e.sample_offset);
    } else {
      midi.addEvent(juce::MidiMessage::noteOff(e.channel + 1, e.pitch), e.sample_offset);
    }
  }

  play_time_.store(block_end);
  collision_count_.store(playback_.event_count());
}

juce::AudioProcessorEditor* BounceAudioProcessor::createEditor() {
  return new BounceAudioProcessorEditor(*this);
}

void BounceAudioProcessor::getStateInformation(juce::MemoryBlock& destData) {
  const auto json = setup_to_json(getSetup());
  destData.replaceAll(json.data(), static_cast<size_t>(json.size()));
}

void BounceAudioProcessor::setStateInformation(const void* data, int sizeInBytes) {
  juce::ignoreUnused(data, sizeInBytes);
}

LiveSetup BounceAudioProcessor::getSetup() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return setup_;
}

void BounceAudioProcessor::setSetup(const LiveSetup& setup) {
  std::lock_guard<std::mutex> lock(mutex_);
  setup_ = setup;
  sync_shared_controls(setup_);
  recompute_domain(setup_);
  for (auto& b : setup_.balls) {
    b.init.g = setup_.gravity;
  }
  if (!playing_.load()) {
    playback_.reset(setup_);
    play_time_.store(0.0);
    collision_count_.store(0);
    reset_midi_note_state(pending_offs_, active_notes_);
  }
}

void BounceAudioProcessor::play() {
  std::lock_guard<std::mutex> lock(mutex_);
  playback_.reset(setup_);
  play_time_.store(0.0);
  collision_count_.store(0);
  reset_midi_note_state(pending_offs_, active_notes_);
  playing_.store(true);
}

void BounceAudioProcessor::pause() { playing_.store(false); }

void BounceAudioProcessor::resetPlay() {
  std::lock_guard<std::mutex> lock(mutex_);
  playing_.store(false);
  playback_.reset(setup_);
  play_time_.store(0.0);
  collision_count_.store(0);
  reset_midi_note_state(pending_offs_, active_notes_);
}

void BounceAudioProcessor::syncEditorDisplay() {
  // Poses / counters are updated by processBlock; editor only repaints.
}

LiveBallPose BounceAudioProcessor::ballPose(int index) const {
  std::lock_guard<std::mutex> lock(mutex_);
  return playback_.pose(index, play_time_.load());
}

int BounceAudioProcessor::ballCount() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return playback_.ball_count();
}

double BounceAudioProcessor::gravity() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return setup_.gravity;
}

void BounceAudioProcessor::setGravity(double g) {
  std::lock_guard<std::mutex> lock(mutex_);
  setup_.gravity = g;
  for (auto& b : setup_.balls) {
    b.init.g = g;
  }
  if (!playing_.load()) {
    playback_.reset(setup_);
  }
}

} // namespace bounce::plugin

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() {
  return new bounce::plugin::BounceAudioProcessor();
}
