// SPDX-License-Identifier: GPL-3.0-only
#include "PluginProcessor.hpp"
#include "PluginEditor.hpp"

namespace bounce::plugin {

BounceAudioProcessor::BounceAudioProcessor()
    : AudioProcessor(BusesProperties()
                         .withInput("Input", juce::AudioChannelSet::stereo(), true)
                         .withOutput("Output", juce::AudioChannelSet::stereo(), true)) {
  setup_ = make_default_live_setup();
  sync_shared_controls(setup_);
  recompute_domain(setup_);
  playback_.reset(setup_);
}

void BounceAudioProcessor::prepareToPlay(double sampleRate, int) {
  sample_rate_ = sampleRate > 0.0 ? sampleRate : 44100.0;
  click_samples_left_ = 0;
}

bool BounceAudioProcessor::isBusesLayoutSupported(const BusesLayout& layouts) const {
  if (layouts.getMainOutputChannelSet() != juce::AudioChannelSet::mono() &&
      layouts.getMainOutputChannelSet() != juce::AudioChannelSet::stereo()) {
    return false;
  }
  if (layouts.getMainInputChannelSet() != juce::AudioChannelSet::disabled() &&
      layouts.getMainInputChannelSet() != layouts.getMainOutputChannelSet()) {
    return false;
  }
  return true;
}

void BounceAudioProcessor::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer&) {
  juce::ScopedNoDenormals noDenormals;
  buffer.clear();

  const int clicks = pending_clicks_.exchange(0);
  if (clicks > 0) {
    click_samples_left_ = std::max(click_samples_left_, static_cast<int>(0.008 * sample_rate_));
  }

  if (click_samples_left_ <= 0) {
    return;
  }

  const int n = buffer.getNumSamples();
  const float denom = static_cast<float>(0.008 * sample_rate_ + 1.0);
  for (int i = 0; i < n && click_samples_left_ > 0; ++i, --click_samples_left_) {
    const float env = static_cast<float>(click_samples_left_) / denom;
    const float sample = 0.35f * env * ((click_samples_left_ & 1) ? 1.0f : -1.0f);
    for (int ch = 0; ch < buffer.getNumChannels(); ++ch) {
      buffer.addSample(ch, i, sample);
    }
  }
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
  }
}

void BounceAudioProcessor::play() {
  std::lock_guard<std::mutex> lock(mutex_);
  playback_.reset(setup_);
  play_time_.store(0.0);
  collision_count_.store(0);
  playing_.store(true);
}

void BounceAudioProcessor::pause() { playing_.store(false); }

void BounceAudioProcessor::resetPlay() {
  std::lock_guard<std::mutex> lock(mutex_);
  playing_.store(false);
  playback_.reset(setup_);
  play_time_.store(0.0);
  collision_count_.store(0);
  pending_clicks_.store(0);
}

void BounceAudioProcessor::tickPlayback(double t_abs) {
  std::lock_guard<std::mutex> lock(mutex_);
  if (!playing_.load()) {
    return;
  }
  const int before = playback_.event_count();
  // Live next-event stepping only — advance_to never bulk-simulates a tape.
  playback_.advance_to(t_abs);
  const int after = playback_.event_count();
  play_time_.store(t_abs);
  collision_count_.store(after);
  if (after > before) {
    pending_clicks_.fetch_add(after - before);
  }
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
