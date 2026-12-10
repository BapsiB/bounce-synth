// SPDX-License-Identifier: GPL-3.0-only
// B6.1: a setup explorer, for choosing factory presets. Plays each setup given (a JSON setup
// file) through RtEngine as the plugin does with Run on and no host (the setup's note
// length, velocity, tempo lock, quantize and pitch apply), for a number of seconds at
// 48 kHz × 512, and prints one JSON line of what it heard and saw:
//   notes a second, keys used, velocities, how much of the time something sounds;
//   whether the note stream loops (the shortest period P after which the last `window`
//   seconds of notes repeat, same key, within 3 ms) and, per ball, whether its contacts
//   close into an orbit (contact k equals contact k − p to 1e-7 world units);
//   balls lost: under the line (fallen through, B1.6) or off its ends (D43), or silent for
//   the last 10 s.
// A tool for the agent and the user; not a test (the presets' test is in bounce-plugin-tests).
//
//   bounce-preset-explore [--seconds S] [--window W] [--notes] file.json ...
//
// B7.5: instead of a file, `shape:NAME[:STEPS][@BALLS]` plays a starting shape
// (line_shapes.hpp; NAME bowl, ramp, hump, box, steps or steps-in-time) applied to the default
// setup (or to --base FILE) with BALLS balls on its ball line; --tempo FALL,BPM turns the
// Tempo lock on with that fall (beats) and tempo.
#include "collision_midi.hpp"
#include "line_shapes.hpp"
#include "live_playback.hpp"
#include "rt_engine.hpp"

#include "bounce/curve/bezier.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace {

using bounce::plugin::LiveSetup;

class SetupParams final : public bounce::plugin::RtParamSource {
public:
  explicit SetupParams(const LiveSetup& s) {
    v_.gravity = s.gravity;
    v_.run = true;
    v_.ball_count = static_cast<int>(s.balls.size()); // B7.9: every ball (D60)
    v_.follow_host = s.follow_host;
    v_.restart_bars = s.restart_bars;
    v_.notes = s.notes;
    v_.tempo = s.tempo;
    v_.has_pitch = false; // the setup's own mapping
  }
  bounce::plugin::RtParamValues read() const noexcept override { return v_; }

private:
  bounce::plugin::RtParamValues v_{};
};

struct Note {
  double t;
  int pitch;
  int vel;
  int ball;
};

// The line's heights at x (every crossing), from a dense sampling of each segment.
struct LineProbe {
  std::vector<std::pair<double, double>> pts; // (x, y), in order along the line
  double xmin = 0.0, xmax = 0.0, ymin = 1e9;
  explicit LineProbe(const LiveSetup& s) {
    for (const auto& seg : s.curve.segments) {
      for (int i = 0; i <= 400; ++i) {
        const auto p = bounce::core::curve::eval(seg, i / 400.0);
        pts.emplace_back(p.x, p.y);
        ymin = std::min(ymin, p.y);
      }
    }
    xmin = s.domain_min;
    xmax = s.domain_max;
  }
  // Lowest crossing of the line at x; NaN when none.
  double lowest_at(double x) const {
    double best = std::nan("");
    for (std::size_t i = 1; i < pts.size(); ++i) {
      const auto [x0, y0] = pts[i - 1];
      const auto [x1, y1] = pts[i];
      if ((x0 - x) * (x1 - x) <= 0.0 && x0 != x1) {
        const double y = y0 + (y1 - y0) * (x - x0) / (x1 - x0);
        if (std::isnan(best) || y < best) best = y;
      }
    }
    return best;
  }
};

// Smallest P (seconds) such that every note in [end − window, end] has a twin (same key)
// at t − P within tol, and as many notes; 0 when none up to end / 2.
double loop_period(const std::vector<Note>& notes, double end, double window, double tol,
                   double* worst_err) {
  std::vector<Note> win;
  for (const auto& n : notes) {
    if (n.t >= end - window) win.push_back(n);
  }
  if (win.size() < 2) return 0.0;
  const Note& last = win.back();
  std::set<double> cands;
  for (const auto& n : notes) {
    const double p = last.t - n.t;
    if (n.pitch == last.pitch && p > 0.05 && p <= end / 2.0) cands.insert(p);
  }
  for (double p : cands) {
    if (end - window - p < 0.0) break;
    double worst = 0.0;
    bool ok = true;
    std::size_t matched = 0;
    for (const auto& n : win) {
      const double want = n.t - p;
      // binary search near `want`
      auto it = std::lower_bound(notes.begin(), notes.end(), want - tol,
                                 [](const Note& a, double t) { return a.t < t; });
      bool found = false;
      for (; it != notes.end() && it->t <= want + tol; ++it) {
        if (it->pitch == n.pitch) {
          found = true;
          worst = std::max(worst, std::abs(it->t - want));
          break;
        }
      }
      if (!found) {
        ok = false;
        break;
      }
      ++matched;
    }
    if (ok) {
      // and the shifted window holds no extra notes
      std::size_t count = 0;
      for (const auto& n : notes) {
        if (n.t >= end - window - p - tol && n.t <= end - p + tol) ++count;
      }
      if (count <= matched + 2) {
        if (worst_err) *worst_err = worst;
        return p;
      }
    }
  }
  return 0.0;
}

// A ball's orbit: the smallest p (contacts) with |x_k − x_{k−p}| < tol for the last 3p (at
// least 12) contacts; the period in seconds is t_k − t_{k−p}. 0 when none (p ≤ 64).
int orbit_period(const std::vector<bounce::plugin::HitMark>& h, double* seconds) {
  const int n = static_cast<int>(h.size());
  for (int p = 1; p <= 64; ++p) {
    const int need = std::max(12, 3 * p);
    if (n < need + p) break;
    bool ok = true;
    for (int k = n - need; k < n && ok; ++k) {
      ok = std::abs(static_cast<double>(h[k].x) - h[k - p].x) < 2e-4 &&
           std::abs(static_cast<double>(h[k].y) - h[k - p].y) < 2e-4;
    }
    if (ok) {
      *seconds = h[n - 1].t - h[n - 1 - p].t;
      return p;
    }
  }
  return 0;
}

// --brake K: ball 0's first K contacts (physics only, the setup's gravity): for each, the
// contact x, y, t and the cross product of the line's normal with the velocity leaving it
// (0: the ball leaves along the normal, so it retraces its path back to its start: a closed
// orbit of 2K − 1 contacts when it started at rest).
void brake(const LiveSetup& setup, int k, const std::string& path) {
  bounce::plugin::LivePlayback pb;
  pb.reset(setup);
  std::printf("{\"file\":\"%s\",\"contacts\":[", path.c_str());
  int seen = 0;
  double t = 0.0;
  while (seen < k && t < 60.0) {
    t += 1.0 / 400.0;
    pb.clear_diag_events();
    pb.advance_to(t);
    for (const auto& e : pb.diag_events()) {
      if (e.ball_id != setup.balls.front().ball_id || seen >= k) continue;
      const auto d = pb.debug_ball(0);
      const double vx = d.init.vx, vy = d.init.vy;
      const double v = std::hypot(vx, vy);
      const double cross = v > 0.0 ? (e.normal_x * vy - e.normal_y * vx) / v : 0.0;
      std::printf("%s[%.10f,%.10f,%.10f,%.12g,%d]", seen ? "," : "", e.s, d.init.y0, e.t, cross,
                  d.flight_only || d.settled ? 1 : 0);
      ++seen;
    }
  }
  std::printf("]}\n");
}

} // namespace

// B7.5: NAME[:STEPS][@BALLS] applied to `setup`.
bool apply_shape_arg(std::string arg, LiveSetup& setup) {
  int balls = 0;
  if (const auto at = arg.find('@'); at != std::string::npos) {
    balls = std::atoi(arg.c_str() + at + 1);
    arg.resize(at);
  }
  int steps = bounce::plugin::kDefaultShapeSteps;
  if (const auto colon = arg.find(':'); colon != std::string::npos) {
    steps = std::atoi(arg.c_str() + colon + 1);
    arg.resize(colon);
  }
  if (balls > 0) {
    setup.line_count = balls;
    bounce::plugin::regenerate_line_balls(setup);
  }
  for (int k = 0; k < bounce::plugin::kLineShapeCount; ++k) {
    const auto shape = static_cast<bounce::plugin::LineShape>(k);
    std::string name(bounce::plugin::line_shape_name(shape));
    for (auto& c : name) {
      c = c == ' ' ? '-' : static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    if (name == arg) {
      return bounce::plugin::apply_line_shape(setup, shape, steps) ==
             bounce::plugin::ShapeResult::Done;
    }
  }
  return false;
}

int main(int argc, char** argv) {
  double seconds = 120.0;
  double window = 16.0;
  bool print_notes = false;
  int brake_k = 0;
  std::string base;
  double lock_fall = 0.0, lock_bpm = 120.0;
  std::vector<std::string> files;
  for (int i = 1; i < argc; ++i) {
    const std::string a = argv[i];
    if (a == "--seconds" && i + 1 < argc) {
      seconds = std::atof(argv[++i]);
    } else if (a == "--brake" && i + 1 < argc) {
      brake_k = std::atoi(argv[++i]);
    } else if (a == "--window" && i + 1 < argc) {
      window = std::atof(argv[++i]);
    } else if (a == "--base" && i + 1 < argc) {
      base = argv[++i];
    } else if (a == "--tempo" && i + 1 < argc) {
      std::sscanf(argv[++i], "%lf,%lf", &lock_fall, &lock_bpm);
    } else if (a == "--notes") {
      print_notes = true;
    } else {
      files.push_back(a);
    }
  }
  if (files.empty()) {
    std::fprintf(stderr, "usage: bounce-preset-explore [--seconds S] [--window W] [--notes] "
                         "setup.json ...\n");
    return 2;
  }
  constexpr double kSr = 48000.0;
  constexpr int kBlock = 512;
  static bounce::plugin::MidiEmitBuffer out;
  static std::array<bounce::plugin::HitMark, 2048> hits;

  for (const auto& path : files) {
    LiveSetup setup;
    std::string err;
    if (path.rfind("shape:", 0) == 0) {
      if (!base.empty() ? !bounce::plugin::load_setup_json(base, setup, err)
                        : (setup = bounce::plugin::make_default_live_setup(), false)) {
        std::printf("{\"file\":\"%s\",\"error\":\"%s\"}\n", base.c_str(), err.c_str());
        continue;
      }
      if (!apply_shape_arg(path.substr(6), setup)) {
        std::printf("{\"file\":\"%s\",\"error\":\"no such shape, or no room\"}\n",
                    path.c_str());
        continue;
      }
      if (lock_fall > 0.0) {
        setup.tempo.lock = true;
        setup.tempo.fall_beats = lock_fall;
        setup.tempo.bpm = lock_bpm;
      }
    } else if (!bounce::plugin::load_setup_json(path, setup, err)) {
      std::printf("{\"file\":\"%s\",\"error\":\"%s\"}\n", path.c_str(), err.c_str());
      continue;
    }
    if (brake_k > 0) {
      brake(setup, brake_k, path);
      continue;
    }
    const int nb = static_cast<int>(setup.balls.size());
    SetupParams params(setup);
    bounce::plugin::RtEngine engine(setup);
    engine.bind_params(&params);
    engine.load(setup, true);
    LineProbe probe(setup);

    std::vector<Note> notes;
    std::vector<std::vector<bounce::plugin::HitMark>> per_ball(static_cast<std::size_t>(nb));
    std::vector<double> lost_at(static_cast<std::size_t>(nb), -1.0);
    std::vector<std::string> lost_why(static_cast<std::size_t>(nb));
    std::string lost_list; // [ball, t, x, y] of each lost ball, where it was first seen lost
    double sounding_time = 0.0;
    int sounding = 0;
    double last_t = 0.0;
    int max_poly = 0;
    long dropped_hits = 0;
    bounce::plugin::DisplaySnapshot disp;
    const long blocks = static_cast<long>(seconds * kSr / kBlock);
    for (long b = 0; b < blocks; ++b) {
      engine.process(kBlock, kSr, out);
      const double t0 = static_cast<double>(b) * kBlock / kSr;
      for (const auto& e : out) {
        const double t = t0 + e.sample_offset / kSr; // wall seconds
        sounding_time += (sounding > 0 ? t - last_t : 0.0);
        last_t = t;
        if (e.kind == bounce::plugin::MidiEmitKind::NoteOn) {
          notes.push_back({t, e.pitch, e.velocity, e.ball_id});
          ++sounding;
          max_poly = std::max(max_poly, sounding);
        } else {
          sounding = std::max(0, sounding - 1);
        }
      }
      int n = 0;
      while ((n = engine.read_hits(hits.data(), static_cast<int>(hits.size()))) > 0) {
        for (int i = 0; i < n; ++i) {
          const auto& h = hits[static_cast<std::size_t>(i)];
          if (h.ball >= 0 && h.ball < nb) per_ball[static_cast<std::size_t>(h.ball)].push_back(h);
        }
      }
      if (b % 10 == 0 && engine.read_display(disp)) {
        for (int i = 0; i < std::min(nb, disp.ball_count); ++i) {
          if (lost_at[static_cast<std::size_t>(i)] >= 0.0) continue;
          const auto& p = disp.poses[static_cast<std::size_t>(i)].pos;
          const char* why = nullptr;
          if (p.x < probe.xmin - 0.01 || p.x > probe.xmax + 0.01) {
            if (p.y < probe.ymin - 0.5) why = "off the end";
          } else {
            const double low = probe.lowest_at(p.x);
            if (!std::isnan(low) && p.y < low - 0.05) why = "through the line";
          }
          if (why != nullptr) {
            lost_at[static_cast<std::size_t>(i)] = t0;
            lost_why[static_cast<std::size_t>(i)] = why;
            char buf[96];
            std::snprintf(buf, sizeof buf, "%s[%d,%.2f,%.3f,%.3f]", lost_list.empty() ? "" : ",",
                          i, t0, p.x, p.y);
            lost_list += buf;
          }
        }
      }
    }
    dropped_hits = static_cast<long>(engine.hits_dropped());
    const double end = blocks * kBlock / kSr;

    // keys, velocities
    std::map<int, int> keys;
    int vmin = 128, vmax = 0;
    double vsum = 0.0;
    for (const auto& n : notes) {
      keys[n.pitch]++;
      vmin = std::min(vmin, n.vel);
      vmax = std::max(vmax, n.vel);
      vsum += n.vel;
    }
    double worst = 0.0;
    const double loop = loop_period(notes, end, window, 0.003, &worst);
    int orbit_closed = 0, lost_through = 0, lost_off = 0, silent = 0;
    std::map<int, int> orbit_hist;
    double orbit_sec_max = 0.0;
    for (int i = 0; i < nb; ++i) {
      const auto& h = per_ball[static_cast<std::size_t>(i)];
      double sec = 0.0;
      const int p = orbit_period(h, &sec);
      if (p > 0) {
        ++orbit_closed;
        orbit_hist[p]++;
        orbit_sec_max = std::max(orbit_sec_max, sec);
      }
      if (lost_why[static_cast<std::size_t>(i)] == "through the line") ++lost_through;
      if (lost_why[static_cast<std::size_t>(i)] == "off the end") ++lost_off;
      const bool quiet_end = h.empty() || h.back().t < 0.0; // physics time; see below
      (void)quiet_end;
    }
    // silent: no note from this ball in the last 10 s
    {
      std::vector<double> last_note(static_cast<std::size_t>(nb), -1.0);
      for (const auto& n : notes) {
        if (n.ball >= 0 && n.ball < nb) last_note[static_cast<std::size_t>(n.ball)] = n.t;
      }
      for (double t : last_note) {
        if (t < end - 10.0) ++silent;
      }
    }
    // the first lost ball's time
    double first_lost = -1.0;
    for (double t : lost_at) {
      if (t >= 0.0 && (first_lost < 0.0 || t < first_lost)) first_lost = t;
    }
    std::string keys_s, orbit_s;
    for (const auto& [k, c] : keys) {
      keys_s += (keys_s.empty() ? "" : ",") + std::to_string(k) + ":" + std::to_string(c);
    }
    for (const auto& [p, c] : orbit_hist) {
      orbit_s += (orbit_s.empty() ? "" : ",") + std::to_string(p) + ":" + std::to_string(c);
    }
    // notes a second in the last 30 s, and the inter-onset spread
    int late = 0;
    for (const auto& n : notes) late += n.t >= end - 30.0 ? 1 : 0;
    std::printf("{\"file\":\"%s\",\"balls\":%d,\"seconds\":%.1f,\"notes\":%zu,"
                "\"notes_per_s_end\":%.2f,\"keys_used\":%zu,\"keys\":\"%s\","
                "\"vel\":[%d,%.0f,%d],\"sounding_pct\":%.1f,\"max_poly\":%d,"
                "\"loop_s\":%.4f,\"loop_err_ms\":%.3f,\"orbits_closed\":%d,\"orbits\":\"%s\","
                "\"orbit_s_max\":%.4f,\"lost_through\":%d,\"lost_off\":%d,\"first_lost_s\":%.2f,"
                "\"silent_end\":%d,\"hits_dropped\":%ld,\"lost\":[%s]}\n",
                path.c_str(), nb, end, notes.size(), late / 30.0, keys.size(), keys_s.c_str(),
                notes.empty() ? 0 : vmin, notes.empty() ? 0.0 : vsum / notes.size(),
                notes.empty() ? 0 : vmax, 100.0 * sounding_time / end, max_poly, loop,
                worst * 1e3, orbit_closed, orbit_s.c_str(), orbit_sec_max, lost_through,
                lost_off, first_lost, silent, dropped_hits, lost_list.c_str());
    if (print_notes) {
      for (const auto& n : notes) {
        std::printf("  %.4f %d %d b%d\n", n.t, n.pitch, n.vel, n.ball);
      }
    }
    std::fflush(stdout);
  }
  return 0;
}
