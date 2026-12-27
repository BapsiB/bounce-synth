// SPDX-License-Identifier: GPL-3.0-only
#include "PluginProcessor.hpp"
#include "presets.hpp"
#include "PluginEditor.hpp"
#include "perf_log.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>

namespace bounce::plugin {

namespace {
// B1.7: the wall clock for block timing (steady; no allocation, no lock).
std::uint64_t wallNs() noexcept {
  return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(
                                        std::chrono::steady_clock::now().time_since_epoch())
                                        .count());
}
// Normalise a setup the way the live path expects it (shared junctions, domain, g).
void normalise(LiveSetup& setup) {
  sync_shared_controls(setup);
  recompute_domain(setup);
  fit_zones(setup); // B7.11
  for (auto& b : setup.balls) {
    b.init.g = setup.gravity;
  }
}
} // namespace

juce::AudioProcessorValueTreeState::ParameterLayout
BounceAudioProcessor::createParameterLayout() {
  juce::AudioProcessorValueTreeState::ParameterLayout layout;
  layout.add(std::make_unique<juce::AudioParameterFloat>(
      juce::ParameterID{param_id::kGravity, 1}, "Gravity",
      juce::NormalisableRange<float>(kGravityMin, kGravityMax, kGravityStep), kGravityDefault,
      juce::AudioParameterFloatAttributes().withLabel("u/s2")));
  layout.add(std::make_unique<juce::AudioParameterInt>(juce::ParameterID{param_id::kBalls, 1},
                                                       "Balls", kMinLiveBalls, kMaxLiveBalls, 1));
  layout.add(std::make_unique<juce::AudioParameterBool>(juce::ParameterID{param_id::kRun, 1},
                                                        "Run", false));
  // B1.4 (version hint 2: added after B1.3's parameters).
  layout.add(std::make_unique<juce::AudioParameterBool>(
      juce::ParameterID{param_id::kFollowHost, 2}, "Follow host", true));
  layout.add(std::make_unique<juce::AudioParameterChoice>(
      juce::ParameterID{param_id::kRestartBars, 2}, "Restart every",
      juce::StringArray{"Off", "1 bar", "2 bars", "4 bars", "8 bars"}, 0));
  // B2.3 (version hint 3): note length and velocity (note_shape.hpp has the rules).
  {
    juce::StringArray modes;
    for (const auto& m : kLengthModes) {
      modes.add(juce::String(std::string(m.label)));
    }
    layout.add(std::make_unique<juce::AudioParameterChoice>(
        juce::ParameterID{param_id::kNoteLength, 3}, "Note length", modes, 0));
  }
  {
    juce::NormalisableRange<float> ms(static_cast<float>(kMinLengthMs),
                                      static_cast<float>(kMaxLengthMs), 1.0f);
    ms.setSkewForCentre(250.0f);
    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{param_id::kLengthMs, 3}, "Length", ms,
        static_cast<float>(kDefaultLengthMs),
        juce::AudioParameterFloatAttributes().withLabel("ms")));
  }
  layout.add(std::make_unique<juce::AudioParameterFloat>(
      juce::ParameterID{param_id::kAirPercent, 3}, "Air share",
      juce::NormalisableRange<float>(static_cast<float>(kMinAirPercent),
                                     static_cast<float>(kMaxAirPercent), 1.0f),
      static_cast<float>(kDefaultAirPercent),
      juce::AudioParameterFloatAttributes().withLabel("%")));
  layout.add(std::make_unique<juce::AudioParameterInt>(
      juce::ParameterID{param_id::kVelocityMin, 3}, "Velocity min", kMinVelocityParam, 127,
      kDefaultVelocityMin));
  layout.add(std::make_unique<juce::AudioParameterInt>(
      juce::ParameterID{param_id::kVelocityMax, 3}, "Velocity max", kMinVelocityParam, 127,
      kDefaultVelocityMax));
  layout.add(std::make_unique<juce::AudioParameterFloat>(
      juce::ParameterID{param_id::kVelocityCurve, 3}, "Velocity curve",
      juce::NormalisableRange<float>(static_cast<float>(kMinVelocityCurve),
                                     static_cast<float>(kMaxVelocityCurve), 0.01f),
      0.0f));
  // B2.6 (version hint 4): Tempo lock and output quantize (tempo.hpp has the rules).
  layout.add(std::make_unique<juce::AudioParameterBool>(
      juce::ParameterID{param_id::kTempoLock, 4}, "Tempo lock", false));
  {
    juce::StringArray falls;
    for (const auto& f : kFallChoices) {
      falls.add(juce::String(std::string(f.label)));
    }
    layout.add(std::make_unique<juce::AudioParameterChoice>(
        juce::ParameterID{param_id::kFall, 4}, "Fall", falls, kDefaultFallIndex));
  }
  layout.add(std::make_unique<juce::AudioParameterFloat>(
      juce::ParameterID{param_id::kTempo, 4}, "Tempo",
      juce::NormalisableRange<float>(static_cast<float>(kMinTempoBpm),
                                     static_cast<float>(kMaxTempoBpm), 0.01f),
      static_cast<float>(kDefaultTempoBpm),
      juce::AudioParameterFloatAttributes().withLabel("BPM")));
  {
    juce::StringArray grids;
    for (const auto& g : kGridChoices) {
      grids.add(juce::String(std::string(g.label)));
    }
    layout.add(std::make_unique<juce::AudioParameterChoice>(
        juce::ParameterID{param_id::kQuantize, 4}, "Quantize", grids, 0));
  }
  layout.add(std::make_unique<juce::AudioParameterFloat>(
      juce::ParameterID{param_id::kSwing, 4}, "Swing",
      juce::NormalisableRange<float>(static_cast<float>(kMinSwingPercent),
                                     static_cast<float>(kMaxSwingPercent), 0.1f),
      static_cast<float>(kDefaultSwingPercent),
      juce::AudioParameterFloatAttributes().withLabel("%")));
  // B2.7: the Position mapping's settings (PITCH_MAP.md); version hint 5.
  layout.add(std::make_unique<juce::AudioParameterChoice>(
      juce::ParameterID{param_id::kPitchSource, 5}, "Pitch source",
      juce::StringArray{"Position", "Classic"}, 0));
  layout.add(std::make_unique<juce::AudioParameterInt>(
      juce::ParameterID{param_id::kRoot, 5}, "Root", 0, 127, kDefaultPitchRoot,
      juce::AudioParameterIntAttributes().withStringFromValueFunction(
          [](int v, int) { return juce::String(note_name(v).c_str()); })
          .withValueFromStringFunction([](const juce::String& text) {
            int note = kDefaultPitchRoot;
            return parse_note(text.toStdString(), note) ? note : kDefaultPitchRoot;
          })));
  {
    juce::StringArray scales;
    for (const auto& sc : kScales) {
      juce::String name(std::string(sc.name));
      scales.add(name.substring(0, 1).toUpperCase() + name.substring(1));
    }
    layout.add(std::make_unique<juce::AudioParameterChoice>(
        juce::ParameterID{param_id::kScale, 5}, "Scale", scales, 0));
  }
  layout.add(std::make_unique<juce::AudioParameterInt>(
      juce::ParameterID{param_id::kRange, 5}, "Range", kMinRangeOctaves, kMaxRangeOctaves, 2,
      juce::AudioParameterIntAttributes().withLabel("oct")));
  layout.add(std::make_unique<juce::AudioParameterInt>(
      juce::ParameterID{param_id::kTranspose, 5}, "Transpose", kMinTranspose, kMaxTranspose, 0,
      juce::AudioParameterIntAttributes().withLabel("st")));
  return layout;
}

RtParamValues BounceAudioProcessor::ParamSource::read() const noexcept {
  // Each get() is one atomic load of the parameter's own value (current even when a host
  // sets it without notifying listeners).
  RtParamValues v;
  v.gravity = static_cast<double>(p_.gravity_param_->get());
  v.ball_count = p_.balls_param_->get();
  v.run = p_.run_param_->get();
  v.follow_host = p_.follow_param_->get();
  v.restart_bars = restart_bars_from_index(p_.restart_param_->getIndex());
  v.notes = p_.noteShapeFromParams();
  v.tempo = p_.tempoFromParams();
  v.has_pitch = true;
  v.pitch = p_.pitchFromParams();
  return v;
}

PitchParams BounceAudioProcessor::pitchFromParams() const noexcept {
  PitchParams pp;
  pp.source = source_param_->getIndex() == 1 ? PitchSource::Classic : PitchSource::Position;
  pp.root = root_param_->get();
  pp.scale = static_cast<ScaleKind>(std::clamp(scale_param_->getIndex(), 0, kScaleKindCount - 1));
  pp.range_octaves = range_param_->get();
  pp.transpose = transpose_param_->get();
  pp.custom_mask = custom_mask_.load(std::memory_order_relaxed); // B7.3
  pp.field_half_width = field_half_width_.load(std::memory_order_relaxed); // B7.11
  for (std::size_t z = 0; z < pp.zone_notes.size(); ++z) {
    pp.zone_notes[z] = zone_notes_[z].load(std::memory_order_relaxed);
  }
  return pp;
}

void BounceAudioProcessor::storeZoneNotes(const ZoneNotes& notes) noexcept {
  for (std::size_t z = 0; z < notes.size(); ++z) {
    zone_notes_[z].store(notes[z], std::memory_order_relaxed);
  }
}

void BounceAudioProcessor::pushPitchToParams(const PitchMap& pitch) {
  const PitchMap m = sanitized(pitch);
  setParam(*source_param_, m.source == PitchSource::Classic ? 1.0f : 0.0f);
  setParam(*root_param_, static_cast<float>(m.root));
  setParam(*scale_param_, static_cast<float>(static_cast<int>(m.scale)));
  setParam(*range_param_, static_cast<float>(m.range_octaves));
  setParam(*transpose_param_, static_cast<float>(m.transpose));
  custom_mask_.store(m.custom_mask, std::memory_order_relaxed); // B7.3
  field_half_width_.store(m.field_half_width, std::memory_order_relaxed); // B7.11
  storeZoneNotes(m.zone_notes);
}

void BounceAudioProcessor::setCustomMask(std::uint16_t mask) {
  mask = static_cast<std::uint16_t>((mask & kAllSemitones) | 1u); // the Root always on
  if (custom_mask_.exchange(mask, std::memory_order_relaxed) == mask) {
    return;
  }
  {
    std::lock_guard<std::mutex> lock(setup_mutex_);
    setup_.pitch.custom_mask = mask;
  }
  // No parameter moved: tell the host its saved state is out of date.
  updateHostDisplay(ChangeDetails().withNonParameterStateChanged(true));
}

void BounceAudioProcessor::setZoneWidth(double w, bool fit) {
  {
    std::lock_guard<std::mutex> lock(setup_mutex_);
    PitchMap& m = setup_.pitch;
    const double before = field_half_width_.load(std::memory_order_relaxed);
    const bool fit_before = m.field_fit;
    m.field_fit = fit;
    if (!fit) {
      m.field_half_width = std::isfinite(w) ? std::max(w, kMinFieldHalfWidth) : before;
    }
    fit_zones(setup_);
    if (m.field_half_width == before && fit == fit_before) {
      return;
    }
    field_half_width_.store(m.field_half_width, std::memory_order_relaxed);
  }
  updateHostDisplay(ChangeDetails().withNonParameterStateChanged(true));
}

void BounceAudioProcessor::setZoneNote(int zone, int note) {
  if (zone < 0 || zone >= kMaxZones) {
    return;
  }
  {
    std::lock_guard<std::mutex> lock(setup_mutex_);
    // Against the key in use now (the Root and Transpose parameters).
    const PitchMap now = with_pitch_params(setup_.pitch, pitchFromParams());
    const PitchMap next = with_zone_note(now, zone, note);
    if (next.zone_notes == now.zone_notes) {
      return;
    }
    setup_.pitch.zone_notes = next.zone_notes;
    zone_notes_[static_cast<std::size_t>(zone)].store(
        next.zone_notes[static_cast<std::size_t>(zone)], std::memory_order_relaxed);
  }
  // No parameter moved: tell the host its saved state is out of date.
  updateHostDisplay(ChangeDetails().withNonParameterStateChanged(true));
}

PitchMap BounceAudioProcessor::pitchMap() const {
  std::lock_guard<std::mutex> lock(setup_mutex_);
  return with_pitch_params(setup_.pitch, pitchFromParams());
}

TempoSettings BounceAudioProcessor::tempoFromParams() const noexcept {
  TempoSettings t;
  t.lock = lock_param_->get();
  t.fall_beats = fall_beats_from_index(fall_param_->getIndex());
  t.bpm = static_cast<double>(tempo_param_->get());
  t.quantize = quantize_param_->getIndex();
  t.swing = static_cast<double>(swing_param_->get());
  return sanitized(t);
}

void BounceAudioProcessor::pushTempoToParams(const TempoSettings& tempo) {
  const TempoSettings t = sanitized(tempo);
  setParam(*lock_param_, t.lock ? 1.0f : 0.0f);
  setParam(*fall_param_, static_cast<float>(std::max(0, fall_index(t.fall_beats))));
  setParam(*tempo_param_, static_cast<float>(t.bpm));
  setParam(*quantize_param_, static_cast<float>(t.quantize));
  setParam(*swing_param_, static_cast<float>(t.swing));
}

NoteShape BounceAudioProcessor::noteShapeFromParams() const noexcept {
  NoteShape n;
  n.length = static_cast<LengthMode>(
      std::clamp(length_mode_param_->getIndex(), 0, kLengthModeCount - 1));
  n.length_ms = static_cast<double>(length_ms_param_->get());
  n.air_percent = static_cast<double>(air_param_->get());
  n.velocity_min = vel_min_param_->get();
  n.velocity_max = vel_max_param_->get();
  n.velocity_curve = static_cast<double>(vel_curve_param_->get());
  return sanitized(n);
}

void BounceAudioProcessor::pushNotesToParams(const NoteShape& notes) {
  const NoteShape n = sanitized(notes);
  setParam(*length_mode_param_, static_cast<float>(static_cast<int>(n.length)));
  setParam(*length_ms_param_, static_cast<float>(n.length_ms));
  setParam(*air_param_, static_cast<float>(n.air_percent));
  setParam(*vel_min_param_, static_cast<float>(std::max(n.velocity_min, kMinVelocityParam)));
  setParam(*vel_max_param_, static_cast<float>(n.velocity_max));
  setParam(*vel_curve_param_, static_cast<float>(n.velocity_curve));
}

HostPosition BounceAudioProcessor::readHostPosition() const noexcept {
  // JUCE's wrappers fill PositionInfo from the host's process context without allocating.
  // The Standalone app's player gives time in samples only: no song position, so Bounce
  // keeps its own Run there.
  HostPosition hp;
  auto* head = getPlayHead();
  if (head == nullptr) {
    return hp;
  }
  const auto pos = head->getPosition();
  if (!pos.hasValue()) {
    return hp;
  }
  const auto ppq = pos->getPpqPosition();
  const auto bpm = pos->getBpm();
  // B2.6: a tempo alone (no song position) still drives Tempo lock and quantize.
  if (bpm.hasValue() && std::isfinite(*bpm) && *bpm > 0.0) {
    hp.has_tempo = true;
    hp.bpm = *bpm;
  }
  if (!ppq.hasValue() || !bpm.hasValue() || !std::isfinite(*ppq) || !std::isfinite(*bpm) ||
      *bpm <= 0.0) {
    return hp;
  }
  hp.has_position = true;
  hp.has_tempo = true;
  hp.playing = pos->getIsPlaying();
  hp.ppq = *ppq;
  hp.bpm = *bpm;
  if (const auto bar = pos->getPpqPositionOfLastBarStart(); bar.hasValue()) {
    hp.has_bar_start = true;
    hp.bar_start_ppq = *bar;
  }
  if (const auto ts = pos->getTimeSignature(); ts.hasValue()) {
    hp.ts_numerator = ts->numerator;
    hp.ts_denominator = ts->denominator;
  }
  if (pos->getIsLooping()) {
    if (const auto loop = pos->getLoopPoints(); loop.hasValue()) {
      hp.looping = true;
      hp.loop_start_ppq = loop->ppqStart;
      hp.loop_end_ppq = loop->ppqEnd;
    }
  }
  return hp;
}

BounceAudioProcessor::BounceAudioProcessor()
    // MIDI effect: no audio I/O required (silence if a host still presents buffers).
    : AudioProcessor(BusesProperties()),
      params_(*this, nullptr, "BounceParameters", createParameterLayout()) {
  gravity_param_ =
      dynamic_cast<juce::AudioParameterFloat*>(params_.getParameter(param_id::kGravity));
  balls_param_ = dynamic_cast<juce::AudioParameterInt*>(params_.getParameter(param_id::kBalls));
  run_param_ = dynamic_cast<juce::AudioParameterBool*>(params_.getParameter(param_id::kRun));
  follow_param_ =
      dynamic_cast<juce::AudioParameterBool*>(params_.getParameter(param_id::kFollowHost));
  restart_param_ =
      dynamic_cast<juce::AudioParameterChoice*>(params_.getParameter(param_id::kRestartBars));
  length_mode_param_ =
      dynamic_cast<juce::AudioParameterChoice*>(params_.getParameter(param_id::kNoteLength));
  length_ms_param_ =
      dynamic_cast<juce::AudioParameterFloat*>(params_.getParameter(param_id::kLengthMs));
  air_param_ = dynamic_cast<juce::AudioParameterFloat*>(params_.getParameter(param_id::kAirPercent));
  vel_min_param_ =
      dynamic_cast<juce::AudioParameterInt*>(params_.getParameter(param_id::kVelocityMin));
  vel_max_param_ =
      dynamic_cast<juce::AudioParameterInt*>(params_.getParameter(param_id::kVelocityMax));
  vel_curve_param_ =
      dynamic_cast<juce::AudioParameterFloat*>(params_.getParameter(param_id::kVelocityCurve));
  lock_param_ = dynamic_cast<juce::AudioParameterBool*>(params_.getParameter(param_id::kTempoLock));
  fall_param_ = dynamic_cast<juce::AudioParameterChoice*>(params_.getParameter(param_id::kFall));
  tempo_param_ = dynamic_cast<juce::AudioParameterFloat*>(params_.getParameter(param_id::kTempo));
  quantize_param_ =
      dynamic_cast<juce::AudioParameterChoice*>(params_.getParameter(param_id::kQuantize));
  swing_param_ = dynamic_cast<juce::AudioParameterFloat*>(params_.getParameter(param_id::kSwing));
  source_param_ =
      dynamic_cast<juce::AudioParameterChoice*>(params_.getParameter(param_id::kPitchSource));
  root_param_ = dynamic_cast<juce::AudioParameterInt*>(params_.getParameter(param_id::kRoot));
  scale_param_ = dynamic_cast<juce::AudioParameterChoice*>(params_.getParameter(param_id::kScale));
  range_param_ = dynamic_cast<juce::AudioParameterInt*>(params_.getParameter(param_id::kRange));
  transpose_param_ =
      dynamic_cast<juce::AudioParameterInt*>(params_.getParameter(param_id::kTranspose));
  jassert(gravity_param_ != nullptr && balls_param_ != nullptr && run_param_ != nullptr &&
          follow_param_ != nullptr && restart_param_ != nullptr &&
          length_mode_param_ != nullptr && length_ms_param_ != nullptr && air_param_ != nullptr &&
          vel_min_param_ != nullptr && vel_max_param_ != nullptr && vel_curve_param_ != nullptr &&
          lock_param_ != nullptr && fall_param_ != nullptr && tempo_param_ != nullptr &&
          quantize_param_ != nullptr && swing_param_ != nullptr);
  param_source_ = std::make_unique<ParamSource>(*this);

  setup_ = make_default_live_setup(); // gravity 11, one ball: the parameters' defaults
  normalise(setup_);
  custom_mask_.store(sanitized(setup_.pitch).custom_mask); // B7.3
  field_half_width_.store(sanitized(setup_.pitch).field_half_width); // B7.11
  storeZoneNotes(sanitized(setup_.pitch).zone_notes);
  syncSetupFromParamsLocked();
  rt_ = std::make_unique<RtEngine>(setup_);
  rt_->bind_params(param_source_.get());
}

void BounceAudioProcessor::setParam(juce::RangedAudioParameter& p, float value) {
  // Compared as the parameter would store it (snapped to its step), so setting the
  // value it already holds does not notify the host.
  const float norm = p.convertTo0to1(value);
  if (p.convertFrom0to1(norm) != p.convertFrom0to1(p.getValue())) {
    p.setValueNotifyingHost(norm);
  }
}

bool BounceAudioProcessor::pushSetupToParams(double gravity, int ball_total) {
  const auto g = static_cast<float>(gravity);
  const float clamped = juce::jlimit(kGravityMin, kGravityMax, g);
  setParam(*gravity_param_, clamped);
  setParam(*balls_param_, static_cast<float>(clamp_line_count(ball_total)));
  return clamped == g;
}

void BounceAudioProcessor::pushTransportToParams(bool follow_host, int restart_bars) {
  setParam(*follow_param_, follow_host ? 1.0f : 0.0f);
  setParam(*restart_param_, static_cast<float>(std::max(0, restart_bars_index(restart_bars))));
}

void BounceAudioProcessor::syncSetupFromParamsLocked() {
  setup_.notes = noteShapeFromParams();
  setup_.tempo = tempoFromParams();
  setup_.pitch = with_pitch_params(setup_.pitch, pitchFromParams());
  setup_.follow_host = follow_param_->get();
  setup_.restart_bars = restart_bars_from_index(restart_param_->getIndex());
  const double g = static_cast<double>(gravity_param_->get());
  if (setup_.gravity != g) {
    setup_.gravity = g;
    for (auto& b : setup_.balls) {
      b.init.g = g;
    }
  }
  // B7.9 (D60): Balls is every ball; the single balls stay, the line holds the rest. What
  // the audio thread's restart_with does in place.
  place_balls(setup_, balls_param_->get());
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
  // B1.7: timed only while an editor's PerfLog asks (two clock reads; no syscall that
  // allocates or locks).
  const bool timed = block_timing_.load(std::memory_order_relaxed);
  std::uint64_t cpu0 = 0, wall0 = 0;
  if (timed) {
    cpu0 = PerfLog::threadCpuNs();
    wall0 = wallNs();
  }
  buffer.clear();
  midi.clear();

  const HostPosition host = readHostPosition();
  rt_->process(buffer.getNumSamples(), sample_rate_, emit_buffer_, &host);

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
  if (timed) {
    recordBlock(PerfLog::threadCpuNs() - cpu0, wallNs() - wall0, buffer.getNumSamples());
  }
}

void BounceAudioProcessor::recordBlock(std::uint64_t cpu_ns, std::uint64_t wall_ns,
                                       int samples) noexcept {
  // One writer (the audio thread): a plain load and store is enough; a reader clearing in
  // between loses at most one block's maximum.
  constexpr auto r = std::memory_order_relaxed;
  const auto budget_ns = static_cast<std::uint64_t>(1e9 * samples / sample_rate_);
  blk_count_.fetch_add(1, r);
  blk_cpu_sum_.fetch_add(cpu_ns, r);
  if (cpu_ns > blk_cpu_max_.load(r)) {
    blk_cpu_max_.store(cpu_ns, r);
  }
  if (wall_ns > blk_wall_max_.load(r)) {
    blk_wall_max_.store(wall_ns, r);
  }
  if (cpu_ns > budget_ns) {
    blk_over_cpu_.fetch_add(1, r);
  }
  if (wall_ns > budget_ns) {
    blk_over_wall_.fetch_add(1, r);
  }
  blk_samples_.store(samples, r);
}

BounceAudioProcessor::BlockStats BounceAudioProcessor::takeBlockStats() noexcept {
  BlockStats s;
  s.blocks = blk_count_.exchange(0);
  s.cpu_ns_sum = blk_cpu_sum_.exchange(0);
  s.cpu_ns_max = blk_cpu_max_.exchange(0);
  s.wall_ns_max = blk_wall_max_.exchange(0);
  s.over_cpu = blk_over_cpu_.exchange(0);
  s.over_wall = blk_over_wall_.exchange(0);
  s.last_samples = blk_samples_.load();
  return s;
}

juce::AudioProcessorEditor* BounceAudioProcessor::createEditor() {
  return new BounceAudioProcessorEditor(*this);
}

void BounceAudioProcessor::getStateInformation(juce::MemoryBlock& destData) {
  // Gravity, Balls, Follow host, Restart every, (B2.3) the note length and velocity and
  // (B2.6) the tempo parameters are saved in the setup; Run is not.
  const auto json = setup_to_json(getSetup());
  destData.replaceAll(json.data(), static_cast<size_t>(json.size()));
}

void BounceAudioProcessor::setStateInformation(const void* data, int sizeInBytes) {
  // B1.2: a restored setup replaces the current one and waits, stopped, at t = 0 (as a
  // freshly opened project does); the same setup and Play give the same MIDI as before
  // it was saved. Text that is not a Bounce setup leaves the current setup as it is.
  // B1.3: Gravity and Balls take the restored values; Run goes off.
  LiveSetup restored;
  SetupLoadReport report;
  const bool ok = parse_state_blob(data, sizeInBytes, restored, report);
  if (!ok) {
    std::lock_guard<std::mutex> lock(setup_mutex_);
    last_restore_ = report;
    return;
  }
  applyRestored(std::move(restored), report);
}

void BounceAudioProcessor::applyRestored(LiveSetup restored, SetupLoadReport& report) {
  normalise(restored);
  setParam(*run_param_, 0.0f);
  pushTransportToParams(restored.follow_host, restored.restart_bars);
  pushNotesToParams(restored.notes);
  pushTempoToParams(restored.tempo);
  pushPitchToParams(restored.pitch);
  if (!pushSetupToParams(restored.gravity, static_cast<int>(restored.balls.size()))) {
    report.notes.push_back("gravity " + std::to_string(restored.gravity) +
                           " outside the Gravity parameter's range: clamped");
  }
  {
    std::lock_guard<std::mutex> lock(setup_mutex_);
    last_restore_ = report;
    setup_ = std::move(restored);
    syncSetupFromParamsLocked();
    rt_->load(setup_, false);
  }
  setup_serial_.fetch_add(1);
}

void BounceAudioProcessor::loadPreset(LiveSetup setup) {
  SetupLoadReport report;
  setup.view.scale = viewPrefs().scale; // the window keeps its size
  setup.preset.sum = 0;
  applyRestored(std::move(setup), report);
  std::lock_guard<std::mutex> lock(setup_mutex_);
  // The sum of what plays now (the parameters' values, as getSetup() gives them).
  setup_.preset.sum = preset_sum(getSetupLocked());
}

PresetTag BounceAudioProcessor::presetTag() const {
  std::lock_guard<std::mutex> lock(setup_mutex_);
  return setup_.preset;
}

void BounceAudioProcessor::setPresetTag(PresetTag tag) {
  std::lock_guard<std::mutex> lock(setup_mutex_);
  setup_.preset = std::move(tag);
  setup_.preset.sum = preset_sum(getSetupLocked());
}

bool BounceAudioProcessor::presetEdited() const {
  std::lock_guard<std::mutex> lock(setup_mutex_);
  if (setup_.preset.name.empty() || setup_.preset.sum == 0) {
    return false;
  }
  return preset_sum(getSetupLocked()) != setup_.preset.sum;
}

SetupLoadReport BounceAudioProcessor::lastRestoreReport() const {
  std::lock_guard<std::mutex> lock(setup_mutex_);
  return last_restore_;
}

LiveSetup BounceAudioProcessor::getSetup() const {
  std::lock_guard<std::mutex> lock(setup_mutex_);
  return getSetupLocked();
}

LiveSetup BounceAudioProcessor::getSetupLocked() const {
  auto copy = setup_;
  // The parameters may have moved since (host automation, generic editor).
  copy.follow_host = follow_param_->get();
  copy.restart_bars = restart_bars_from_index(restart_param_->getIndex());
  copy.notes = noteShapeFromParams();
  copy.tempo = tempoFromParams();
  copy.pitch = with_pitch_params(copy.pitch, pitchFromParams());
  const double g = static_cast<double>(gravity_param_->get());
  copy.gravity = g;
  for (auto& b : copy.balls) {
    b.init.g = g;
  }
  place_balls(copy, balls_param_->get()); // B7.9: nothing when already so
  return copy;
}

void BounceAudioProcessor::setSetup(const LiveSetup& setup) {
  LiveSetup s = setup;
  normalise(s);
  pushSetupToParams(s.gravity, static_cast<int>(s.balls.size()));
  std::lock_guard<std::mutex> lock(setup_mutex_);
  s.view = setup_.view; // B5.7: the editor's view changes only through setViewPrefs
  // B7.11: the setup's W wins (with Fit, the reach of its line, worked out by normalise).
  field_half_width_.store(sanitized(s.pitch).field_half_width, std::memory_order_relaxed);
  setup_ = std::move(s);
  syncSetupFromParamsLocked();
  // Stopped: the audio side shows it at t = 0 at once. Running: kept for the next start.
  rt_->stage(setup_);
  setup_stages_.fetch_add(1, std::memory_order_relaxed);
}

ViewPrefs BounceAudioProcessor::viewPrefs() const {
  std::lock_guard<std::mutex> lock(setup_mutex_);
  return setup_.view;
}

void BounceAudioProcessor::setViewPrefs(const ViewPrefs& view) {
  // Display only: the audio thread's program is not touched (nothing of it is heard).
  std::lock_guard<std::mutex> lock(setup_mutex_);
  setup_.view = view;
  setup_.view.scale = std::clamp(std::isfinite(view.scale) ? view.scale : 1.0, kMinViewScale,
                                 kMaxViewScale);
}

void BounceAudioProcessor::play() { setParam(*run_param_, 1.0f); }

void BounceAudioProcessor::pause() { setParam(*run_param_, 0.0f); }

void BounceAudioProcessor::resetPlay() {
  setParam(*run_param_, 0.0f); // before the load: the audio thread sees both together
  std::lock_guard<std::mutex> lock(setup_mutex_);
  syncSetupFromParamsLocked();
  rt_->load(setup_, false);
}

const DisplaySnapshot& BounceAudioProcessor::pullDisplay() {
  rt_->read_display(display_);
  rt_->collect_garbage();
  return display_;
}

void BounceAudioProcessor::setGravity(double g) {
  setParam(*gravity_param_, juce::jlimit(kGravityMin, kGravityMax, static_cast<float>(g)));
}

void BounceAudioProcessor::setBallCount(int n) {
  setParam(*balls_param_, static_cast<float>(clamp_line_count(n)));
}

} // namespace bounce::plugin

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() {
  return new bounce::plugin::BounceAudioProcessor();
}
