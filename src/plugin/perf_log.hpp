// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <juce_events/juce_events.h>

#include <cstdint>
#include <cstdio>
#include <memory>
#include <string>

namespace bounce::plugin {

class BounceAudioProcessor;

// B1.7: the editor's and the audio thread's costs where Bounce really runs (a host, the
// Standalone), written once a second as tab-separated lines. Off unless the environment
// variable BOUNCE_PERF_LOG names a file when the editor opens (launch the host from a shell:
//   BOUNCE_PERF_LOG=/tmp/bounce-perf.tsv /Applications/REAPER.app/Contents/MacOS/REAPER).
// Off, it costs nothing but a pointer test; on, the audio thread reads two clocks a block
// (no allocation, no lock) and the message thread writes the file here, once a second.
// Display and measurement only: the MIDI is unchanged.
class PerfLog final : private juce::Timer {
public:
  // nullptr unless BOUNCE_PERF_LOG is set and its file opens.
  static std::unique_ptr<PerfLog> fromEnvironment(BounceAudioProcessor& proc);
  ~PerfLog() override;

  // The current thread's CPU time, in nanoseconds (macOS: the thread's own clock).
  static std::uint64_t threadCpuNs() noexcept;

  // Message thread: a paint of the whole editor (its paint to its paintOverChildren) and a
  // vblank frame of the canvas.
  void paintBegin() noexcept { paint_t0_ = threadCpuNs(); }
  void paintEnd() noexcept;
  void frameDone(std::uint64_t cpu_ns) noexcept;
  void setScale(double s) noexcept { scale_ = s; }

private:
  PerfLog(BounceAudioProcessor& proc, std::FILE* f, std::string path);
  void timerCallback() override;

  BounceAudioProcessor& proc_;
  std::FILE* file_;
  std::string path_;
  double scale_ = 1.0;
  double t_start_ = 0.0;
  double t_last_ = 0.0;
  std::uint64_t thread_cpu_last_ = 0;
  std::uint64_t paint_t0_ = 0;
  std::uint64_t paints_ = 0, paint_sum_ = 0, paint_max_ = 0, paints_over4_ = 0;
  std::uint64_t frames_ = 0, frame_sum_ = 0, frame_max_ = 0;
};

} // namespace bounce::plugin
