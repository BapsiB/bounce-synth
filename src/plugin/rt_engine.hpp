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
//   physics with IEEE subnormals kept (bounce/live/fp_env.hpp), as the engine's gates do. It picks up
//   the newest command with one atomic exchange, and hands the program it replaces back
//   through a lock-free ring for the control side to free.

#include "collision_midi.hpp"
#include "host_transport.hpp"
#include "live_playback.hpp"
#include "rt_buffers.hpp"
#include "tempo.hpp"

#include <array>
#include <atomic>
#include <cstdint>
#include <mutex>

namespace bounce::plugin {

static_assert(kMaxCollisionsPerBlock == kMaxStepsPerAdvance,
              "the MIDI emitter must hold every collision one advance can report");

// B1.5: how many contacts the audio thread solves ahead per second of audio (at least one
// per segment of a block). Set when one search cost ≈ 65 µs on the reference Mac (the sampled
// search), to keep the work done ahead under ≈ 26 % of any block's budget. The hybrid search
// played now costs 1 to 9 µs a hit there (tools/benchmark), so the share is far smaller.
inline constexpr double kPresolvesPerSecond = 4000.0;
int presolve_budget(int n_samples, double sample_rate) noexcept;

// Everything the audio thread owns for one run of a setup.
struct RtProgram {
  LivePlayback playback;
  MidiNoteState notes;
  // B2.3: each collision's next hit of its ball (LivePlayback::diag_next_hits), per segment.
  std::array<double, kMaxStepsPerAdvance> next_hits{};
  // And where it lands, when it is close enough to be a repeat (LivePlayback::diag_next_strikes).
  std::array<NextStrike, kMaxStepsPerAdvance> next_strikes{};
  // B2.6: output quantize. Hits wait in `quant` for their grid line; a segment's due ones
  // go to the emitter from `due` / `due_next` (their next hits, quantized) / `due_strikes`.
  QuantizeQueue quant;
  std::array<bounce::core::events::CollisionEvent, kMaxStepsPerAdvance> due{};
  std::array<double, kMaxStepsPerAdvance> due_next{};
  std::array<NextStrike, kMaxStepsPerAdvance> due_strikes{};
  // B2.6: the physics clock's speed (physics seconds per second: BPM / 120 while the Tempo
  // lock is active, else 1), the beat grid against physics time, and the host's song
  // position at the start (the grid's origin).
  double scale = 1.0;
  BeatClock clock{};
  bool clock_set = false;
  double start_ppq = 0.0;
  // B1.4: time since the program's start, counted in samples so it does not depend on
  // how the host cuts its blocks: play_time = base_time + samples / rate.
  double play_time = 0.0;
  double base_time = 0.0;
  std::int64_t samples = 0;
  double rate = 0.0;
  // Where the physics is: half a sample behind play_time (RtEngine::advance). -1 before
  // the first block (every event comes at t >= 0).
  double horizon = -1.0;

  // Back to t = 0 (the song position at the start: `ppq`, B2.6).
  void rewind(double ppq = 0.0) {
    play_time = 0.0;
    base_time = 0.0;
    samples = 0;
    rate = 0.0;
    horizon = -1.0;
    scale = 1.0;
    clock_set = false;
    start_ppq = ppq;
    quant.clear();
  }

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
  // B1.4: follow the host's transport when it has one; restart every N bars (0: off).
  bool follow_host = true;
  int restart_bars = 0;
  // B2.3: note length and velocity, for the notes that start in this block.
  NoteShape notes{};
  // B2.6: Tempo lock, Fall, Tempo (when the host gives none), Quantize, Swing.
  TempoSettings tempo{};
  // B2.7: Pitch source, Root, Scale, Range, Transpose, over the setup's mapping for the
  // hits of this block. Off (the setup's own mapping) unless the source sets it.
  bool has_pitch = false;
  PitchParams pitch{};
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
  std::array<LiveMotion, kMaxLiveBalls> motion{};
  // B1.4: who drives the transport, and where the host is.
  bool host_in_charge = false;
  bool host_playing = false;
  std::int64_t host_bar = 0;       // bar at the block's first sample, from 1
  std::uint64_t restarts = 0;      // starts and restarts the host's transport caused
  CueReason last_restart = CueReason::Transport;
  // B2.6: the tempo in use and where it comes from; the Tempo lock's state.
  double bpm = kDefaultTempoBpm;
  bool bpm_from_host = false;
  bool lock_on = false;     // the Tempo lock parameter
  bool lock_active = false; // on, and the reference fall measured
  LockProblem lock_problem = LockProblem::None;
  double gravity = 0.0;     // gravity for what follows (the locked one while active)
  int quantize = 0;         // index into kGridChoices
};

// B5.4: one hit, for the editor's dust and struck spots (display only: nothing of the MIDI
// depends on it). World units; t in the program's physics seconds.
struct HitMark {
  std::uint64_t serial = 0; // the program that struck
  double t = 0.0;
  float x = 0.0f;           // the contact point
  float y = 0.0f;
  float nx = 0.0f;          // the line's unit normal there, towards the side the ball leaves on
  float ny = 1.0f;
  float speed = 0.0f;       // the impact speed (normal component), world units per second
  int ball = 0;
  int seq = 0;              // the program's count of hits before this one
};

// Hits the audio thread hands the editor between two of its frames. When the editor does
// not drain them (closed, or slower than the hits) the newest are dropped.
inline constexpr std::size_t kHitRing = 1024;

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
  //  - B1.4: when Follow host is on and process() is given a host position, the host's
  //    transport takes Run's place (HostFollower): its start and every restart (a jump,
  //    a loop wrapping, an N-bar section) start from rest at their sample, its stop stops.
  //    Without a host position (the Standalone app), Run drives as above.
  //  - B1.4: every stop and every restart ends the notes sounding, at its sample.
  //  - B2.6: Tempo lock (when the setup's reference fall can be measured) sets gravity
  //    from Fall (each ball takes it at its next contact, as with Gravity) and runs the
  //    physics clock at BPM / 120; Quantize delays each note to the next grid line of the
  //    host's beats. The tempo is the host's when it gives one, else Tempo's. A stop or
  //    restart drops the notes still waiting for their grid line (none had started).
  // Without a parameter source neither the lock nor quantize is used.
  // Parameter changes take effect at block starts; host cues at their samples. A replay
  // with the same parameter values per block and the same host positions gives the same
  // MIDI bit for bit.
  void bind_params(const RtParamSource* source) { params_ = source; }
  // Frees programs the audio thread has retired. load()/pause() also do it.
  void collect_garbage();
  // Copies the newest display snapshot into `out`; false if none newer was written.
  bool read_display(DisplaySnapshot& out);
  std::uint64_t last_serial() const { return serial_.load(std::memory_order_acquire); }
  // B5.4: takes up to `max` of the hits written since the last call, oldest first; returns
  // how many. One reader at a time (the editor's frame).
  int read_hits(HitMark* out, int max);
  // Hits the audio thread could not hand over (the ring was full).
  std::uint64_t hits_dropped() const { return hits_dropped_.load(std::memory_order_relaxed); }

  // --- audio side ---
  // One block: applies the newest command, advances the running program to the block's
  // end and writes the block's MIDI into `out` (cleared first). Writes the display.
  // `host`: where the host's transport is at the block's first sample (nullptr: none).
  void process(int n_samples, double sample_rate, MidiEmitBuffer& out,
               const HostPosition* host = nullptr) noexcept;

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
  void pick_up(MidiEmitBuffer& out) noexcept;
  void plan_params(int n_samples, double sample_rate, const HostPosition* host) noexcept;
  void apply_param_values() noexcept;
  void apply_cue(const TransportCue& cue, MidiEmitBuffer& out) noexcept;
  void start_from_params(const RtParamValues& v, int sample, double ppq,
                         MidiEmitBuffer& out) noexcept;
  // B2.6: the tempo settings in use (off without a parameter source), and the gravity for
  // program `p`: the locked one when the lock is active for it, else `free_g`.
  TempoSettings tempo_settings() const noexcept;
  bool lock_active(const RtProgram& p) const noexcept;
  double gravity_for(const RtProgram& p, double free_g) const noexcept;
  void advance(int from, int to, double sample_rate, MidiEmitBuffer& out) noexcept;
  // Note-offs at `sample` for every note `p` has sounding; its note state cleared.
  static void end_notes(RtProgram& p, int sample, MidiEmitBuffer& out) noexcept;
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
  SpscRing<HitMark, kHitRing> hits_;          // B5.4: audio thread → editor
  std::atomic<std::uint64_t> hits_dropped_{0};

  // Audio side.
  RtProgram* live_ = nullptr;
  bool running_ = false;
  std::uint64_t live_serial_ = 0;
  const RtParamSource* params_ = nullptr;
  bool param_run_prev_ = false;
  // B1.4: this block's parameter values and transport cues; the host follower.
  RtParamValues values_{};
  CueList cues_{};
  HostFollower follower_{};
  bool host_in_charge_ = false;
  std::uint64_t host_restarts_ = 0;
  CueReason last_restart_ = CueReason::Transport;
  MidiEmitBuffer segment_out_{}; // one segment's MIDI before it joins the block's
  // B2.6: this block's tempo (the host's when it gives one, else the Tempo parameter's).
  double bpm_ = kDefaultTempoBpm;
  bool bpm_from_host_ = false;
  // A staged command (B1.3) waiting for the next start; it carries the program. Retired
  // (carrying the program it replaced) when that start takes it.
  Command* staged_ = nullptr;
  // A retired command that found the ring full (a start with no command picked up in the
  // same block); pushed at a later block. pick_up() waits for it, so there is at most one.
  Command* retire_later_ = nullptr;

  static_assert(std::atomic<Command*>::is_always_lock_free);
};

} // namespace bounce::plugin
