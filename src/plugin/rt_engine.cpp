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
  // has to keep or free one itself.
  if (retired_.full()) {
    return;
  }
  Command* cmd = mailbox_.exchange(nullptr, std::memory_order_acq_rel);
  if (cmd == nullptr) {
    return;
  }
  if (cmd->program != nullptr) {
    RtProgram* replaced = live_;
    live_ = cmd->program;
    cmd->program = replaced; // freed by the control side with the command
  }
  running_ = cmd->run;
  live_serial_ = cmd->serial;
  retired_.push(cmd); // cannot fail: checked above, and this is the only producer
}

void RtEngine::process(int n_samples, double sample_rate, MidiEmitBuffer& out) noexcept {
  const ScopedIeeeSubnormals ieee; // the physics keeps subnormals whatever the host set
  out.clear();
  pick_up();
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
