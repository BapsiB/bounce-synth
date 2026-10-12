// SPDX-License-Identifier: GPL-3.0-only
#include "PluginProcessor.hpp"
#include "PluginEditor.hpp"

namespace bounce::plugin {

namespace {
// Normalise a setup the way the live path expects it (shared junctions, domain, g).
void normalise(LiveSetup& setup) {
  sync_shared_controls(setup);
  recompute_domain(setup);
  for (auto& b : setup.balls) {
    b.init.g = setup.gravity;
  }
}
} // namespace

BounceAudioProcessor::BounceAudioProcessor()
    // MIDI effect: no audio I/O required (silence if a host still presents buffers).
    : AudioProcessor(BusesProperties()) {
  setup_ = make_default_live_setup();
  normalise(setup_);
  rt_ = std::make_unique<RtEngine>(setup_);
}

void BounceAudioProcessor::prepareToPlay(double sampleRate, int) {
  // Not called while processBlock runs (JUCE contract), so a plain double is safe.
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
  // Real-time: no allocation, lock or I/O below (B1.1; checked by the smoke's trap and
  // bounce-plugin-rt-check). MidiBuffer::addEvent writes into the host's buffer, which
  // JUCE's VST3 and AU wrappers reserve (2048 bytes) before playback; at most
  // kMaxHostMidiEventsPerBlock events are added, so it never has to grow.
  // No ScopedNoDenormals: Bounce makes no audio, and the physics must keep subnormals
  // (RtEngine::process sets that itself, whatever the host's thread has).
  buffer.clear();
  midi.clear();

  rt_->process(buffer.getNumSamples(), sample_rate_, emit_buffer_);

  const int dropped =
      for_each_emit_within(emit_buffer_, kMaxHostMidiEventsPerBlock, [&](const MidiEmit& e) {
        if (e.kind == MidiEmitKind::NoteOn) {
          midi.addEvent(juce::MidiMessage::noteOn(e.channel + 1, e.pitch,
                                                  static_cast<juce::uint8>(e.velocity)),
                        e.sample_offset);
        } else {
          midi.addEvent(juce::MidiMessage::noteOff(e.channel + 1, e.pitch), e.sample_offset);
        }
      });
  if (dropped > 0) {
    midi_events_dropped_.fetch_add(static_cast<std::uint64_t>(dropped),
                                   std::memory_order_relaxed);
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
  // B1.2: a restored setup replaces the current one and waits, stopped, at t = 0 (as a
  // freshly opened project does); the same setup and Play give the same MIDI as before
  // it was saved. Text that is not a Bounce setup leaves the current setup as it is.
  LiveSetup restored;
  SetupLoadReport report;
  const bool ok = parse_state_blob(data, sizeInBytes, restored, report);
  {
    std::lock_guard<std::mutex> lock(setup_mutex_);
    last_restore_ = report;
    if (!ok) {
      return;
    }
    setup_ = std::move(restored);
    normalise(setup_);
    transport_running_.store(false);
    rt_->load(setup_, false);
  }
  setup_serial_.fetch_add(1);
}

SetupLoadReport BounceAudioProcessor::lastRestoreReport() const {
  std::lock_guard<std::mutex> lock(setup_mutex_);
  return last_restore_;
}

LiveSetup BounceAudioProcessor::getSetup() const {
  std::lock_guard<std::mutex> lock(setup_mutex_);
  return setup_;
}

void BounceAudioProcessor::setSetup(const LiveSetup& setup) {
  std::lock_guard<std::mutex> lock(setup_mutex_);
  setup_ = setup;
  normalise(setup_);
  if (!transport_running_.load()) {
    // Stopped: the audio side shows the new setup at t = 0 (MIDI note state cleared).
    rt_->load(setup_, false);
  }
}

void BounceAudioProcessor::play() {
  std::lock_guard<std::mutex> lock(setup_mutex_);
  rt_->load(setup_, true);
  transport_running_.store(true);
}

void BounceAudioProcessor::pause() {
  rt_->pause();
  transport_running_.store(false);
}

void BounceAudioProcessor::resetPlay() {
  std::lock_guard<std::mutex> lock(setup_mutex_);
  transport_running_.store(false);
  rt_->load(setup_, false);
}

const DisplaySnapshot& BounceAudioProcessor::pullDisplay() {
  rt_->read_display(display_);
  rt_->collect_garbage();
  return display_;
}

double BounceAudioProcessor::gravity() const {
  std::lock_guard<std::mutex> lock(setup_mutex_);
  return setup_.gravity;
}

void BounceAudioProcessor::setGravity(double g) {
  std::lock_guard<std::mutex> lock(setup_mutex_);
  setup_.gravity = g;
  for (auto& b : setup_.balls) {
    b.init.g = g;
  }
  if (!transport_running_.load()) {
    rt_->load(setup_, false);
  }
}

} // namespace bounce::plugin

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() {
  return new bounce::plugin::BounceAudioProcessor();
}
