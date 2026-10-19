// SPDX-License-Identifier: GPL-3.0-only
// B1.5: solving contacts ahead (LivePlayback::presolve, called by RtEngine after each
// segment) must change no event, whatever the budget, the block size, the setup or a
// gravity change in the middle; and it must actually take work off the contacts.
#include "plugin_test_util.hpp"

#include "rt_engine.hpp"

#include <doctest/doctest.h>

#include <random>
#include <string>
#include <vector>

using bounce::core::events::CollisionEvent;
using bounce::plugin::LivePlayback;
using bounce::plugin::LiveSetup;
using bounce::plugin::test::same_event;

namespace {

// Plays `seconds` in blocks of `block` s, calling presolve(budget) after each block when
// budget > 0. Gravity is set to `g2` at `t_switch` (never when t_switch < 0) and, when
// `wobble`, moved a little at every block from then on.
std::vector<CollisionEvent> play(LivePlayback& pb, const LiveSetup& setup, double seconds,
                                 double block, int budget, double t_switch, double g2,
                                 bool wobble) {
  pb.reset(setup);
  std::vector<CollisionEvent> out;
  const long n = static_cast<long>(seconds / block);
  for (long b = 1; b <= n; ++b) {
    const double t = static_cast<double>(b) * block;
    if (t_switch >= 0.0 && t >= t_switch) {
      pb.set_gravity(wobble ? g2 + 0.01 * static_cast<double>(b % 7) : g2);
    }
    pb.clear_diag_events();
    pb.advance_to(t);
    for (const auto& e : pb.diag_events()) {
      out.push_back(e);
    }
    if (budget > 0) {
      pb.presolve(budget);
    }
  }
  return out;
}

bool same_events(const std::vector<CollisionEvent>& a, const std::vector<CollisionEvent>& b,
                 std::string& why) {
  if (a.size() != b.size()) {
    why = "count " + std::to_string(a.size()) + " vs " + std::to_string(b.size());
    return false;
  }
  for (std::size_t i = 0; i < a.size(); ++i) {
    if (!same_event(a[i], b[i])) {
      why = "event " + std::to_string(i);
      return false;
    }
  }
  return true;
}

} // namespace

TEST_CASE("B1.5 presolve changes no event: 100-ball bowl, budgets and block sizes") {
  const auto setup = bounce::plugin::test::make_bowl(100, 9.0);
  static LivePlayback ref;
  static LivePlayback ahead;
  for (double block : {32.0 / 96000.0, 32.0 / 48000.0, 512.0 / 44100.0}) {
    const auto a = play(ref, setup, 20.0, block, 0, -1.0, 0.0, false);
    for (int budget : {1, 3, 100}) {
      const auto b = play(ahead, setup, 20.0, block, budget, -1.0, 0.0, false);
      std::string why;
      const bool same = same_events(a, b, why);
      MESSAGE("block " << block * 1e3 << " ms, budget " << budget << ": events=" << a.size()
                       << " solved ahead=" << ahead.presolve_hits()
                       << " inline=" << ahead.inline_solves()
                       << std::string(same ? " identical" : " DIFFER ") << why);
      CHECK(same);
      CHECK(ahead.presolve_hits() > 0);
    }
  }
}

TEST_CASE("B1.5 presolve changes no event: gravity changed once, and moved at every block") {
  const auto setup = bounce::plugin::test::make_bowl(40, 9.0);
  static LivePlayback ref;
  static LivePlayback ahead;
  for (bool wobble : {false, true}) {
    const auto a = play(ref, setup, 20.0, 64.0 / 48000.0, 0, 7.3, 14.0, wobble);
    const auto b = play(ahead, setup, 20.0, 64.0 / 48000.0, 2, 7.3, 14.0, wobble);
    std::string why;
    const bool same = same_events(a, b, why);
    MESSAGE(std::string(wobble ? "gravity moved every block" : "gravity changed once")
            << ": events=" << a.size() << " solved ahead=" << ahead.presolve_hits()
            << " inline=" << ahead.inline_solves()
            << std::string(same ? " identical" : " DIFFER ") << why);
    CHECK(same);
    CHECK(a.size() > 100);
  }
}

TEST_CASE("B1.5 presolve changes no event: random setups") {
  std::mt19937_64 rng(1505);
  std::uniform_real_distribution<double> u(0.0, 1.0);
  static LivePlayback ref;
  static LivePlayback ahead;
  int identical = 0;
  for (int k = 0; k < 16; ++k) {
    const int n = 1 + static_cast<int>(u(rng) * 8.0);
    const auto setup = bounce::plugin::test::random_live_setup(rng, n);
    const double block = (16.0 + u(rng) * 2000.0) / 48000.0;
    const int budget = 1 + static_cast<int>(u(rng) * 4.0);
    const double t_switch = u(rng) < 0.5 ? -1.0 : u(rng) * 8.0;
    const double g2 = 5.0 + 10.0 * u(rng);
    const auto a = play(ref, setup, 10.0, block, 0, t_switch, g2, false);
    const auto b = play(ahead, setup, 10.0, block, budget, t_switch, g2, false);
    std::string why;
    if (same_events(a, b, why)) {
      ++identical;
    } else {
      MESSAGE("random setup " << k << " differs: " << why);
    }
  }
  CHECK(identical == 16);
}
