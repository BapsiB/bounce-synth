// SPDX-License-Identifier: GPL-3.0-only
// B1.5: CPU budget of the audio path. Runs RtEngine::process() (what processBlock calls)
// over 100 balls for every buffer size 32–1024 at 44.1, 48 and 96 kHz and reports the
// cost of a block against its real-time budget (block / rate).
//
// Two clocks per block: the thread's CPU time (what the block costs; preemption by the OS
// does not count) and the wall clock (what a host would see, preemption included). The
// verdict uses the CPU time; the wall clock is printed beside it.
//
//   bounce-plugin-cpu [seconds-per-config=120] [setup=bowl|flat|restart|gravity|all]

#include "collision_midi.hpp"
#include "live_playback.hpp"
#include "rt_engine.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <string>
#include <vector>

namespace {

using bounce::plugin::LiveSetup;

// The smoke's trap setup: 100 balls over a bowl whose rim (y = 9) is above the drop line
// (y = 7), so every ball stays in for the whole run.
LiveSetup make_bowl_setup() {
  auto setup = bounce::plugin::make_default_live_setup();
  setup.curve.segments[0].control[0] = {-6.0, 9.0};
  setup.curve.segments[1].control[2] = {6.0, 9.0};
  setup.line_count = 100;
  bounce::plugin::regenerate_line_balls(setup);
  bounce::plugin::sync_shared_controls(setup);
  bounce::plugin::recompute_domain(setup);
  return setup;
}

// The default line with 100 balls: balls leave over the edges, so the load falls with time.
LiveSetup make_default_100() {
  auto setup = bounce::plugin::make_default_live_setup();
  setup.line_count = 100;
  bounce::plugin::regenerate_line_balls(setup);
  bounce::plugin::sync_shared_controls(setup);
  bounce::plugin::recompute_domain(setup);
  return setup;
}

double thread_cpu_us() {
  return static_cast<double>(clock_gettime_nsec_np(CLOCK_THREAD_CPUTIME_ID)) * 1e-3;
}

struct Result {
  long blocks = 0;
  double budget_us = 0.0;
  double mean_us = 0.0;
  double p999_us = 0.0;
  double worst_cpu_us = 0.0;
  double worst_wall_us = 0.0;
  int worst_contacts = 0;   // contacts in the block that cost worst_cpu_us
  int max_contacts = 0;     // most contacts in any block
  double max_contact_block_us = 0.0;
  long collisions = 0;
  long note_on = 0;
  long over_budget = 0;     // blocks whose CPU time exceeded the budget
  std::uint64_t hash = 1469598103934665603ull;
};

void fnv(std::uint64_t& h, const void* data, std::size_t n) {
  const auto* p = static_cast<const unsigned char*>(data);
  for (std::size_t i = 0; i < n; ++i) {
    h ^= p[i];
    h *= 1099511628211ull;
  }
}

// Host parameters for the automated cases, changed by the bench between blocks.
class BenchParams : public bounce::plugin::RtParamSource {
public:
  bounce::plugin::RtParamValues v{};
  bounce::plugin::RtParamValues read() const noexcept override { return v; }
};

enum class Mode { Plain, Restarts, GravitySweep };

Result run(const LiveSetup& setup, double seconds, int block, double sr, Mode mode) {
  Result r{};
  bounce::plugin::RtEngine engine(setup);
  BenchParams params;
  params.v.gravity = setup.gravity;
  params.v.ball_count = static_cast<int>(setup.balls.size());
  params.v.run = true;
  params.v.follow_host = false;
  if (mode != Mode::Plain) {
    engine.bind_params(&params);
  }
  engine.load(setup, true);
  const long restart_every = static_cast<long>(std::llround(2.0 * sr / block)); // ≈ 2 s
  static bounce::plugin::MidiEmitBuffer emits;
  static bounce::plugin::DisplaySnapshot shown;
  const long n_blocks = static_cast<long>(std::llround(seconds * sr / block));
  std::vector<float> cpu(static_cast<std::size_t>(n_blocks));
  r.budget_us = 1e6 * block / sr;
  int prev_collisions = 0;
  long total_collisions = 0;
  double total = 0.0;
  for (long b = 0; b < n_blocks; ++b) {
    if (mode == Mode::Restarts) {
      // Run off for one block every ≈ 2 s, then on: a restart from rest on the audio thread.
      params.v.run = (b % restart_every) != restart_every - 1;
    } else if (mode == Mode::GravitySweep) {
      // Gravity moves at every block (a host automating it): 8 → 14 → 8 over 4 s.
      const double ph = std::fmod(static_cast<double>(b) * block / sr, 4.0) / 2.0;
      params.v.gravity = 8.0 + 6.0 * (ph < 1.0 ? ph : 2.0 - ph);
    }
    const auto w0 = std::chrono::steady_clock::now();
    const double c0 = thread_cpu_us();
    engine.process(block, sr, emits);
    const double c1 = thread_cpu_us();
    const auto w1 = std::chrono::steady_clock::now();
    const double us = c1 - c0;
    const double wall = std::chrono::duration<double, std::micro>(w1 - w0).count();
    engine.read_display(shown); // outside the timed span (the editor's side)
    // A restart sets the count back to 0: then the block's contacts are the new count.
    const int contacts = shown.collision_count >= prev_collisions
                             ? shown.collision_count - prev_collisions
                             : shown.collision_count;
    prev_collisions = shown.collision_count;
    total_collisions += contacts;
    cpu[static_cast<std::size_t>(b)] = static_cast<float>(us);
    total += us;
    if (us > r.worst_cpu_us) {
      r.worst_cpu_us = us;
      r.worst_contacts = contacts;
    }
    r.worst_wall_us = std::max(r.worst_wall_us, wall);
    if (contacts > r.max_contacts || (contacts == r.max_contacts && us > r.max_contact_block_us)) {
      r.max_contacts = contacts;
      r.max_contact_block_us = us;
    }
    if (us > r.budget_us) {
      ++r.over_budget;
    }
    for (const auto& e : emits) {
      fnv(r.hash, &b, sizeof(b));
      fnv(r.hash, &e.kind, sizeof(e.kind));
      fnv(r.hash, &e.pitch, sizeof(e.pitch));
      fnv(r.hash, &e.sample_offset, sizeof(e.sample_offset));
      fnv(r.hash, &e.t, sizeof(e.t));
      if (e.kind == bounce::plugin::MidiEmitKind::NoteOn) {
        ++r.note_on;
      }
    }
  }
  r.blocks = n_blocks;
  r.collisions = total_collisions;
  r.mean_us = n_blocks > 0 ? total / static_cast<double>(n_blocks) : 0.0;
  if (n_blocks > 0) {
    const auto k = static_cast<std::size_t>(std::floor(0.999 * static_cast<double>(n_blocks - 1)));
    std::nth_element(cpu.begin(), cpu.begin() + static_cast<long>(k), cpu.end());
    r.p999_us = cpu[k];
  }
  return r;
}

} // namespace

int main(int argc, char** argv) {
  const double seconds = argc > 1 ? std::atof(argv[1]) : 120.0;
  const std::string which = argc > 2 ? argv[2] : "all";
  struct Named {
    const char* name;
    LiveSetup setup;
    Mode mode;
  };
  std::vector<Named> setups;
  if (which == "bowl" || which == "all") {
    setups.push_back({"bowl100", make_bowl_setup(), Mode::Plain});
  }
  if (which == "flat" || which == "all") {
    setups.push_back({"default100", make_default_100(), Mode::Plain});
  }
  if (which == "restart" || which == "all") {
    setups.push_back({"restart2s", make_bowl_setup(), Mode::Restarts});
  }
  if (which == "gravity" || which == "all") {
    setups.push_back({"gsweep", make_bowl_setup(), Mode::GravitySweep});
  }
  const double rates[] = {44100.0, 48000.0, 96000.0};
  const int blocks[] = {32, 64, 128, 256, 512, 1024};

  std::printf("cpu: %g s per config, RtEngine::process, thread CPU time per block (wall clock beside)\n",
              seconds);
  std::printf("%-10s %6s %5s %8s %8s %8s %9s %9s %7s %6s %8s %8s %9s\n", "setup", "rate", "block",
              "budget", "mean", "p99.9", "worst", "worst%", "w.hits", "maxhit", "maxhit_us",
              "wall", "over");
  double worst_ratio = 0.0;
  for (const auto& s : setups) {
    for (double sr : rates) {
      for (int block : blocks) {
        const Result r = run(s.setup, seconds, block, sr, s.mode);
        const double ratio = r.worst_cpu_us / r.budget_us;
        worst_ratio = std::max(worst_ratio, ratio);
        std::printf("%-10s %6.0f %5d %8.1f %8.2f %8.1f %9.1f %8.1f%% %7d %6d %8.1f %8.1f %9ld\n",
                    s.name, sr, block, r.budget_us, r.mean_us, r.p999_us, r.worst_cpu_us,
                    100.0 * ratio, r.worst_contacts, r.max_contacts, r.max_contact_block_us,
                    r.worst_wall_us, r.over_budget);
        std::printf("  %s %g/%d: collisions=%ld note_on=%ld hash=%016llx\n", s.name, sr, block,
                    r.collisions, r.note_on, static_cast<unsigned long long>(r.hash));
        std::fflush(stdout);
      }
    }
  }
  std::printf("cpu: worst block / budget = %.1f%% -> %s\n", 100.0 * worst_ratio,
              worst_ratio < 1.0 ? "UNDER BUDGET" : "OVER BUDGET");
  return worst_ratio < 1.0 ? 0 : 1;
}
