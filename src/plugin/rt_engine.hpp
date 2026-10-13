// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// The audio-thread side of Bounce, without JUCE (B1.1), so the processor, the headless
// smoke and the tests all run the same code.
//
// Threads:
// - "control" side: the message thread (or any one non-audio thread at a time; calls
//   are serialised by a mutex the audio thread never touches). It builds programs
//   (allocates), publishes commands, reads the display, frees retired programs.
// - audio side: process(). Never allocates, frees, locks, blocks or throws. It runs the
//   physics with IEEE subnormals kept (fp_env.hpp), as the engine's gates do. It picks up
//   the newest command with one atomic exchange, and hands the program it replaces back
//   through a lock-free ring for the control side to free.

#include "collision_midi.hpp"
#include "live_playback.hpp"
#include "rt_buffers.hpp"

#include <array>
#include <atomic>
#include <cstdint>
#include <mutex>

namespace bounce::plugin {

static_assert(kMaxCollisionsPerBlock == kMaxStepsPerAdvance,
              "the MIDI emitter must hold every collision one advance can report");

// Everything the audio thread owns for one run of a setup.
struct RtProgram {
  LivePlayback playback;
  MidiNoteState notes;
  double play_time = 0.0;

  RtProgram();
  ~RtProgram();
  RtProgram(const RtProgram&) = delete;
  RtProgram& operator=(const RtProgram&) = delete;

  // Programs alive in this process (tests check that retired ones are freed).
  static int instances();
};

// B1.3: the host parameters as the audio thread sees them at the start of a block.
struct RtParamValues {
  double gravity = 11.0;
  bool run = false;
  int ball_count = 1;
};

// Where process() reads the host parameters from. read() runs on the audio thread: it must
// not allocate, lock or block (the processor reads JUCE's parameter atomics).
class RtParamSource {
public:
  virtual ~RtParamSource() = default;
  virtual RtParamValues read() const noexcept = 0;
};

// What the editor draws, written by the audio thread after every block.
struct DisplaySnapshot {
  std::uint64_t serial = 0; // serial of the command whose program is shown
  bool running = false;
  double play_time = 0.0;
  int collision_count = 0;
  int ball_count = 0;
  std::array<LiveBallPose, kMaxLiveBalls> poses{};
};

class RtEngine {
public:
  // Installs an idle program for `setup` (before the audio thread starts).
  explicit RtEngine(const LiveSetup& setup);
  // Frees every program. Only once the audio thread has stopped calling process().
  ~RtEngine();
  RtEngine(const RtEngine&) = delete;
  RtEngine& operator=(const RtEngine&) = delete;

  // --- control side ---
  // Builds a fresh program from `setup` at t = 0, MIDI note state cleared, and asks
  // the audio thread to switch to it, running or stopped. A running program has every
  // ball's first contact solved here, off the audio thread. Returns its serial.
  std::uint64_t load(const LiveSetup& setup, bool run);
  // Stops advancing (the program and its time stay as they are).
  std::uint64_t pause();
  // B1.3: the program for the next start. While stopped the audio thread takes it at
  // once (as load(setup, false) does); while running it keeps it until the next start,
  // and the running program plays on untouched. Returns its serial.
  std::uint64_t stage(const LiveSetup& setup);
  // B1.3: read the host parameters from `source` at every block (nullptr: none). Call
  // before the audio thread starts; `source` must outlive the engine. Once bound:
  //  - Run alone starts and stops; a load()'s or pause()'s run flag is ignored. Run
  //    turning on restarts from t = 0 (the staged program first, if one waits) with the
  //    current Gravity and Balls; turning off stops where it is.
  //  - Gravity, while running, reaches each ball at its next contact
  //    (LivePlayback::set_gravity), so the picture never jumps.
  //  - Gravity and Balls, while stopped at t = 0, restart the stopped program at once so
  //    it shows them; otherwise they wait for the next start.
  // Everything happens at block starts, so a replay with the same blocks and the same
  // parameter values per block gives the same MIDI bit for bit.
  void bind_params(const RtParamSource* source) { params_ = source; }
  // Frees programs the audio thread has retired. load()/pause() also do it.
  void collect_garbage();
  // Copies the newest display snapshot into `out`; false if none newer was written.
  bool read_display(DisplaySnapshot& out);
  std::uint64_t last_serial() const { return serial_.load(std::memory_order_acquire); }

  // --- audio side ---
  // One block: applies the newest command, advances the running program to the block's
  // end and writes the block's MIDI into `out` (cleared first). Writes the display.
  void process(int n_samples, double sample_rate, MidiEmitBuffer& out) noexcept;

private:
  struct Command {
    RtProgram* program = nullptr; // owned; nullptr for a pause
    bool run = false;
    std::uint64_t serial = 0;
    bool stage = false; // B1.3: for the next start when running
  };

  std::uint64_t publish(Command* cmd);
  void collect_garbage_locked();
  static void destroy(Command* cmd);
  void pick_up() noexcept;
  void apply_params() noexcept;
  void start_from_params(const RtParamValues& v) noexcept;
  void write_display() noexcept;

  // Control side.
  std::mutex control_mutex_; // serialises control calls; never taken by process()
  std::atomic<std::uint64_t> serial_{0};

  // Shared.
  std::atomic<Command*> mailbox_{nullptr};
  // Commands the audio thread has consumed, each carrying the program it replaced.
  // Between two control calls the audio thread retires at most two commands (each
  // control call empties the ring first), so 16 slots never fill; process() checks
  // anyway and leaves the mailbox alone while the ring is full.
  SpscRing<Command*, 16> retired_;
  TripleBuffer<DisplaySnapshot> display_;

  // Audio side.
  RtProgram* live_ = nullptr;
  bool running_ = false;
  std::uint64_t live_serial_ = 0;
  const RtParamSource* params_ = nullptr;
  bool param_run_prev_ = false;
  // A staged command (B1.3) waiting for the next start; it carries the program. Retired
  // (carrying the program it replaced) when that start takes it.
  Command* staged_ = nullptr;
  // A retired command that found the ring full (a start with no command picked up in the
  // same block); pushed at a later block. pick_up() waits for it, so there is at most one.
  Command* retire_later_ = nullptr;

  static_assert(std::atomic<Command*>::is_always_lock_free);
};

} // namespace bounce::plugin
