// SPDX-License-Identifier: GPL-3.0-only
#include "host_transport.hpp"

#include <algorithm>
#include <limits>

namespace bounce::plugin {

std::int64_t HostFollower::floor_to_i64(double x) noexcept {
  if (!(x == x)) { // NaN
    return 0;
  }
  constexpr double kLimit = 4.0e15; // far beyond any song; keeps the cast defined
  const double f = std::floor(std::clamp(x, -kLimit, kLimit));
  return static_cast<std::int64_t>(f);
}

std::int64_t HostFollower::section_of(const Grid& g, double ppq) noexcept {
  if (g.bars <= 0) {
    return 0;
  }
  // A position a hair before a bar line counts as on it, so a line that falls on a sample
  // lands on that sample whatever rounding the host's position carries.
  const std::int64_t bar =
      g.bar_index0 + floor_to_i64((ppq + kBarLineSlackQuarters - g.bar_origin) / g.bar_len);
  // Floor division: bars before bar 1 (a count-in) belong to negative sections.
  const std::int64_t n = g.bars;
  std::int64_t q = bar / n;
  if ((bar % n) != 0 && ((bar < 0) != (n < 0))) {
    --q;
  }
  return q;
}

double HostFollower::ppq_at(const Grid& g, int sample, int wrap_sample, double loop_len) noexcept {
  const double base = (wrap_sample >= 0 && sample >= wrap_sample) ? g.ppq0 - loop_len : g.ppq0;
  return base + static_cast<double>(sample) * g.per_sample;
}

void HostFollower::plan(const HostPosition& pos, int n_samples, double sample_rate,
                        int restart_bars, CueList& cues) noexcept {
  cues.clear();
  if (n_samples <= 0 || !(sample_rate > 0.0)) {
    return;
  }

  // The bar grid. Bars are counted from the host's bar lines when it gives them, else
  // from position 0 in the current signature (a song whose signature changes earlier
  // on may then group its sections from another bar; the restarts still fall on bar lines
  // of the current signature).
  Grid g;
  g.ppq0 = pos.ppq;
  const double bpm = (std::isfinite(pos.bpm) && pos.bpm > 0.0) ? pos.bpm : 120.0;
  g.per_sample = bpm / (60.0 * sample_rate);
  const int num = pos.ts_numerator >= 1 ? pos.ts_numerator : 4;
  const int den = pos.ts_denominator >= 1 ? pos.ts_denominator : 4;
  g.bar_len = static_cast<double>(num) * 4.0 / static_cast<double>(den);
  if (pos.has_bar_start && std::isfinite(pos.bar_start_ppq)) {
    g.bar_origin = pos.bar_start_ppq;
    g.bar_index0 = floor_to_i64(pos.bar_start_ppq / g.bar_len + 0.5);
  } else {
    g.bar_index0 = floor_to_i64(pos.ppq / g.bar_len);
    g.bar_origin = static_cast<double>(g.bar_index0) * g.bar_len;
  }
  g.bars = restart_bars > 0 ? restart_bars : 0;

  if (!pos.playing) {
    if (known_ && playing_) {
      cues.push({0, CueKind::Stop, CueReason::Transport});
    }
    known_ = true;
    playing_ = false;
    bar_number_ = g.bar_index0 + floor_to_i64((pos.ppq - g.bar_origin) / g.bar_len) + 1;
    return;
  }

  // A loop that wraps inside this block: the host plays the loop's start from `wrap` on.
  int wrap = -1;
  double loop_len = 0.0;
  if (pos.looping && std::isfinite(pos.loop_start_ppq) && std::isfinite(pos.loop_end_ppq) &&
      pos.loop_end_ppq > pos.loop_start_ppq && pos.ppq < pos.loop_end_ppq) {
    const double to_end = (pos.loop_end_ppq - pos.ppq) / g.per_sample;
    // A loop end that rounds to this block's end belongs to the next block (a host that
    // cuts its blocks at the loop's end reports the wrap there).
    if (to_end < static_cast<double>(n_samples) - 0.5) {
      wrap = static_cast<int>(std::max(0.0, std::round(to_end)));
      loop_len = pos.loop_end_ppq - pos.loop_start_ppq;
    }
  }

  bool cue_at_0 = false;
  if (!known_ || !playing_) {
    cues.push({0, CueKind::Start, CueReason::Transport, ppq_at(g, 0, wrap, loop_len)});
    cue_at_0 = true;
  } else {
    // Where this block should start, allowing the tempo to have changed anywhere in the
    // last one (between its tempo and this block's).
    const double k_prev = prev_bpm_ / (60.0 * prev_rate_);
    const double k_now = bpm / (60.0 * prev_rate_);
    const double span = static_cast<double>(prev_samples_);
    const double lo = prev_base_ppq_ + span * std::min(k_prev, k_now) - kJumpToleranceQuarters;
    const double hi = prev_base_ppq_ + span * std::max(k_prev, k_now) + kJumpToleranceQuarters;
    if (!(pos.ppq >= lo && pos.ppq <= hi)) {
      const bool to_loop_start = pos.looping &&
                                 std::abs(pos.ppq - pos.loop_start_ppq) <= kJumpToleranceQuarters;
      cues.push({0, CueKind::Restart, to_loop_start ? CueReason::Loop : CueReason::Jump,
                 ppq_at(g, 0, wrap, loop_len)});
      cue_at_0 = true;
    }
  }
  if (wrap == 0) {
    cues.push({0, CueKind::Restart, CueReason::Loop, ppq_at(g, 0, wrap, loop_len)});
    cue_at_0 = true;
  }

  if (cue_at_0 || g.bars != prev_bars_) {
    section_ = section_of(g, ppq_at(g, 0, wrap, loop_len));
  }

  if (g.bars > 0) {
    if (!cue_at_0) {
      const std::int64_t s0 = section_of(g, ppq_at(g, 0, wrap, loop_len));
      if (s0 > section_) {
        cues.push({0, CueKind::Restart, CueReason::Bars, ppq_at(g, 0, wrap, loop_len)});
        section_ = s0;
      }
    }
    // Section starts inside the block, region by region (before and after a wrap).
    const int region_starts[2] = {0, wrap > 0 ? wrap : n_samples};
    const int region_ends[2] = {wrap > 0 ? wrap : n_samples, n_samples};
    for (int r = 0; r < 2; ++r) {
      const int a = region_starts[r];
      const int b = region_ends[r];
      if (a >= b) {
        continue;
      }
      if (r == 1) {
        cues.push({a, CueKind::Restart, CueReason::Loop, ppq_at(g, a, wrap, loop_len)});
        section_ = section_of(g, ppq_at(g, a, wrap, loop_len));
      }
      const double base = ppq_at(g, 0, (wrap >= 0 && a >= wrap) ? 0 : -1, loop_len);
      for (int guard = 0; guard < kMaxCuesPerBlock; ++guard) {
        const std::int64_t target_bar = (section_ + 1) * g.bars;
        const double p = g.bar_origin + static_cast<double>(target_bar - g.bar_index0) * g.bar_len;
        const double sd = std::ceil((p - base) / g.per_sample);
        if (!(sd < static_cast<double>(b))) {
          break;
        }
        int s = std::max(a + 1, static_cast<int>(std::max(sd, 0.0)));
        // The cue goes on the first sample of the new section, as section_of() sees it.
        for (int i = 0; i < 4 && s > a + 1 &&
                        section_of(g, ppq_at(g, s - 1, wrap, loop_len)) > section_;
             ++i) {
          --s;
        }
        for (int i = 0; i < 4 && s < b && section_of(g, ppq_at(g, s, wrap, loop_len)) <= section_;
             ++i) {
          ++s;
        }
        if (s >= b) {
          break;
        }
        const std::int64_t sec = section_of(g, ppq_at(g, s, wrap, loop_len));
        if (sec <= section_) {
          break;
        }
        cues.push({s, CueKind::Restart, CueReason::Bars, ppq_at(g, s, wrap, loop_len)});
        section_ = sec;
      }
    }
  } else if (wrap > 0) {
    cues.push({wrap, CueKind::Restart, CueReason::Loop, ppq_at(g, wrap, wrap, loop_len)});
  }

  const double ppq0 = ppq_at(g, 0, wrap, loop_len);
  bar_number_ = g.bar_index0 + floor_to_i64((ppq0 - g.bar_origin) / g.bar_len) + 1;
  prev_base_ppq_ = wrap >= 0 ? pos.ppq - loop_len : pos.ppq;
  prev_samples_ = n_samples;
  prev_bpm_ = bpm;
  prev_rate_ = sample_rate;
  prev_bars_ = g.bars;
  known_ = true;
  playing_ = true;
}

} // namespace bounce::plugin
