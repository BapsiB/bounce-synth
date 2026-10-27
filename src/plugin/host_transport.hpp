// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// B1.4: following the host's transport, without JUCE, so the processor and the tests run
// the same code.
//
// The host says where its song is at each block's first sample (HostPosition). From that
// and from what it said last block, HostFollower finds this block's transport cues, each
// at a sample: Start (the host started), Stop (it stopped), Restart (a jump in position,
// a loop wrapping, or the start of an N-bar section). RtEngine starts the balls from rest
// at a Start or Restart, stops them at a Stop, and ends the notes sounding at each of them.
//
// Physics time runs in samples from the last start; the host's position only places the
// cues. So the same host start position (and the same tempo, signature and loop) gives
// the same cues at the same samples, whatever block sizes the host uses.
//
// Real-time: plan() never allocates, locks or throws.

#include <array>
#include <cmath>
#include <cstdint>

namespace bounce::plugin {

// What the host reports at a block's first sample (the processor reads juce::AudioPlayHead).
// A host with no song position (the Standalone app, a host without a playhead) leaves
// has_position false, and Bounce runs on its own Run parameter.
struct HostPosition {
  bool has_position = false; // a position in quarter notes and a tempo are known
  bool playing = false;
  double ppq = 0.0;          // quarter notes at the block's first sample
  double bpm = 120.0;        // tempo at the block's first sample
  // B2.6: the host gave a tempo (also without a song position): Tempo lock and quantize
  // use it, else the Tempo parameter. has_position implies it.
  bool has_tempo = false;
  bool has_bar_start = false;
  double bar_start_ppq = 0.0; // where the bar holding `ppq` starts
  int ts_numerator = 4;
  int ts_denominator = 4;
  bool looping = false;
  double loop_start_ppq = 0.0;
  double loop_end_ppq = 0.0;
};

enum class CueKind : unsigned char { Start, Stop, Restart };
enum class CueReason : unsigned char { Transport, Jump, Loop, Bars };

struct TransportCue {
  int sample = 0;
  CueKind kind = CueKind::Start;
  CueReason reason = CueReason::Transport;
  // B2.6: the host's song position (quarter notes) at `sample`, for a Start or Restart the
  // host caused: the quantize grid's origin. 0 for the starts Run causes.
  double ppq = 0.0;
};

// More cues than this in one block (an N-bar section shorter than a block) are dropped:
// the balls restart at the first ones only.
constexpr int kMaxCuesPerBlock = 8;

struct CueList {
  std::array<TransportCue, kMaxCuesPerBlock> items{};
  int count = 0;
  void clear() { count = 0; }
  bool push(const TransportCue& c) {
    if (count > 0 && items[static_cast<std::size_t>(count - 1)].sample == c.sample) {
      return false; // one cue per sample: the first one stands
    }
    if (count >= kMaxCuesPerBlock) {
      return false;
    }
    items[static_cast<std::size_t>(count++)] = c;
    return true;
  }
  const TransportCue* begin() const { return items.data(); }
  const TransportCue* end() const { return items.data() + count; }
};

// "Restart every": Off, 1, 2, 4, 8 bars (the host parameter's choices, in order).
inline constexpr std::array<int, 5> kRestartBarsChoices = {0, 1, 2, 4, 8};
inline int restart_bars_from_index(int index) {
  if (index < 0 || index >= static_cast<int>(kRestartBarsChoices.size())) {
    return 0;
  }
  return kRestartBarsChoices[static_cast<std::size_t>(index)];
}
inline int restart_bars_index(int bars) {
  for (std::size_t i = 0; i < kRestartBarsChoices.size(); ++i) {
    if (kRestartBarsChoices[i] == bars) {
      return static_cast<int>(i);
    }
  }
  return -1;
}

// A playing host's position may move this far (in quarter notes) from where Bounce expects
// it before Bounce calls it a jump: 1/64 of a beat (≈ 7.8 ms at 120 BPM). The expected
// position allows for the tempo changing anywhere inside the last block.
constexpr double kJumpToleranceQuarters = 1.0 / 64.0;
// Rounding slack at bar lines: 1e-7 quarters, far below a sample (4e-5 quarters at
// 120 BPM and 48 kHz; 1.7e-6 at 20 BPM and 192 kHz) and far above a host's rounding.
constexpr double kBarLineSlackQuarters = 1e-7;

class HostFollower {
public:
  // This block's cues, in sample order, while the host is in charge. `restart_bars` is
  // 0 (off) or the section length in bars.
  void plan(const HostPosition& pos, int n_samples, double sample_rate, int restart_bars,
            CueList& cues) noexcept;
  // The host is no longer in charge: the next plan() starts afresh (a playing host then
  // gives a Start at sample 0).
  void forget() noexcept { known_ = false; }
  bool playing() const noexcept { return known_ && playing_; }
  // The bar holding the block's first sample, from 1 (for the editor's status line).
  std::int64_t bar_number() const noexcept { return bar_number_; }

private:
  struct Grid {
    double ppq0 = 0.0;      // position at the block's first sample
    double per_sample = 0.0; // quarter notes per sample
    double bar_len = 4.0;
    double bar_origin = 0.0; // a bar line on the grid
    std::int64_t bar_index0 = 0; // its bar index, from 0
    int bars = 0;           // section length (0: off)
  };
  static std::int64_t floor_to_i64(double x) noexcept;
  static std::int64_t section_of(const Grid& g, double ppq) noexcept;
  static double ppq_at(const Grid& g, int sample, int wrap_sample, double loop_len) noexcept;

  bool known_ = false;
  bool playing_ = false;
  // Where the next block should start: last block's ppq0 (minus the loop length if it
  // wrapped), its length in samples and its tempo.
  double prev_base_ppq_ = 0.0;
  int prev_samples_ = 0;
  double prev_bpm_ = 0.0;
  double prev_rate_ = 0.0;
  int prev_bars_ = 0;
  std::int64_t section_ = 0; // N-bar section of the last sample planned
  std::int64_t bar_number_ = 0;
};

} // namespace bounce::plugin
