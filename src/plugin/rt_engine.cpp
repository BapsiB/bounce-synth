// SPDX-License-Identifier: GPL-3.0-only
#include "rt_engine.hpp"

#include "fp_env.hpp"

namespace bounce::plugin {

namespace {
std::atomic<int> g_program_instances{0};
} // namespace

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
  }
  program->notes.reset();
  program->play_time = 0.0;
  auto* cmd = new Command{program, run, 0};
  return publish(cmd);
}

std::uint64_t RtEngine::pause() { return publish(new Command{nullptr, false, 0}); }

std::uint64_t RtEngine::stage(const LiveSetup& setup) {
  const ScopedIeeeSubnormals ieee;
  auto* program = new RtProgram();
  program->playback.reset(setup);
  program->playback.prime(); // a start that keeps this setup's values uses these contacts
  program->notes.reset();
  program->play_time = 0.0;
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

void RtEngine::pick_up() noexcept {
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

void RtEngine::start_from_params(const RtParamValues& v) noexcept {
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
  p.play_time = 0.0;
  running_ = true;
}

void RtEngine::apply_params() noexcept {
  const RtParamValues v = params_->read();
  if (v.run && !param_run_prev_) {
    start_from_params(v);
  } else if (!v.run && param_run_prev_) {
    running_ = false;
  }
  param_run_prev_ = v.run;
  auto& pb = live_->playback;
  if (running_) {
    pb.set_gravity(v.gravity);
  } else if (pb.at_start() && live_->play_time == 0.0 &&
             (v.gravity != pb.start_gravity() || clamp_line_count(v.ball_count) != pb.ball_count())) {
    pb.restart_with(v.gravity, v.ball_count);
  }
}

void RtEngine::process(int n_samples, double sample_rate, MidiEmitBuffer& out) noexcept {
  const ScopedIeeeSubnormals ieee; // the physics keeps subnormals whatever the host set
  out.clear();
  pick_up();
  if (params_ != nullptr) {
    apply_params(); // after pick_up: sees every parameter set before the command was sent
  }
  RtProgram& p = *live_;
  if (running_ && n_samples > 0 && sample_rate > 0.0) {
    const double block_start = p.play_time;
    const double block_dur = static_cast<double>(n_samples) / sample_rate;
    const double block_end = block_start + block_dur;
    p.playback.clear_diag_events();
    p.playback.advance_to(block_end);
    emit_midi_for_block(block_start, n_samples, sample_rate, p.playback.diag_events(), p.notes,
                        out);
    p.play_time = block_end;
  }
  write_display();
}

void RtEngine::write_display() noexcept {
  const RtProgram& p = *live_;
  DisplaySnapshot& d = display_.back();
  d.serial = live_serial_;
  d.running = running_;
  d.play_time = p.play_time;
  d.collision_count = p.playback.event_count();
  d.ball_count = p.playback.ball_count();
  for (int i = 0; i < d.ball_count; ++i) {
    d.poses[static_cast<std::size_t>(i)] = p.playback.pose(i, p.play_time);
  }
  display_.publish();
}

} // namespace bounce::plugin
