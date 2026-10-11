// SPDX-License-Identifier: GPL-3.0-only
// Headless smoke for C-003-T1: live MIDI emit + T4/T5 peer snaps + format artefacts.
#include "collision_midi.hpp"
#include "live_playback.hpp"
#include "rt_engine.hpp"
#include "rt_trap.h"

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace {

bool file_exists(const std::string& path) {
  std::ifstream f(path);
  return f.good();
}

void print_line_sample(const bounce::plugin::LiveSetup& setup, int max_print) {
  std::cout << "line: count=" << setup.line_count << " balls=" << setup.balls.size()
            << " p0=(" << setup.line_p0.x << "," << setup.line_p0.y << ") p1=("
            << setup.line_p1.x << "," << setup.line_p1.y << ")\n";
  const int n = static_cast<int>(setup.balls.size());
  const int show = n < max_print ? n : max_print;
  for (int i = 0; i < show; ++i) {
    const auto& b = setup.balls[static_cast<std::size_t>(i)];
    std::cout << "  ball[" << b.ball_id << "]=(" << b.init.x0 << "," << b.init.y0 << ") e="
              << b.restitution << " v=(" << b.init.vx << "," << b.init.vy << ")\n";
  }
  if (n > show) {
    const auto& last = setup.balls.back();
    std::cout << "  ... ball[" << last.ball_id << "]=(" << last.init.x0 << "," << last.init.y0
              << ")\n";
  }
}

bool assert_even_spacing(const bounce::plugin::LiveSetup& setup) {
  const int n = setup.line_count;
  if (static_cast<int>(setup.balls.size()) != n) {
    std::cerr << "line: FAIL size mismatch balls=" << setup.balls.size() << " count=" << n
              << '\n';
    return false;
  }
  for (int i = 0; i < n; ++i) {
    const double t = (n == 1) ? 0.5 : static_cast<double>(i) / static_cast<double>(n - 1);
    const double ex = (1.0 - t) * setup.line_p0.x + t * setup.line_p1.x;
    const double ey = (1.0 - t) * setup.line_p0.y + t * setup.line_p1.y;
    const auto& b = setup.balls[static_cast<std::size_t>(i)];
    if (b.ball_id != i || std::abs(b.init.x0 - ex) > 1e-12 || std::abs(b.init.y0 - ey) > 1e-12) {
      std::cerr << "line: FAIL placement i=" << i << " got=(" << b.init.x0 << "," << b.init.y0
                << ") expect=(" << ex << "," << ey << ")\n";
      return false;
    }
  }
  return true;
}

void print_default_controls(const bounce::plugin::LiveSetup& setup) {
  std::cout << "default_controls:\n";
  for (std::size_t si = 0; si < setup.curve.segments.size(); ++si) {
    const auto& seg = setup.curve.segments[si];
    std::cout << "  segment" << si << ":";
    for (int c = 0; c < 3; ++c) {
      std::cout << " (" << seg.control[static_cast<std::size_t>(c)].x << ", "
                << seg.control[static_cast<std::size_t>(c)].y << ")";
    }
    std::cout << '\n';
  }
  std::cout << "  line: (" << setup.line_p0.x << ", " << setup.line_p0.y << ") -> ("
            << setup.line_p1.x << ", " << setup.line_p1.y << ")\n";
  std::cout << "  viewport_x: -6.5 .. 6.5\n";
}

// ---------------------------------------------------------------------------------
// B1.1: the audio path under the real-time trap.

void print_trap_hits(const char* what) {
  std::cout << "rt_trap: " << what << " alloc=" << bounce_rt_trap_alloc_hits()
            << " lock=" << bounce_rt_trap_lock_hits() << " io=" << bounce_rt_trap_io_hits();
  for (int i = 0; i < 16; ++i) {
    if (const char* name = bounce_rt_trap_caught(i)) {
      std::cout << (i == 0 ? " caught=" : ",") << name;
    }
  }
  std::cout << '\n';
}

long trap_total() {
  return bounce_rt_trap_alloc_hits() + bounce_rt_trap_lock_hits() + bounce_rt_trap_io_hits();
}

// 100 balls on the default line over a bowl whose rim (y = 9) is above the drop line
// (y = 7): elastic bounces keep every ball inside for the whole run.
bounce::plugin::LiveSetup make_trap_setup() {
  auto setup = bounce::plugin::make_default_live_setup();
  setup.curve.segments[0].control[0] = {-6.0, 9.0};
  setup.curve.segments[1].control[2] = {6.0, 9.0};
  setup.line_count = 100;
  bounce::plugin::regenerate_line_balls(setup);
  bounce::plugin::sync_shared_controls(setup);
  bounce::plugin::recompute_domain(setup);
  return setup;
}

struct TrapRunResult {
  std::uint64_t hash = 1469598103934665603ull; // FNV-1a over every emit
  long blocks = 0;
  long note_on = 0;
  long note_off = 0;
  int balls_heard_last_10s = 0;
  double worst_block_us = 0.0;
  double mean_block_us = 0.0;
  long trap_hits = 0;
  int note_overflow = 0;
};

void fnv(std::uint64_t& h, const void* data, std::size_t n) {
  const auto* p = static_cast<const unsigned char*>(data);
  for (std::size_t i = 0; i < n; ++i) {
    h ^= p[i];
    h *= 1099511628211ull;
  }
}

// One continuous run: `seconds` of audio in `block`-sample blocks at `sr`, the trap armed
// on this thread for the whole loop (the loop body itself must stay allocation-free).
TrapRunResult run_trapped(const bounce::plugin::LiveSetup& setup, double seconds, int block,
                          double sr, bool timed) {
  TrapRunResult r{};
  bounce::plugin::RtEngine engine(setup);
  engine.load(setup, true);
  static bounce::plugin::MidiEmitBuffer emits; // 40 KB: keep it off the stack
  std::vector<double> last_note_t(bounce::plugin::kMaxLiveBalls, -1.0);
  const long n_blocks = static_cast<long>(std::llround(seconds * sr / block));
  double total_us = 0.0;

  bounce_rt_trap_reset();
  bounce_rt_trap_arm();
  for (long b = 0; b < n_blocks; ++b) {
    std::chrono::steady_clock::time_point t0;
    if (timed) {
      t0 = std::chrono::steady_clock::now();
    }
    engine.process(block, sr, emits);
    if (timed) {
      const double us =
          std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - t0).count();
      total_us += us;
      if (us > r.worst_block_us) {
        r.worst_block_us = us;
      }
    }
    for (const auto& e : emits) {
      fnv(r.hash, &b, sizeof(b));
      fnv(r.hash, &e.kind, sizeof(e.kind));
      fnv(r.hash, &e.pitch, sizeof(e.pitch));
      fnv(r.hash, &e.velocity, sizeof(e.velocity));
      fnv(r.hash, &e.channel, sizeof(e.channel));
      fnv(r.hash, &e.sample_offset, sizeof(e.sample_offset));
      fnv(r.hash, &e.ball_id, sizeof(e.ball_id));
      fnv(r.hash, &e.t, sizeof(e.t));
      if (e.kind == bounce::plugin::MidiEmitKind::NoteOn) {
        ++r.note_on;
        if (e.ball_id >= 0 && e.ball_id < bounce::plugin::kMaxLiveBalls) {
          last_note_t[static_cast<std::size_t>(e.ball_id)] = e.t;
        }
      } else {
        ++r.note_off;
      }
    }
  }
  bounce_rt_trap_disarm();
  r.trap_hits = trap_total();
  r.blocks = n_blocks;
  r.mean_block_us = n_blocks > 0 ? total_us / static_cast<double>(n_blocks) : 0.0;
  for (double t : last_note_t) {
    if (t >= seconds - 10.0) {
      ++r.balls_heard_last_10s;
    }
  }
  return r;
}

// Hand-over under load: a control thread keeps publishing loads and pauses while this
// (armed) thread processes blocks. Returns the trap hits on the audio side.
long run_handover_stress(const bounce::plugin::LiveSetup& setup, int& last_serial_seen,
                         int& published, int& programs_left) {
  last_serial_seen = 0;
  published = 0;
  long hits = 0;
  {
    bounce::plugin::RtEngine engine(setup);
    static bounce::plugin::MidiEmitBuffer emits;
    static bounce::plugin::DisplaySnapshot shown;
    std::atomic<bool> stop{false};
    std::atomic<int> published_count{0};
    std::thread control([&] {
      auto variant = setup;
      int i = 0;
      while (!stop.load()) {
        variant.gravity = 8.0 + static_cast<double>(i % 7);
        variant.line_count = 1 + (i * 37) % 100;
        bounce::plugin::regenerate_line_balls(variant);
        switch (i % 4) {
        case 0: engine.load(variant, true); break;
        case 1: engine.pause(); break;
        case 2: engine.load(variant, false); break;
        default: engine.load(variant, true); break;
        }
        engine.read_display(shown);
        published_count.fetch_add(1);
        ++i;
        std::this_thread::sleep_for(std::chrono::microseconds(200));
      }
    });

    const auto t_end = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    bounce_rt_trap_reset();
    bounce_rt_trap_arm();
    while (std::chrono::steady_clock::now() < t_end) {
      for (int k = 0; k < 64; ++k) {
        engine.process(32, 48000.0, emits);
      }
    }
    bounce_rt_trap_disarm();
    hits = trap_total();
    stop.store(true);
    control.join();
    published = published_count.load();
    // One more block takes the last command; the display then shows its serial.
    engine.process(32, 48000.0, emits);
    last_serial_seen = engine.read_display(shown) ? static_cast<int>(shown.serial) : 0;
    engine.collect_garbage();
  }
  programs_left = bounce::plugin::RtProgram::instances();
  return hits;
}

// Returns 0 when clean, else a smoke exit code (40–45).
int rt_trap_smoke() {
  if (!bounce_rt_trap_available()) {
    std::cout << "rt_trap: unavailable on this platform (macOS only); skipped\n";
    return 0;
  }

  // Positive control: the trap must see a real allocation and a real lock.
  {
    void* (*volatile do_malloc)(std::size_t) = &std::malloc;
    void (*volatile do_free)(void*) = &std::free;
    std::mutex m;
    bounce_rt_trap_reset();
    bounce_rt_trap_arm();
    void* p = do_malloc(64);
    do_free(p);
    m.lock();
    m.unlock();
    bounce_rt_trap_disarm();
    print_trap_hits("control (expect alloc>=2 lock>=1)");
    if (bounce_rt_trap_alloc_hits() < 2 || bounce_rt_trap_lock_hits() < 1) {
      std::cerr << "rt_trap: FAIL trap did not fire on a deliberate malloc/free/lock\n";
      return 40;
    }
  }

  // Main run: 100 balls x 10 min at 32-sample blocks, 48 kHz, trap armed throughout.
  constexpr double kSeconds = 600.0;
  constexpr int kBlock = 32;
  constexpr double kSr = 48000.0;
  const auto setup = make_trap_setup();
  std::cout << "rt_trap: run balls=" << setup.balls.size() << " seconds=" << kSeconds
            << " block=" << kBlock << " sr=" << kSr << " (bowl rim y=9 above line y=7)\n";
  const auto wall0 = std::chrono::steady_clock::now();
  const auto a = run_trapped(setup, kSeconds, kBlock, kSr, true);
  const double wall_s =
      std::chrono::duration<double>(std::chrono::steady_clock::now() - wall0).count();
  print_trap_hits("run A");
  std::cout << "rt_trap: run A blocks=" << a.blocks << " note_on=" << a.note_on
            << " note_off=" << a.note_off << " balls_heard_last_10s=" << a.balls_heard_last_10s
            << " hash=" << std::hex << a.hash << std::dec << " wall_s=" << wall_s << '\n';
  std::cout << "rt_trap: run A block_us mean=" << a.mean_block_us << " worst=" << a.worst_block_us
            << " (budget at 32/48k = " << (1e6 * kBlock / kSr) << ")\n";
  if (a.trap_hits != 0) {
    std::cerr << "rt_trap: FAIL audio path allocated/locked/did I/O " << a.trap_hits << " times\n";
    return 41;
  }

  // Same setup, same blocks: bit-identical MIDI (determinism promise).
  const auto b = run_trapped(setup, kSeconds, kBlock, kSr, false);
  print_trap_hits("run B");
  std::cout << "rt_trap: run B note_on=" << b.note_on << " hash=" << std::hex << b.hash
            << std::dec << (b.hash == a.hash ? " SAME" : " DIFFERENT") << '\n';
  if (b.trap_hits != 0) {
    std::cerr << "rt_trap: FAIL run B trap hits " << b.trap_hits << '\n';
    return 42;
  }
  if (b.hash != a.hash || b.note_on != a.note_on || b.note_off != a.note_off) {
    std::cerr << "rt_trap: FAIL two identical runs gave different MIDI\n";
    return 43;
  }

  // Hand-over: commands published from another thread while the audio side runs.
  int last_serial_seen = 0;
  int published = 0;
  int programs_left = 0;
  const long hits = run_handover_stress(setup, last_serial_seen, published, programs_left);
  print_trap_hits("handover");
  std::cout << "rt_trap: handover published=" << published
            << " last_serial_seen=" << last_serial_seen
            << " programs_left=" << programs_left << '\n';
  if (hits != 0) {
    std::cerr << "rt_trap: FAIL hand-over path trap hits " << hits << '\n';
    return 44;
  }
  if (programs_left != 0 || published < 10 || last_serial_seen != published) {
    std::cerr << "rt_trap: FAIL programs leaked, too few commands, or the last one not taken\n";
    return 45;
  }
  std::cout << "rt_trap: OK\n";
  return 0;
}

} // namespace

int main(int argc, char** argv) {
  std::string out_path = "docs/03_TRACKS/C-004_plugin_shell/reports/smoke_setup.json";
  std::string artefacts_root = "build/default/src/plugin/BouncePlugin_artefacts/Release";
  for (int i = 1; i < argc; ++i) {
    const std::string a = argv[i];
    if (a == "--out" && i + 1 < argc) {
      out_path = argv[++i];
    } else if (a == "--artefacts" && i + 1 < argc) {
      artefacts_root = argv[++i];
    }
  }

  // Fresh default (symmetric about x=0) — do not mutate before control dump.
  auto setup = bounce::plugin::make_default_live_setup();
  bounce::plugin::recompute_domain(setup);
  print_default_controls(setup);

  // --- C-004-T4: fixed center + guide does not drift ---
  const double x_center = bounce::plugin::curve_center_x(setup);
  std::cout << "center: x_center=" << x_center << '\n';
  if (x_center != 0.0) {
    std::cerr << "center: FAIL expected 0\n";
    return 10;
  }

  const double guide_before = bounce::plugin::guide_x();
  std::cout << "guide: before_domain_change guide_x=" << guide_before << '\n';
  if (guide_before != 0.0) {
    std::cerr << "guide: FAIL before expected 0\n";
    return 11;
  }

  // Domain-changing control move (leftmost default control drifts left).
  setup.curve.segments[0].control[0] = {-8.0, 6.0};
  bounce::plugin::sync_shared_controls(setup);
  bounce::plugin::recompute_domain(setup);
  const double guide_after = bounce::plugin::guide_x();
  std::cout << "guide: after_domain_change guide_x=" << guide_after
            << " domain=[" << setup.domain_min << "," << setup.domain_max << "]\n";
  if (guide_after != 0.0) {
    std::cerr << "guide: FAIL after expected 0 (must not drift with domain)\n";
    return 12;
  }

  // Restore default curve for remaining demos.
  setup = bounce::plugin::make_default_live_setup();
  bounce::plugin::recompute_domain(setup);

  // Viewport matching editor (C-004-T4).
  constexpr double kViewXMin = -6.5;
  constexpr double kViewXMax = 6.5;
  constexpr double kViewYMin = -1.0;
  constexpr double kViewYMax = 8.0;
  constexpr float kCanvasW = 884.0f;
  constexpr float kCanvasH = 528.0f;
  constexpr float kSnapPx = 6.0f;
  const double thr_x =
      bounce::plugin::snap_threshold_world_x(kViewXMin, kViewXMax, kCanvasW, kSnapPx);
  const double thr_y =
      bounce::plugin::snap_threshold_world_y(kViewYMin, kViewYMax, kCanvasH, kSnapPx);
  std::cout << "snap: thr_x=" << thr_x << " thr_y=" << thr_y << " (6px)\n";

  // Peer set while dragging segment0 control1 (−3, 0.5): peers include (−6,6),(0,0.5),(3,0.5),(6,6)
  const auto peers = bounce::plugin::collect_bezier_peers(setup, 0, 1);
  std::cout << "peers: count=" << peers.size() << " (drag seg0 ctrl1)\n";

  // Same-Y: approach peer y=0.5 from slightly above.
  {
    const double before_y = 0.5 + 0.5 * thr_y;
    const double before_x = -3.0;
    const auto r =
        bounce::plugin::apply_curve_peer_snaps(before_x, before_y, peers, thr_x, thr_y);
    std::cout << "peer_y: before_y=" << before_y << " after_y=" << r.y
              << (r.snapped_y && r.y == 0.5 ? " SNAPPED" : " MISS") << '\n';
    if (!(r.snapped_y && r.y == 0.5)) {
      std::cerr << "peer_y: FAIL same-Y snap\n";
      return 13;
    }
  }

  // Same-X: approach peer x=0 from the left.
  {
    const double before_x = 0.0 - 0.5 * thr_x;
    const double before_y = 2.0;
    const auto r =
        bounce::plugin::apply_curve_peer_snaps(before_x, before_y, peers, thr_x, thr_y);
    std::cout << "peer_x: before_x=" << before_x << " after_x=" << r.x
              << (r.snapped_same_x && r.x == 0.0 ? " SNAPPED" : " MISS") << '\n';
    if (!(r.snapped_same_x && r.x == 0.0)) {
      std::cerr << "peer_x: FAIL same-X snap\n";
      return 14;
    }
  }

  // Mirror −X: approach −(peer.x) for peer at x=3 → candidate −3.
  {
    const double peer_x = 3.0;
    const double target = -peer_x;
    const double before_x = target + 0.5 * thr_x;
    const double before_y = 2.0;
    const auto r =
        bounce::plugin::apply_curve_peer_snaps(before_x, before_y, peers, thr_x, thr_y);
    std::cout << "mirror_x: before_x=" << before_x << " after_x=" << r.x
              << (r.snapped_mirror && r.x == target ? " SNAPPED" : " MISS") << '\n';
    if (!(r.snapped_mirror && r.x == target)) {
      std::cerr << "mirror_x: FAIL mirror snap expected " << target << " got " << r.x << '\n';
      return 15;
    }
  }

  // Near-miss same-X: outside threshold of peer x=0.
  {
    const double before_x = 0.0 + 2.0 * thr_x;
    const double before_y = 2.0;
    const auto r =
        bounce::plugin::apply_curve_peer_snaps(before_x, before_y, peers, thr_x, thr_y);
    std::cout << "peer_x: before_x=" << before_x << " after_x=" << r.x
              << (!r.snapped_x ? " NOSNAP" : " UNEXPECTED") << '\n';
    if (r.snapped_x || r.x != before_x) {
      std::cerr << "peer_x: FAIL near-miss should NOSNAP\n";
      return 16;
    }
  }
  std::cout << "bezier_peers: OK\n";

  // --- C-004-T5: line-end peer snaps (peer = other endpoint) ---
  {
    const bounce::core::curve::Vec2 other = setup.line_p1; // (5, 7) on default
    const std::vector<bounce::core::curve::Vec2> line_peers{other};

    {
      const double before_y = other.y + 0.5 * thr_y;
      const double before_x = -5.0;
      const auto r =
          bounce::plugin::apply_curve_peer_snaps(before_x, before_y, line_peers, thr_x, thr_y);
      std::cout << "line_peer_y: before_y=" << before_y << " after_y=" << r.y
                << (r.snapped_y && r.y == other.y ? " SNAPPED" : " MISS") << '\n';
      if (!(r.snapped_y && r.y == other.y)) {
        std::cerr << "line_peer_y: FAIL same-Y snap\n";
        return 17;
      }
    }

    {
      const double before_x = other.x - 0.5 * thr_x;
      const double before_y = 4.0;
      const auto r =
          bounce::plugin::apply_curve_peer_snaps(before_x, before_y, line_peers, thr_x, thr_y);
      std::cout << "line_peer_x: before_x=" << before_x << " after_x=" << r.x
                << (r.snapped_same_x && r.x == other.x ? " SNAPPED" : " MISS") << '\n';
      if (!(r.snapped_same_x && r.x == other.x)) {
        std::cerr << "line_peer_x: FAIL same-X snap\n";
        return 18;
      }
    }

    {
      const double target = -other.x;
      const double before_x = target + 0.5 * thr_x;
      const double before_y = 4.0;
      const auto r =
          bounce::plugin::apply_curve_peer_snaps(before_x, before_y, line_peers, thr_x, thr_y);
      std::cout << "line_mirror_x: before_x=" << before_x << " after_x=" << r.x
                << (r.snapped_mirror && r.x == target ? " SNAPPED" : " MISS") << '\n';
      if (!(r.snapped_mirror && r.x == target)) {
        std::cerr << "line_mirror_x: FAIL mirror snap expected " << target << " got " << r.x
                  << '\n';
        return 19;
      }
    }

    {
      const double before_x = 0.0 + 0.5 * thr_x;
      const double before_y = 4.0;
      const auto r =
          bounce::plugin::apply_curve_peer_snaps(before_x, before_y, line_peers, thr_x, thr_y);
      std::cout << "line_center_x: before_x=" << before_x << " after_x=" << r.x
                << (r.snapped_center && r.x == 0.0 ? " SNAPPED" : " MISS") << '\n';
      if (!(r.snapped_center && r.x == 0.0)) {
        std::cerr << "line_center_x: FAIL center snap\n";
        return 20;
      }
    }

    {
      const double before_x = other.x + 2.0 * thr_x;
      const double before_y = 4.0;
      const auto r =
          bounce::plugin::apply_curve_peer_snaps(before_x, before_y, line_peers, thr_x, thr_y);
      std::cout << "line_peer_x: before_x=" << before_x << " after_x=" << r.x
                << (!r.snapped_x ? " NOSNAP" : " UNEXPECTED") << '\n';
      if (r.snapped_x || r.x != before_x) {
        std::cerr << "line_peer_x: FAIL near-miss should NOSNAP\n";
        return 21;
      }
    }
  }
  std::cout << "peer_snaps: OK\n";

  // Scripted curve edit, then line demos.
  setup.curve.segments[0].control[1] = {-3.0, 2.0};
  setup.gravity = 12.0;
  bounce::plugin::sync_shared_controls(setup);
  bounce::plugin::recompute_domain(setup);

  setup.line_p0 = {-5.0, 7.0};
  setup.line_p1 = {5.0, 7.0};
  setup.line_count = 10;
  bounce::plugin::regenerate_line_balls(setup);
  std::cout << "line: N=10 demo\n";
  print_line_sample(setup, 10);
  if (!assert_even_spacing(setup)) {
    return 4;
  }
  std::cout << "line: N=10 PLACEMENT_OK\n";

  setup.line_count = 100;
  bounce::plugin::regenerate_line_balls(setup);
  std::cout << "line: N=100 demo\n";
  print_line_sample(setup, 3);
  if (!assert_even_spacing(setup) || setup.balls.size() != 100) {
    std::cerr << "line: FAIL N=100\n";
    return 5;
  }
  std::cout << "line: N=100 PLACEMENT_OK balls=" << setup.balls.size() << '\n';

  for (auto& b : setup.balls) {
    b.init.g = setup.gravity;
  }
  bounce::plugin::LivePlayback pb;
  const auto t0 = std::chrono::steady_clock::now();
  pb.reset(setup);
  std::cout << "smoke: start live playback balls=" << pb.ball_count()
            << " segs=" << setup.curve.segments.size() << " g=" << setup.gravity
            << " (kMaxLiveBalls=" << bounce::plugin::kMaxLiveBalls << ")\n";
  if (pb.ball_count() != 100) {
    std::cerr << "smoke: FAIL live ball_count=" << pb.ball_count() << " expected 100\n";
    return 6;
  }

  double t = 0.0;
  const double dt = 1.0 / 60.0;
  int steps = 0;
  while (t < 2.0 && steps < 200) {
    t += dt;
    const int before = pb.event_count();
    pb.advance_to(t);
    const int after = pb.event_count();
    if (after > before && (after <= 3 || after % 25 == 0)) {
      const auto* ev = pb.last_event();
      std::cout << "smoke: collision seq=" << (ev ? ev->seq : -1) << " t=" << (ev ? ev->t : t)
                << " total=" << after << '\n';
    }
    if (steps % 60 == 0) {
      const auto pose = pb.pose(0, t);
      std::cout << "smoke: t=" << t << " ball0=(" << pose.pos.x << "," << pose.pos.y
                << ") events=" << pb.event_count() << '\n';
    }
    ++steps;
  }
  const auto t1 = std::chrono::steady_clock::now();
  const double wall_ms =
      std::chrono::duration<double, std::milli>(t1 - t0).count();
  std::cout << "smoke: N=100 live wall_ms=" << wall_ms << " sim_t=" << t
            << " events=" << pb.event_count() << " (live next-event; no bulk simulate)\n";
  if (wall_ms > 30000.0) {
    std::cerr << "smoke: FAIL Play unusably slow wall_ms=" << wall_ms << '\n';
    return 7;
  }

  // --- C-003-T1: sample-accurate MIDI emit over processBlock-sized windows ---
  {
    auto midi_setup = bounce::plugin::make_default_live_setup();
    bounce::plugin::recompute_domain(midi_setup);
    midi_setup.line_count = 3;
    bounce::plugin::regenerate_line_balls(midi_setup);
    for (auto& b : midi_setup.balls) {
      b.init.g = midi_setup.gravity;
    }
    bounce::plugin::LivePlayback midi_pb;
    midi_pb.reset(midi_setup);

    constexpr double kSr = 48000.0;
    constexpr int kBlock = 512;
    const double block_dur = static_cast<double>(kBlock) / kSr;
    double block_start = 0.0;
    bounce::plugin::MidiNoteState note_state;
    bounce::plugin::MidiEmitBuffer emits;
    int note_ons = 0;
    int note_offs = 0;
    int vel_lt_127 = 0;
    int vel_eq_127 = 0;
    double impact_min = 1e300;
    double impact_max = -1e300;
    int impact_n = 0;

    std::cout << "midi: block_sr=" << kSr << " block_n=" << kBlock
              << " gate_s=" << bounce::plugin::kNoteGateSeconds << '\n';
    std::cout << "midi: map pitch=60+(ball_id%24) vel=clamp(round(impact_speed*8),1,127) ch=1\n";

    for (int block = 0; block < 200; ++block) {
      const double block_end = block_start + block_dur;
      midi_pb.clear_diag_events();
      midi_pb.advance_to(block_end);
      const auto& collisions = midi_pb.diag_events();
      for (const auto& ev : collisions) {
        impact_min = std::min(impact_min, ev.impact_speed);
        impact_max = std::max(impact_max, ev.impact_speed);
        ++impact_n;
        const int v = bounce::plugin::default_map_velocity(ev.impact_speed);
        if (v < 127) {
          ++vel_lt_127;
        } else {
          ++vel_eq_127;
        }
      }
      bounce::plugin::emit_midi_for_block(block_start, kBlock, kSr, collisions, note_state,
                                         emits);
      for (const auto& e : emits) {
        if (e.kind == bounce::plugin::MidiEmitKind::NoteOn) {
          std::cout << "midi: note_on  pitch=" << e.pitch << " vel=" << e.velocity
                    << " sample=" << e.sample_offset << " ball=" << e.ball_id << '\n';
          ++note_ons;
        } else {
          std::cout << "midi: note_off pitch=" << e.pitch << " sample=" << e.sample_offset
                    << " ball=" << e.ball_id << '\n';
          ++note_offs;
        }
      }
      block_start = block_end;
    }
    std::cout << "midi: summary note_on=" << note_ons << " note_off=" << note_offs
              << " collisions=" << midi_pb.event_count() << '\n';
    if (impact_n > 0) {
      std::cout << "midi: impact_speed n=" << impact_n << " min=" << impact_min
                << " max=" << impact_max << " vel_lt_127=" << vel_lt_127
                << " vel_eq_127=" << vel_eq_127 << '\n';
    }
    if (note_ons < 1 || note_offs < 1) {
      std::cerr << "midi: FAIL need >=1 note_on and >=1 note_off\n";
      return 30;
    }
    if (impact_n > 0 && vel_lt_127 == 0) {
      std::cerr << "midi: BLOCKED velocity always saturates at 127; impact_speed histogram "
                   "min="
                << impact_min << " max=" << impact_max << " n=" << impact_n << '\n';
      return 31;
    }
  }

  // Format artefact presence (built BouncePlugin_VST3 / _AU / _Standalone).
  const std::string vst3_path = artefacts_root + "/VST3/Bounce.vst3";
  const std::string au_path = artefacts_root + "/AU/Bounce.component";
  const std::string sa_path = artefacts_root + "/Standalone/Bounce.app";
  const int has_vst3 =
      (file_exists(vst3_path + "/Contents/Info.plist") || file_exists(vst3_path)) ? 1 : 0;
  const int has_au =
      (file_exists(au_path + "/Contents/Info.plist") || file_exists(au_path)) ? 1 : 0;
  const int has_sa =
      (file_exists(sa_path + "/Contents/Info.plist") || file_exists(sa_path)) ? 1 : 0;
  std::cout << "formats: VST3=" << has_vst3 << " AU=" << has_au << " Standalone=" << has_sa
            << '\n';
  std::cout << "formats: vst3_path=" << vst3_path << '\n';
  std::cout << "formats: au_path=" << au_path << '\n';
  std::cout << "formats: standalone_path=" << sa_path << '\n';

  std::string err;
  if (!bounce::plugin::write_setup_json(setup, out_path, err)) {
    std::cerr << "smoke: write failed: " << err << '\n';
    return 1;
  }
  std::cout << "smoke: wrote " << out_path << '\n';

  if (const int rc = rt_trap_smoke(); rc != 0) {
    return rc;
  }
  std::cout << "smoke: DONE events=" << pb.event_count() << " t=" << t
            << " N=" << setup.line_count << '\n';
  return pb.event_count() > 0 ? 0 : 2;
}
