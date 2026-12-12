// SPDX-License-Identifier: GPL-3.0-only
#include "perf_log.hpp"

#include "PluginProcessor.hpp"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <ctime>

#if JUCE_WINDOWS
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace bounce::plugin {

namespace {
double nowSeconds() {
  return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch())
      .count();
}
} // namespace

std::uint64_t PerfLog::threadCpuNs() noexcept {
#if JUCE_MAC
  return clock_gettime_nsec_np(CLOCK_THREAD_CPUTIME_ID);
#elif JUCE_WINDOWS
  // Kernel + user time, in 100 ns units; Windows advances it by scheduler ticks (about
  // 15.6 ms), so single paints and blocks read 0 or a whole tick: only sums mean much there.
  FILETIME created{}, exited{}, kernel{}, user{};
  if (!GetThreadTimes(GetCurrentThread(), &created, &exited, &kernel, &user)) {
    return 0;
  }
  const auto ticks = [](const FILETIME& t) {
    return (static_cast<std::uint64_t>(t.dwHighDateTime) << 32) | t.dwLowDateTime;
  };
  return (ticks(kernel) + ticks(user)) * 100ull;
#else
  timespec ts{};
  clock_gettime(CLOCK_THREAD_CPUTIME_ID, &ts);
  return static_cast<std::uint64_t>(ts.tv_sec) * 1000000000ull +
         static_cast<std::uint64_t>(ts.tv_nsec);
#endif
}

std::unique_ptr<PerfLog> PerfLog::fromEnvironment(BounceAudioProcessor& proc) {
  const char* path = std::getenv("BOUNCE_PERF_LOG");
  if (path == nullptr || *path == '\0') {
    return nullptr;
  }
  std::FILE* f = std::fopen(path, "a");
  if (f == nullptr) {
    return nullptr;
  }
  return std::unique_ptr<PerfLog>(new PerfLog(proc, f, path));
}

PerfLog::PerfLog(BounceAudioProcessor& proc, std::FILE* f, std::string path)
    : proc_(proc), file_(f), path_(std::move(path)) {
  t_start_ = t_last_ = nowSeconds();
  thread_cpu_last_ = threadCpuNs();
  proc_.setBlockTiming(true);
  (void)proc_.takeBlockStats(); // start from a clean count
  std::fprintf(file_,
               "# bounce perf log: one line a second. audio: blocks, block size (samples), "
               "rate (Hz), budget (us), block CPU mean and max (us), block wall max (us), "
               "blocks over budget by CPU and by wall; message thread: busy (%% of the "
               "second), paints, paint CPU mean and max (ms), paints over 4 ms, frames, "
               "frame CPU mean and max (ms); editor scale\n"
               "t_s\tblocks\tsamples\trate\tbudget_us\tblk_cpu_mean_us\tblk_cpu_max_us\t"
               "blk_wall_max_us\tover_cpu\tover_wall\tmsg_busy_pct\tpaints\tpaint_mean_ms\t"
               "paint_max_ms\tpaints_over4\tframes\tframe_mean_ms\tframe_max_ms\tscale\n");
  std::fflush(file_);
  startTimer(1000);
}

PerfLog::~PerfLog() {
  stopTimer();
  proc_.setBlockTiming(false);
  std::fclose(file_);
}

void PerfLog::paintEnd() noexcept {
  if (paint_t0_ == 0) {
    return;
  }
  const std::uint64_t d = threadCpuNs() - paint_t0_;
  paint_t0_ = 0;
  ++paints_;
  paint_sum_ += d;
  paint_max_ = std::max(paint_max_, d);
  if (d > 4000000ull) {
    ++paints_over4_;
  }
}

void PerfLog::frameDone(std::uint64_t cpu_ns) noexcept {
  ++frames_;
  frame_sum_ += cpu_ns;
  frame_max_ = std::max(frame_max_, cpu_ns);
}

void PerfLog::timerCallback() {
  const double t = nowSeconds();
  const std::uint64_t cpu = threadCpuNs();
  const double wall = t - t_last_;
  const double busy = wall > 0.0 ? 100.0 * static_cast<double>(cpu - thread_cpu_last_) * 1e-9 / wall
                                 : 0.0;
  t_last_ = t;
  thread_cpu_last_ = cpu;

  const auto b = proc_.takeBlockStats();
  const double rate = proc_.getSampleRate();
  const double budget_us = rate > 0.0 ? 1e6 * b.last_samples / rate : 0.0;
  auto ms = [](std::uint64_t ns) { return static_cast<double>(ns) * 1e-6; };
  auto us = [](std::uint64_t ns) { return static_cast<double>(ns) * 1e-3; };
  std::fprintf(file_,
               "%.1f\t%llu\t%d\t%.0f\t%.1f\t%.1f\t%.1f\t%.1f\t%llu\t%llu\t%.1f\t%llu\t%.3f\t%.3f\t%llu"
               "\t%llu\t%.3f\t%.3f\t%.2f\n",
               t - t_start_, static_cast<unsigned long long>(b.blocks), b.last_samples, rate,
               budget_us, b.blocks > 0 ? us(b.cpu_ns_sum) / static_cast<double>(b.blocks) : 0.0,
               us(b.cpu_ns_max), us(b.wall_ns_max), static_cast<unsigned long long>(b.over_cpu),
               static_cast<unsigned long long>(b.over_wall), busy,
               static_cast<unsigned long long>(paints_),
               paints_ > 0 ? ms(paint_sum_) / static_cast<double>(paints_) : 0.0, ms(paint_max_),
               static_cast<unsigned long long>(paints_over4_),
               static_cast<unsigned long long>(frames_),
               frames_ > 0 ? ms(frame_sum_) / static_cast<double>(frames_) : 0.0, ms(frame_max_),
               scale_);
  std::fflush(file_);
  paints_ = paint_sum_ = paint_max_ = paints_over4_ = 0;
  frames_ = frame_sum_ = frame_max_ = 0;
}

} // namespace bounce::plugin
