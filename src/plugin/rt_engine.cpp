// SPDX-License-Identifier: GPL-3.0-only
#include "rt_engine.hpp"

#include "fp_env.hpp"

#include <algorithm>

namespace bounce::plugin {

namespace {
std::atomic<int> g_program_instances{0};
} // namespace

int presolve_budget(int n_samples, double sample_rate) noexcept {
  const double k = static_cast<double>(n_samples) * kPresolvesPerSecond / sample_rate;
  return std::clamp(static_cast<int>(k), 1, kMaxLiveBalls);
}

RtProgram::RtProgram() { g_program_instances.fetch_add(1, std::memory_order_relaxed); }
RtProgram::~RtProgram() { g_program_instances.fetch_sub(1, std::memory_order_relaxed); }
int RtProgram::instances() { return g_program_instances.load(std::memory_order_relaxed); }

RtEngine::RtEngine(const LiveSetup& setup) {
  live_ = new RtProgram();
  live_->playback.reset(setup);
  live_->notes.reset();
  running_ = false;
  live_serial_ = 0;
}

RtEngine::~RtEngine() {
  std::lock_guard<std::mutex> lock(control_mutex_);
  collect_garbage_locked();
  destroy(mailbox_.exchange(nullptr, std::memory_order_acq_rel));
  destroy(staged_);
  staged_ = nullptr;
  destroy(retire_later_);
  retire_later_ = nullptr;
  delete live_;
  live_ = nullptr;
}

void RtEngine::destroy(Command* cmd) {
  if (cmd == nullptr) {
    return;
  }
  delete cmd->program;
  delete cmd;
}

std::uint64_t RtEngine::load(const LiveSetup& setup, bool run) {
  const ScopedIeeeSubnormals ieee; // prime() solves contacts here: same FP mode as process()
  auto* program = new RtProgram();
  program->playback.reset(setup);
  if (run) {
    program->playback.prime();
    program->playback.presolve(kMaxLiveBalls); // B1.5: off the audio thread too
  }
  program->notes.reset();
  program->rewind();
  auto* cmd = new Command{program, run, 0};
  return publish(cmd);
}

std::uint64_t RtEngine::pause() { return publish(new Command{nullptr, false, 0}); }

std::uint64_t RtEngine::stage(const LiveSetup& setup) {
  const ScopedIeeeSubnormals ieee;
  auto* program = new RtProgram();
  program->playback.reset(setup);
  program->playback.prime(); // a start that keeps this setup's values uses these contacts
  program->playback.presolve(kMaxLiveBalls);
  program->notes.reset();
  program->rewind();
  return publish(new Command{program, false, 0, true});
}

std::uint64_t RtEngine::publish(Command* cmd) {
  std::lock_guard<std::mutex> lock(control_mutex_);
  collect_garbage_locked();
  cmd->serial = serial_.load(std::memory_order_relaxed) + 1;
  // Take back a command the audio thread has not picked up yet and fold it in: the
  // newest command wins, but a pause over an unread load keeps that load's program
  // (stopped), as if the audio thread had seen both.
  if (Command* prev = mailbox_.exchange(nullptr, std::memory_order_acq_rel)) {
    if (cmd->program == nullptr && prev->program != nullptr) {
      cmd->program = prev->program;
      prev->program = nullptr;
      cmd->run = false;
      cmd->stage = prev->stage;
    }
    destroy(prev);
  }
  serial_.store(cmd->serial, std::memory_order_release);
  mailbox_.store(cmd, std::memory_order_release);
  return cmd->serial;
}

void RtEngine::collect_garbage() {
  std::lock_guard<std::mutex> lock(control_mutex_);
  collect_garbage_locked();
}

void RtEngine::collect_garbage_locked() {
  Command* cmd = nullptr;
  while (retired_.pop(cmd)) {
    destroy(cmd);
  }
}

bool RtEngine::read_display(DisplaySnapshot& out) {
  if (!display_.fetch()) {
    return false;
  }
  out = display_.front();
  return true;
}

void RtEngine::pick_up(MidiEmitBuffer& out) noexcept {
  // Only take a command when its retirement is sure to fit, so the audio thread never
  // has to keep or free one itself. Two slots: the command, and a staged command a start
  // in the same block may retire.
  if (retire_later_ != nullptr && retired_.push(retire_later_)) {
    retire_later_ = nullptr;
  }
  if (retire_later_ != nullptr || retired_.free_slots() < 2) {
    return;
  }
  Command* cmd = mailbox_.exchange(nullptr, std::memory_order_acq_rel);
  if (cmd == nullptr) {
    return;
  }
  if (cmd->stage && cmd->program != nullptr && running_) {
    // For the next start; the running program plays on. A command staged earlier gives
    // its program back with this one.
    if (staged_ != nullptr) {
      RtProgram* older = staged_->program;
      staged_->program = cmd->program;
      cmd->program = older;
      staged_->serial = cmd->serial;
      retired_.push(cmd);
    } else {
      staged_ = cmd;
    }
    return;
  }
  if (cmd->program != nullptr) {
    end_notes(*live_, 0, out); // B1.4: the program going away ends its notes
    RtProgram* replaced = live_;
    live_ = cmd->program;
    cmd->program = replaced; // freed by the control side with the command
    if (staged_ != nullptr) {
      // A newer program replaced the live one at once: the staged one is older.
      retired_.push(staged_);
      staged_ = nullptr;
    }
  }
  if (params_ == nullptr) {
    running_ = cmd->run;
  }
  live_serial_ = cmd->serial;
  retired_.push(cmd); // cannot fail: checked above, and this is the only producer
}

void RtEngine::end_notes(RtProgram& p, int sample, MidiEmitBuffer& out) noexcept {
  // B2.3: every key sounding, in key order (one voice per key, D39).
  MidiNoteState& st = p.notes;
  for (int k = 0; k < kMidiKeys && st.sounding_count > 0; ++k) {
    const auto& kv = st.keys[static_cast<std::size_t>(k)];
    if (!kv.on) {
      continue;
    }
    MidiEmit e{};
    e.kind = MidiEmitKind::NoteOff;
    e.pitch = k % 128;
    e.channel = k / 128;
    e.sample_offset = sample;
    e.ball_id = kv.ball_id;
    e.t = p.play_time;
    if (!out.push(e)) { // room: a block's emits stay far below the buffer (collision_midi.hpp)
      ++st.overflow;
    }
    st.silence(k);
  }
  st.reset();
}

void RtEngine::start_from_params(const RtParamValues& v, int sample, MidiEmitBuffer& out) noexcept {
  end_notes(*live_, sample, out);
  if (staged_ != nullptr) {
    RtProgram* replaced = live_;
    live_ = staged_->program;
    staged_->program = replaced;
    live_serial_ = staged_->serial;
    if (!retired_.push(staged_)) {
      retire_later_ = staged_; // see pick_up(): only when no command came this block
    }
    staged_ = nullptr;
  }
  RtProgram& p = *live_;
  p.playback.restart_with(v.gravity, v.ball_count);
  p.notes.reset();
  p.rewind();
  running_ = true;
}

void RtEngine::plan_params(int n_samples, double sample_rate, const HostPosition* host) noexcept {
  values_ = params_->read();
  const bool in_charge = values_.follow_host && host != nullptr && host->has_position;
  if (in_charge) {
    if (!host_in_charge_) {
      follower_.forget(); // taking over: a playing host starts from rest now
    }
    follower_.plan(*host, n_samples, sample_rate, values_.restart_bars, cues_);
    if (!host_in_charge_ && !host->playing && running_) {
      cues_.push({0, CueKind::Stop, CueReason::Transport});
    }
  } else if (host_in_charge_) {
    // Handing back to Run: Run's value decides from here.
    follower_.forget();
    if (values_.run != running_) {
      cues_.push({0, values_.run ? CueKind::Start : CueKind::Stop, CueReason::Transport});
    }
  } else if (values_.run && !param_run_prev_) {
    cues_.push({0, CueKind::Start, CueReason::Transport});
  } else if (!values_.run && param_run_prev_) {
    cues_.push({0, CueKind::Stop, CueReason::Transport});
  }
  param_run_prev_ = values_.run;
  host_in_charge_ = in_charge;
}

void RtEngine::apply_cue(const TransportCue& cue, MidiEmitBuffer& out) noexcept {
  if (cue.kind == CueKind::Stop) {
    end_notes(*live_, cue.sample, out);
    running_ = false;
    return;
  }
  start_from_params(values_, cue.sample, out);
  if (host_in_charge_) {
    ++host_restarts_;
    last_restart_ = cue.reason;
  }
}

void RtEngine::apply_param_values() noexcept {
  const RtParamValues& v = values_;
  auto& pb = live_->playback;
  if (running_) {
    pb.set_gravity(v.gravity);
  } else if (pb.at_start() && live_->play_time == 0.0 &&
             (v.gravity != pb.start_gravity() || clamp_line_count(v.ball_count) != pb.ball_count())) {
    pb.restart_with(v.gravity, v.ball_count);
  }
}

void RtEngine::advance(int from, int to, double sample_rate, MidiEmitBuffer& out) noexcept {
  if (!running_ || to <= from || !(sample_rate > 0.0)) {
    return;
  }
  RtProgram& p = *live_;
  if (p.rate != sample_rate) {
    // A new sample rate: count from here (play_time keeps its value).
    p.base_time = p.play_time;
    p.samples = 0;
    p.rate = sample_rate;
  }
  const int n = to - from;
  // The segment's samples are [first, first + n) counted from the program's start. Its
  // events are those whose nearest sample is one of them: times in
  // [first − ½, first + n − ½) samples. The physics runs half a sample behind the clock.
  const double first = static_cast<double>(p.samples);
  p.samples += n;
  const double last = static_cast<double>(p.samples);
  const double origin_t = p.base_time + first / sample_rate;
  // The window starts where the last one ended (the same arithmetic in steady state, and
  // no gap after a change of sample rate).
  const double lo_t = p.horizon;
  const double hi_t = p.base_time + (last - 0.5) / sample_rate;
  p.horizon = hi_t;
  p.playback.clear_diag_events();
  p.playback.advance_to(hi_t);
  p.playback.diag_next_hits(p.next_hits); // B2.3: for Next hit and Air time lengths
  // B2.2: the setup's pitch mapping. B2.3: the note shape of the parameters when bound
  // (read at the block's start), else the setup's.
  const NoteShape& shape = params_ != nullptr ? values_.notes : p.playback.note_shape();
  const auto events = p.playback.diag_events();
  emit_midi_for_span(origin_t, lo_t, hi_t, n, sample_rate, events, p.notes, segment_out_,
                     p.playback.pitch_map(), shape,
                     std::span<const double>(p.next_hits.data(), events.size()));
  const double t1 = p.base_time + last / sample_rate;
  for (const MidiEmit& e : segment_out_) {
    MidiEmit shifted = e;
    shifted.sample_offset += from;
    if (!out.push(shifted)) {
      ++p.notes.overflow;
    }
  }
  p.play_time = t1;
  // B1.5: with what is left of the segment's time, solve ahead the contacts that follow
  // the soonest ones (one per 1/kPresolvesPerSecond s of audio, at least one), so bursts
  // of simultaneous hits find their next searches done. It changes no event.
  p.playback.presolve(presolve_budget(n, sample_rate));
}

void RtEngine::process(int n_samples, double sample_rate, MidiEmitBuffer& out,
                       const HostPosition* host) noexcept {
  const ScopedIeeeSubnormals ieee; // the physics keeps subnormals whatever the host set
  out.clear();
  cues_.clear();
  pick_up(out);
  if (params_ != nullptr) {
    // After pick_up: sees every parameter set before the command was sent.
    plan_params(n_samples, sample_rate, host);
  }
  // Cues at the block's first sample, then the parameters' block-start effects, then the
  // block in segments split at the later cues.
  int ci = 0;
  while (ci < cues_.count && cues_.items[static_cast<std::size_t>(ci)].sample <= 0) {
    apply_cue(cues_.items[static_cast<std::size_t>(ci++)], out);
  }
  if (params_ != nullptr) {
    apply_param_values();
  }
  int from = 0;
  for (; ci < cues_.count; ++ci) {
    const TransportCue& cue = cues_.items[static_cast<std::size_t>(ci)];
    const int at = std::min(cue.sample, n_samples);
    advance(from, at, sample_rate, out);
    apply_cue(cue, out);
    from = at;
  }
  advance(from, n_samples, sample_rate, out);
  write_display();
}

void RtEngine::write_display() noexcept {
  const RtProgram& p = *live_;
  DisplaySnapshot& d = display_.back();
  d.serial = live_serial_;
  d.running = running_;
  d.host_in_charge = host_in_charge_;
  d.host_playing = host_in_charge_ && follower_.playing();
  d.host_bar = follower_.bar_number();
  d.restarts = host_restarts_;
  d.last_restart = last_restart_;
  d.play_time = p.play_time;
  d.collision_count = p.playback.event_count();
  d.ball_count = p.playback.ball_count();
  for (int i = 0; i < d.ball_count; ++i) {
    d.poses[static_cast<std::size_t>(i)] = p.playback.pose(i, p.play_time);
  }
  display_.publish();
}

} // namespace bounce::plugin
