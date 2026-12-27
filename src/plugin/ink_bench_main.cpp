// SPDX-License-Identifier: GPL-3.0-only
// B5.2: what one frame of the ink canvas costs on this machine. The real processor and
// editor, without a window: processBlock moves the balls (48 kHz, 32-sample blocks, one
// frame's worth between frames), the editor's inkFrame() lifts and stamps what moved and
// sends the dirty tiles into the canvas's image, then the editor is painted, clipped to the
// bounding box of those tiles (macOS merges a window's dirty rectangles into one), into a
// CoreGraphics bitmap at the same density, as the window would be painted.
//
// Not a ctest: timings depend on the machine. Run it by hand; the numbers go into the journal.
//   bounce-ink-bench [--ink soft|normal] [--density 2] [--seconds 60] [--fps 60] [--scale 1]
//   bounce-ink-bench --window <file.png>
//                    [--preset NAME] [--shape NAME[:STEPS]] [--balls N]  (B7.5: a starting shape)
//                    [--stopped]  (B7.6: stopped, the handles show)
//                    [--values]  (B7.7: stopped, the first joint's x and y box open)
//                    [--drag p:I:X,Y | m:I:X,Y]  (B7.8: stopped, the line's point I, or piece
//                    I's middle handle, grabbed and held at world (X, Y): its snaps shown)
//                    [--drag t:I:VX,VY | b:I:X,Y]  (the loop snap: single ball I's throw head
//                    dragged, a pixel a move, to where the throw (VX, VY) puts it, or the ball
//                    to world (X, Y), and held there; each move timed)
//                    [--drag f:I:F,PX]  (the ball panel: ball I's field F, 0 gravity, 1 x, 2 y,
//                    3 speed x, 4 speed y, 5 time shift, dragged PX pixels up, a pixel a move)
//                    [--cmd]  (B7.8: that drag with ⌘ held: no snap)
//                    [--octaves N]  (the Range parameter, 1 … 4 octaves)
//   bounce-ink-bench --only-drag [--drag-events N]
//                                             (the slow drag alone for 60 s, to profile it;
//                                              B1.8: N mouse events a frame, default 1)
//   bounce-ink-bench --hits-ab 1 [...]        (B5.4: each play scenario also run with its hits
//                                              taken away before the editor sees them)
//   bounce-ink-bench --trace-ab 1 [...]       (B5.5: each play scenario also run with the
//                                              orbit trace off)
//   bounce-ink-bench --guide off|a [...]      (B7.2: the note guide off or on (look A, the
//                                              default); also with --window)
//   bounce-ink-bench --frames <prefix> [...]  (B1.7: every frame of each scenario written to
//                                              <prefix><scenario>.csv: its parts' times, the
//                                              process's instructions and cycles, the work)
// B5.3: the drags rake the line's sand bank; after each, frames run until it has settled
// (`settle`), and the drag events themselves (mouseDrag, which hands the setup to the
// processor) are timed apart from the frames.
// B1.8: a drag event only edits the editor's copy; the processor gets the setup at most once
// a frame (BounceView::handOverSetup, called before each frame as the vertical blank does)
// and at release. Those hand-overs are timed and counted apart too.
// B5.4: in the play scenarios every hit throws dust and darkens its spot; the hits per
// second, the dust in flight and the resting grains are reported.
// B5.5: every flight prints the orbit trace; its grains on the paper and laid a frame are
// reported.
// --window puts the editor in a real window for 3 s, with a thread calling processBlock as an
// audio thread would, and nothing else driving it: the canvas must be built at the display's
// density by its vertical-blank frames alone. Then the editor is drawn at that density into
// <file.png> (through paint(), not a screen capture), to look at.
#include "PluginEditor.hpp"
#include "presets.hpp"
#include "PluginProcessor.hpp"

#include <juce_events/juce_events.h>

#include <libproc.h>
#include <pthread.h>
#include <sys/resource.h>
#include <unistd.h>
#include <time.h>

#include <juce_graphics/juce_graphics.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <thread>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace {

using Clock = std::chrono::steady_clock;
using bounce::plugin::BounceAudioProcessor;
using bounce::plugin::BounceAudioProcessorEditor;
using bounce::plugin::BounceView;
using bounce::plugin::LiveSetup;

// B7.2: the note guide in every editor made here (--guide off|a; on (look A) by default, as
// in the editor).
bounce::plugin::guide::Look g_guide = bounce::plugin::guide::Look::Keys;
// B7.6 (--window): the window stays stopped (the handles show, pinned where off the paper).
bool g_controls = true, g_soft = false, g_reopen = false;
bool g_stopped = false;
bool g_values = false; // B7.7
// B7.8 (--drag): what is grabbed ('p' a point of the line, 'm' a piece's middle handle, 't' a
// single ball's throw head, 'b' a single ball), and where it is held, in world units (a throw
// head: the throw, units a second); --cmd holds ⌘ through it.
char g_drag_kind = 0;
int g_drag_index = -1;
double g_drag_x = 0.0, g_drag_y = 0.0;
bool g_drag_cmd = false;
int g_octaves = 0; // 0: the default Range
std::string g_splits; // B7.12: "P,P,…": the piece after point P split at its middle, in turn
std::string g_straighten; // B7.12: "I,I,…": piece I's handle deleted (the piece straight)
std::string g_choose;     // B7.12: "p:I" point I chosen, "m:I" piece I's handle chosen
                          // B7.9: "b:I" single ball I chosen, "t:I" its throw
std::vector<std::string> g_offs;   // B7.9: "I:X,Y": ball I of the ball line taken off to (X, Y)
std::vector<std::string> g_throws; // B7.9: "I:VX,VY": single ball I thrown at (VX, VY)
int g_flight = -1;                 // B7.9: the first flight drawn for ball I

// --drag f: the chosen ball's field in the ball panel, dragged through its own mouse events.
void dragField(bounce::plugin::BounceView& view, int field, double px) {
  view.openBallPanel(g_drag_index);
  view.refreshParts();
  const char* names[] = {"Ball gravity", "Position X", "Position Y", "Speed X", "Speed Y", "Time shift"};
  juce::Label* label = nullptr;
  const std::function<void(juce::Component&)> look = [&](juce::Component& c) {
    for (auto* child : c.getChildren()) {
      if (auto* l = dynamic_cast<juce::Label*>(child);
          l != nullptr && l->getTitle() == names[std::clamp(field, 0, 5)]) {
        label = l;
      }
      look(*child);
    }
  };
  look(view);
  if (label == nullptr) {
    std::printf("ink_bench: window: no such field\n");
    return;
  }
  auto source = juce::Desktop::getInstance().getMainMouseSource();
  const juce::Point<float> down(20.0f, 11.0f);
  const auto event = [&](float up) {
    const juce::ModifierKeys mods(juce::ModifierKeys::leftButtonModifier |
                                  (g_drag_cmd ? juce::ModifierKeys::commandModifier : 0));
    return juce::MouseEvent(source, down.translated(0.0f, -up), mods, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f,
                            label, label, juce::Time::getCurrentTime(), down,
                            juce::Time::getCurrentTime(), 1, std::abs(up) > 0.0f);
  };
  const auto before = label->getText();
  label->mouseDown(event(0.0f));
  const int moves = std::max(1, static_cast<int>(std::abs(px)));
  std::vector<double> ms;
  int caught = 0;
  for (int i = 1; i <= moves; ++i) {
    const auto t0 = Clock::now();
    label->mouseDrag(event(static_cast<float>(px * i / moves)));
    ms.push_back(std::chrono::duration<double, std::milli>(Clock::now() - t0).count());
    caught += view.fieldSnap().found ? 1 : 0;
  }
  std::sort(ms.begin(), ms.end());
  double sum = 0.0;
  for (const double m : ms) {
    sum += m;
  }
  std::printf("ink_bench: window: %s dragged %.0f px up, %s to %s: %d mouse moves: mean %.2f ms, "
              "p99 %.2f, worst %.2f ms a move; %d caught; the panel says \"%s\", the paper \"%s\"\n",
              names[std::clamp(field, 0, 5)], px, before.toRawUTF8(), label->getText().toRawUTF8(),
              moves, sum / moves, ms[ms.size() * 99 / 100], ms.back(), caught,
              view.ballPanelStatus().toRawUTF8(), view.loopLabel().toRawUTF8());
}

bool parse_drag(const char* v) {
  char kind = 0;
  int index = -1;
  double x = 0.0, y = 0.0;
  if (std::sscanf(v, "%c:%d:%lf,%lf", &kind, &index, &x, &y) != 4 || (kind != 'p' && kind != 'm' && kind != 't' && kind != 'b' && kind != 'f')) {
    return false;
  }
  g_drag_kind = kind;
  g_drag_index = index;
  g_drag_x = x;
  g_drag_y = y;
  return true;
}

bool parse_guide(const char* v) {
  using bounce::plugin::guide::Look;
  if (std::strcmp(v, "off") == 0) {
    g_guide = Look::Off;
  } else if (std::strcmp(v, "a") == 0) {
    g_guide = Look::Keys;
  } else {
    return false;
  }
  return true;
}

double ms_since(Clock::time_point t0) {
  return std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
}

// This thread's CPU time, ms: what the frame cost us, without the time other processes held
// the core (the measure B1.5's CPU bench used).
double thread_cpu_ms() {
  timespec ts{};
  clock_gettime(CLOCK_THREAD_CPUTIME_ID, &ts);
  return static_cast<double>(ts.tv_sec) * 1000.0 + static_cast<double>(ts.tv_nsec) / 1.0e6;
}

// B1.7: the process's retired instructions and CPU cycles so far (Apple silicon counts both).
// The bench does its frames on one thread, so a frame's difference is that frame's work
// (instructions) and what it cost the core (cycles): a frame with the usual instructions but
// many more cycles or more CPU time ran slower, not longer.
struct Counters {
  double instructions = 0.0;
  double cycles = 0.0;
};

Counters counters() {
  rusage_info_v4 ri{};
  Counters c;
  if (proc_pid_rusage(getpid(), RUSAGE_INFO_V4, reinterpret_cast<rusage_info_t*>(&ri)) == 0) {
    c.instructions = static_cast<double>(ri.ri_instructions);
    c.cycles = static_cast<double>(ri.ri_cycles);
  }
  return c;
}

struct Options {
  double density = 2.0;
  double seconds = 60.0;
  double fps = 60.0;
  double scale = 1.0; // editor size, 1 = 1220 x 704 (B5.7: the view scaled as a whole)
  bool drag_only = false; // --only-drag: the drag scenario alone, for 60 s (to profile it)
  bool hits_ab = false;   // --hits-ab 1: the play scenarios again without hits (B5.4)
  bool trace_ab = false;  // --trace-ab 1: the play scenarios again without the trace (B5.5)
  bool overlay_ab = false; // --overlay-ab 1: B1.7, frames alternate the clipped and the full
                           // overlay blit (same pixels), reported apart
  std::string frames;     // --frames <prefix>: every frame to <prefix><scenario>.csv (B1.7)
  int drag_events = 1;    // --drag-events N: mouse events a frame in the drags (B1.8)
};

struct Series {
  std::vector<double> update, flush, paint, total;
  std::vector<double> stamps, patches, tiles, image, cpu, rake;
  std::vector<double> strikes, dust, resting; // B5.4
  std::vector<double> trace, traced;          // B5.5
  std::vector<double> scene, trace_ms, inst, cycles; // B1.7
  int idle = 0; // frames with nothing to do

  void add_counts(const Counters& before) {
    const Counters after = counters();
    inst.push_back(after.instructions - before.instructions);
    cycles.push_back(after.cycles - before.cycles);
  }

  void add(const bounce::plugin::InkCanvas::FrameStats& st, double paint_ms, double image_ms,
           double cpu_ms) {
    image.push_back(image_ms);
    cpu.push_back(cpu_ms);
    patches.push_back(static_cast<double>(st.patches));
    rake.push_back(static_cast<double>(st.rake_moves));
    strikes.push_back(static_cast<double>(st.strikes));
    dust.push_back(static_cast<double>(st.dust));
    resting.push_back(static_cast<double>(st.resting));
    trace.push_back(static_cast<double>(st.trace));
    traced.push_back(static_cast<double>(st.traced));
    scene.push_back(st.scene_ms);
    trace_ms.push_back(st.trace_ms);
    if (!st.changed) {
      ++idle;
    }
    update.push_back(st.update_ms);
    flush.push_back(st.flush_ms);
    paint.push_back(paint_ms);
    total.push_back(st.update_ms + st.flush_ms + paint_ms);
    stamps.push_back(static_cast<double>(st.stamps));
    tiles.push_back(st.tiles);
  }
};

double pct(std::vector<double> v, double p) {
  if (v.empty()) {
    return 0.0;
  }
  std::sort(v.begin(), v.end());
  const auto i = static_cast<std::size_t>(std::clamp(p * (v.size() - 1) + 0.5, 0.0,
                                                     static_cast<double>(v.size() - 1)));
  return v[i];
}

double mean(const std::vector<double>& v) {
  double s = 0.0;
  for (double x : v) {
    s += x;
  }
  return v.empty() ? 0.0 : s / static_cast<double>(v.size());
}

// B1.7: every frame of a scenario, one row each, for looking at the frames over budget.
void dump(const char* name, const Series& s, const Options& o) {
  if (o.frames.empty()) {
    return;
  }
  const std::string path = o.frames + name + ".csv";
  FILE* f = std::fopen(path.c_str(), "w");
  if (f == nullptr) {
    std::printf("ink_bench: could not write %s\n", path.c_str());
    return;
  }
  std::fprintf(f, "frame,cpu_ms,wall_ms,update_ms,scene_ms,trace_ms,flush_ms,paint_ms,"
                  "image_ms,instructions,cycles,stamps,patches,tiles,rake,strikes,dust,resting,"
                  "traced\n");
  for (std::size_t i = 0; i < s.cpu.size(); ++i) {
    std::fprintf(f, "%zu,%.4f,%.4f,%.4f,%.4f,%.4f,%.4f,%.4f,%.4f,%.0f,%.0f,%.0f,%.0f,%.0f,"
                    "%.0f,%.0f,%.0f,%.0f,%.0f\n",
                 i, s.cpu[i], s.total[i], s.update[i], s.scene[i], s.trace_ms[i],
                 s.flush[i], s.paint[i], s.image[i], s.inst[i], s.cycles[i], s.stamps[i],
                 s.patches[i], s.tiles[i], s.rake[i], s.strikes[i], s.dust[i], s.resting[i],
                 s.traced[i]);
  }
  std::fclose(f);
  std::printf("ink_bench: %-10s   %zu frames written to %s\n", name, s.cpu.size(), path.c_str());
}

void report(const char* name, const Series& s, const Options& o) {
  dump(name, s, o);
  std::printf("ink_bench: %-10s frames=%zu idle=%d  thread CPU ms: mean %.3f p50 %.3f p95 %.3f "
              "p99 %.3f max %.3f  (budget 4 ms: %s, %ld frames over)\n",
              name, s.cpu.size(), s.idle, mean(s.cpu), pct(s.cpu, 0.5), pct(s.cpu, 0.95),
              pct(s.cpu, 0.99), pct(s.cpu, 1.0), pct(s.cpu, 1.0) < 4.0 ? "max under" : "MAX OVER",
              static_cast<long>(std::count_if(s.cpu.begin(), s.cpu.end(),
                                              [](double v) { return v >= 4.0; })));
  std::printf("ink_bench: %-10s   wall ms: mean %.3f p50 %.3f p95 %.3f p99 %.3f max %.3f\n", name,
              mean(s.total), pct(s.total, 0.5), pct(s.total, 0.95), pct(s.total, 0.99),
              pct(s.total, 1.0));
  std::printf("ink_bench: %-10s   update mean %.3f max %.3f | tiles mean %.3f max %.3f | "
              "paint mean %.3f max %.3f (of which the image: mean %.3f max %.3f) | stamps/frame mean %.0f max %.0f | patches/frame "
              "mean %.0f max %.0f | raked grains/frame mean %.0f max %.0f | tiles/frame mean %.0f "
              "max %.0f | density %.2f, %.0f fps\n",
              name, mean(s.update), pct(s.update, 1.0), mean(s.flush), pct(s.flush, 1.0),
              mean(s.paint), pct(s.paint, 1.0), mean(s.image), pct(s.image, 1.0), mean(s.stamps), pct(s.stamps, 1.0), mean(s.patches),
              pct(s.patches, 1.0), mean(s.rake), pct(s.rake, 1.0),
              mean(s.tiles), pct(s.tiles, 1.0), o.density, o.fps);
  double hits = 0.0;
  for (double x : s.strikes) {
    hits += x;
  }
  if (hits > 0.0) { // B5.4
    std::printf("ink_bench: %-10s   hits %.0f (%.1f/s; max %.0f in a frame) | dust in flight mean "
                "%.0f max %.0f | resting grains mean %.0f max %.0f\n",
                name, hits, hits * o.fps / static_cast<double>(s.strikes.size()),
                pct(s.strikes, 1.0), mean(s.dust), pct(s.dust, 1.0), mean(s.resting),
                pct(s.resting, 1.0));
  }
  if (pct(s.trace, 1.0) > 0.0) { // B5.5
    std::printf("ink_bench: %-10s   orbit trace: grains on the paper mean %.0f max %.0f | laid "
                "a frame mean %.0f max %.0f\n",
                name, mean(s.trace), pct(s.trace, 1.0), mean(s.traced), pct(s.traced, 1.0));
  }
}

// The editor painted into `target` (the editor at `k` device px per px), clipped to the
// bounding box of the tiles the canvas asked to repaint. Returns the time it took.
double paint_dirty(BounceAudioProcessorEditor& ed, juce::Image& target, double k) {
  auto& canvas = ed.inkCanvas();
  const auto& dirty = canvas.lastRepaint();
  if (dirty.isEmpty()) {
    return 0.0;
  }
  const auto t0 = Clock::now();
  {
    juce::Graphics g(target);
    g.addTransform(juce::AffineTransform::scale(static_cast<float>(k)));
    // The tiles in the editor's coordinates (B5.7: the view inside it may be scaled).
    g.reduceClipRegion(ed.getLocalArea(&ed.view(), dirty.getBounds() + canvas.getPosition()));
    ed.paintEntireComponent(g, false);
  }
  return ms_since(t0);
}

LiveSetup with_balls(LiveSetup s, int balls, bool bowl) {
  if (bowl) {
    // rt-check's bowl: the line's ends raised above the ball line, so no ball leaves it.
    s.curve.segments[0].control[0] = {-6.0, 9.0};
    s.curve.segments[1].control[2] = {6.0, 9.0};
  }
  s.line_count = balls;
  bounce::plugin::regenerate_line_balls(s);
  return s;
}

// 100 balls playing for `o.seconds`.
// B1.7: with `full`, every other frame blits the cached overlay whole (as before B1.7) and is
// recorded there; the frames between clip it to its ink and go to the returned series.
Series play(const Options& o, bool bowl, bool hits = true, bool trace = true,
            Series* full = nullptr) {
  constexpr double kSr = 48000.0;
  constexpr int kBlock = 32;
  BounceAudioProcessor proc;
  proc.setRateAndBufferSizeDetails(kSr, kBlock);
  proc.prepareToPlay(kSr, kBlock);
  proc.setSetup(with_balls(proc.getSetup(), 100, bowl));
  std::unique_ptr<juce::AudioProcessorEditor> base(proc.createEditor());
  auto& ed = dynamic_cast<BounceAudioProcessorEditor&>(*base);
  ed.view().setNoteGuide(g_guide); // B7.2
  ed.setSize(static_cast<int>(std::lround(BounceView::kBaseWidth * o.scale)),
             static_cast<int>(std::lround(BounceView::kBaseHeight * o.scale)));
  ed.inkCanvas().setSoftInk(g_soft);
  ed.inkCanvas().setFixedDensity(o.density);
  ed.setOrbitTrace(trace);
  juce::Image target(juce::Image::ARGB, static_cast<int>(std::lround(ed.getWidth() * o.density)),
                     static_cast<int>(std::lround(ed.getHeight() * o.density)), true,
                     juce::NativeImageType());
  // The first frame stamps everything (the paper is new): not counted.
  ed.inkFrame(0.0);
  paint_dirty(ed, target, o.density);

  proc.play();
  juce::AudioBuffer<float> buffer(0, kBlock);
  juce::MidiBuffer midi;
  midi.ensureSize(2048);
  Series s;
  const long frames = static_cast<long>(o.seconds * o.fps);
  double samples_due = 0.0;
  for (long f = 0; f < frames; ++f) {
    samples_due += kSr / o.fps;
    while (samples_due >= kBlock) {
      proc.processBlock(buffer, midi);
      midi.clear();
      samples_due -= kBlock;
    }
    if (!hits) {
      static std::array<bounce::plugin::HitMark, bounce::plugin::kHitRing> drop;
      while (proc.pullHits(drop.data(), static_cast<int>(drop.size())) > 0) {
      }
    }
    Series& into = full != nullptr && f % 2 == 1 ? *full : s;
    ed.setOverlayClip(&into == &s);
    const Counters k0 = counters();
    const double c0 = thread_cpu_ms();
    const auto st = ed.inkFrame(static_cast<double>(f + 1) / o.fps);
    const double paint_ms = paint_dirty(ed, target, o.density);
    into.add(st, paint_ms, ed.inkCanvas().lastPaintMs(), thread_cpu_ms() - c0);
    into.add_counts(k0);
  }
  return s;
}

// 100 balls at rest on the ball line while the line's centre handle is dragged up and down
// (B5.3: the bank's grains raked towards the line every frame): `amplitude` px about 60 px
// above where it starts, `rate` radians of the swing a frame. Then the handle is let go and
// frames run until the bank has settled (`settle`), then `still` frames with nothing moving.
struct EditRun {
  Series drag, settle, still;
  std::vector<double> event_cpu; // each mouseDrag (B1.8: the editor's copy only), ms
  std::vector<double> handover_cpu; // B1.8: each hand-over that staged (one a frame at most), ms
  long events = 0;           // mouse drag events sent
  std::uint64_t stages = 0;  // setups the processor staged during the drag
  std::uint64_t release_stages = 0; // and at release (B1.8: one if the last edit was pending)
  bool settled = false;
};

void report_events(const char* name, const EditRun& run) {
  std::printf("ink_bench: %-10s   the drag event itself (mouseDrag: snaps, the editor's copy), "
              "thread CPU ms: mean %.3f p50 %.3f max %.3f  (outside the frame above)\n",
              name, mean(run.event_cpu), pct(run.event_cpu, 0.5), pct(run.event_cpu, 1.0));
  std::printf("ink_bench: %-10s   hand-overs (setSetup, at most one a frame): %llu staged for %ld "
              "events in %zu frames, %llu at release; thread CPU ms: mean %.3f p50 %.3f max %.3f  "
              "(outside the frame above)\n",
              name, static_cast<unsigned long long>(run.stages), run.events, run.drag.cpu.size(),
              static_cast<unsigned long long>(run.release_stages), mean(run.handover_cpu),
              pct(run.handover_cpu, 0.5), pct(run.handover_cpu, 1.0));
}

EditRun edit(const Options& o, float amplitude, float rate) {
  EditRun run;
  BounceAudioProcessor proc;
  proc.setRateAndBufferSizeDetails(48000.0, 32);
  proc.prepareToPlay(48000.0, 32);
  proc.setSetup(with_balls(proc.getSetup(), 100, false));
  std::unique_ptr<juce::AudioProcessorEditor> base(proc.createEditor());
  auto& ed = dynamic_cast<BounceAudioProcessorEditor&>(*base);
  ed.view().setNoteGuide(g_guide); // B7.2
  ed.setSize(static_cast<int>(std::lround(BounceView::kBaseWidth * o.scale)),
             static_cast<int>(std::lround(BounceView::kBaseHeight * o.scale)));
  ed.inkCanvas().setSoftInk(g_soft);
  ed.inkCanvas().setFixedDensity(o.density);
  juce::Image target(juce::Image::ARGB, static_cast<int>(std::lround(ed.getWidth() * o.density)),
                     static_cast<int>(std::lround(ed.getHeight() * o.density)), true,
                     juce::NativeImageType());
  long f = 0;
  auto now = [&] { return static_cast<double>(f) / o.fps; };
  ed.inkFrame(now());
  paint_dirty(ed, target, o.density);

  // Where the editor draws the centre handle (segment 0's last control, at x = 0), in the
  // view's coordinates (B5.9: the view maps the paper's world itself).
  const auto setup = proc.getSetup();
  const auto c = setup.curve.segments[0].control[2];
  auto& view = ed.view(); // B5.7: the editor's contents (the canvas's coordinates are its)
  float hx = 0.0f;
  float hy = 0.0f;
  view.worldToScreen(c.x, c.y, hx, hy);
  auto source = juce::Desktop::getInstance().getMainMouseSource();
  auto event = [&](juce::Point<float> at, juce::Point<float> down) {
    return juce::MouseEvent(source, at, {}, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, &view, &view,
                            juce::Time::getCurrentTime(), down, juce::Time::getCurrentTime(), 1,
                            at != down);
  };
  auto measure = [&](Series& into) {
    ++f;
    const Counters k0 = counters();
    const double c0 = thread_cpu_ms();
    const auto st = ed.inkFrame(now());
    const double paint_ms = paint_dirty(ed, target, o.density);
    into.add(st, paint_ms, ed.inkCanvas().lastPaintMs(), thread_cpu_ms() - c0);
    into.add_counts(k0);
    return st;
  };
  const juce::Point<float> down(hx, hy);
  view.mouseDown(event(down, down));
  const long frames = static_cast<long>((o.drag_only ? o.seconds : std::min(o.seconds, 10.0)) * o.fps);
  const int per_frame = std::max(1, o.drag_events);
  const std::uint64_t stages0 = proc.setupStageCount();
  for (long i = 0; i < frames; ++i) {
    for (int k = 0; k < per_frame; ++k) { // the same swing, finer in time
      const float phase = (static_cast<float>(i) + static_cast<float>(k) / per_frame) * rate;
      const float dy = amplitude * std::sin(phase) - 60.0f;
      const double e0 = thread_cpu_ms();
      view.mouseDrag(event(down + juce::Point<float>(0.0f, dy), down));
      run.event_cpu.push_back(thread_cpu_ms() - e0);
      ++run.events;
    }
    // B1.8: as the vertical blank does, before the frame.
    const double h0 = thread_cpu_ms();
    if (view.handOverSetup()) {
      run.handover_cpu.push_back(thread_cpu_ms() - h0);
    }
    measure(run.drag);
  }
  run.stages = proc.setupStageCount() - stages0;
  const std::uint64_t stages1 = proc.setupStageCount();
  view.mouseUp(event(down, down));
  run.release_stages = proc.setupStageCount() - stages1;
  // Let go: the grains carry on to their places (at most 5 s).
  for (long i = 0; i < static_cast<long>(o.fps * 5.0); ++i) {
    if (measure(run.settle).raking == 0) {
      run.settled = true;
      break;
    }
  }
  for (long i = 0; i < static_cast<long>(o.fps * 5.0); ++i) {
    measure(run.still);
  }
  return run;
}

// B1.7: the window's own paints, timed. The editor sits in this window (opaque, drawing
// nothing of its own) over a first child that is painted unclipped, before anything else, on
// every paint (JUCE would skip this window's own paint(): the editor covers it). Each paint
// runs from that child's paint() to paintOverChildren() here: the whole editor as macOS asked
// for it, with the area it asked for.
class PaintTimer final : public juce::Component {
public:
  PaintTimer() {
    start_.owner = this;
    start_.setPaintingIsUnclipped(true);
    start_.setInterceptsMouseClicks(false, false);
    addAndMakeVisible(start_);
  }
  void resized() override { start_.setBounds(getLocalBounds()); }
  void begin(juce::Graphics& g) {
    clip_ = g.getClipBounds();
    t0_ = Clock::now();
    c0_ = thread_cpu_ms();
  }
  void paintOverChildren(juce::Graphics&) override {
    ms.push_back(ms_since(t0_));
    cpu.push_back(thread_cpu_ms() - c0_);
    area.push_back(static_cast<double>(clip_.getWidth()) * clip_.getHeight() /
                   std::max(1.0, static_cast<double>(getWidth()) * getHeight()));
    // B5.9's rack starts at 438 px of the 704 px layout: a paint reaching below the paper.
    rack.push_back(clip_.getBottom() > getHeight() * 438 / 704 ? 1.0 : 0.0);
  }
  std::vector<double> ms, cpu, area, rack;

private:
  struct Start final : juce::Component {
    PaintTimer* owner = nullptr;
    void paint(juce::Graphics& g) override { owner->begin(g); }
  };
  Start start_;
  juce::Rectangle<int> clip_;
  Clock::time_point t0_{};
  double c0_ = 0.0;
};

// The editor in a window for `seconds` (3 by default), 100 balls playing, the canvas driven
// only by its vblank. B1.7: at `scale` (the editor's size), its paints timed (PaintTimer).
bool window_check(const char* png, double seconds = 3.0, double scale = 1.0,
                  const std::string& preset = {}, std::string shape = {}, int balls = 100) {
  constexpr double kSr = 48000.0;
  constexpr int kBlock = 32;
  BounceAudioProcessor proc;
  proc.setRateAndBufferSizeDetails(kSr, kBlock);
  proc.prepareToPlay(kSr, kBlock);
  proc.setSetup(with_balls(proc.getSetup(), balls, true));
  // B6.1: a factory preset by name instead of the 100-ball bowl.
  for (const auto& e : bounce::plugin::factory_presets()) {
    if (!preset.empty() && e.name == preset) {
      bounce::plugin::LiveSetup s;
      bounce::plugin::SetupLoadReport r;
      if (bounce::plugin::load_preset(e, s, r)) {
        proc.loadPreset(std::move(s));
      }
    }
  }
  std::unique_ptr<juce::AudioProcessorEditor> base(proc.createEditor());
  auto& ed = dynamic_cast<BounceAudioProcessorEditor&>(*base);
  ed.view().setNoteGuide(g_guide); // B7.2
  if (!g_controls) {
    for (auto* child : ed.view().getChildren()) {
      if (child->getTitle() != "Hide controls") continue;
      juce::Component::SafePointer<juce::Button> tab(dynamic_cast<juce::Button*>(child));
      const auto click = [tab] { if (tab != nullptr) tab->triggerClick(); };
      juce::Timer::callAfterDelay(240, click);
      if (g_reopen) juce::Timer::callAfterDelay(900, click);
    }
  }
  if (g_soft) {
    for (auto* child : ed.view().getChildren())
      if (child->getTitle() == "Soft ink")
        if (auto* btn = dynamic_cast<juce::Button*>(child)) btn->triggerClick();
  }
  // B7.5: a starting shape (NAME[:STEPS], e.g. steps-in-time:4), chosen as the menu does.
  if (!shape.empty()) {
    int steps = bounce::plugin::kDefaultShapeSteps;
    if (const auto colon = shape.find(':'); colon != std::string::npos) {
      steps = std::atoi(shape.c_str() + colon + 1);
      shape.resize(colon);
    }
    bool found = false;
    for (int k = 0; k < bounce::plugin::kLineShapeCount; ++k) {
      const auto kind = static_cast<bounce::plugin::LineShape>(k);
      std::string name(bounce::plugin::line_shape_name(kind));
      for (auto& c : name) {
        c = c == ' ' ? '-' : static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
      }
      if (name == shape) {
        found = ed.view().applyShape(kind, steps);
      }
    }
    std::printf("ink_bench: window: shape %s: %s\n", shape.c_str(), found ? "applied" : "NOT FOUND");
  }
  // B7.12: points added (split at a piece's middle) and handles deleted, as the keys do.
  const auto each = [](const std::string& list, auto&& f) {
    for (std::size_t at = 0; at < list.size();) {
      const auto comma = list.find(',', at);
      f(std::atoi(list.substr(at, comma - at).c_str()));
      at = comma == std::string::npos ? list.size() : comma + 1;
    }
  };
  each(g_splits, [&](int p) {
    std::printf("ink_bench: window: split after point %d: %s\n", p,
                ed.view().addPointAfter(p) ? "done" : "NOT DONE");
  });
  each(g_straighten, [&](int i) {
    std::printf("ink_bench: window: piece %d straightened: %s\n", i,
                ed.view().straightenPiece(i) ? "done" : "NOT DONE");
  });
  // B7.9: balls taken off the ball line, thrown (in turn; indices as they are then).
  const auto ball_args = [](const std::string& a, int& i, double& x, double& y) {
    return std::sscanf(a.c_str(), "%d:%lf,%lf", &i, &x, &y) == 3;
  };
  for (const auto& a : g_offs) {
    int i = 0;
    double x = 0.0, y = 0.0;
    const bool ok = ball_args(a, i, x, y) && ed.view().takeBallOff(i, x, y);
    std::printf("ink_bench: window: ball %s off the line: %s\n", a.c_str(), ok ? "done" : "NOT DONE");
  }
  for (const auto& a : g_throws) {
    int i = 0;
    double x = 0.0, y = 0.0;
    const bool ok = ball_args(a, i, x, y) && ed.view().throwBall(i, x, y);
    std::printf("ink_bench: window: ball %s thrown: %s\n", a.c_str(), ok ? "done" : "NOT DONE");
  }
  if (g_flight >= 0) {
    ed.view().showFlight(g_flight);
    const auto& f = ed.view().flightShown();
    std::printf("ink_bench: window: ball %d's first flight: %s at t %.4f s, x %.4f, y %.4f "
                "(gravity %.4f)\n",
                g_flight, f.hit ? "hits" : "meets no line", f.t, f.at.x, f.at.y,
                ed.view().playGravity());
  }
  if (g_choose.size() > 2 && g_choose[1] == ':') {
    const int i = std::atoi(g_choose.c_str() + 2);
    if (g_choose[0] == 'm') {
      ed.view().selectMiddle(i);
    } else if (g_choose[0] == 'b' || g_choose[0] == 't') {
      ed.view().selectBall(i, g_choose[0] == 't');
    } else {
      ed.view().selectPoint(i);
    }
    std::printf("ink_bench: window: chosen %s: status \"%s\"\n", g_choose.c_str(),
                ed.view().statusText().toRawUTF8());
  }
  ed.setSize(static_cast<int>(std::lround(BounceView::kBaseWidth * scale)),
             static_cast<int>(std::lround(BounceView::kBaseHeight * scale)));
  PaintTimer window;
  window.setOpaque(true); // the editor (not opaque, so this one's paint() runs) covers it all
  window.setSize(ed.getWidth(), ed.getHeight());
  window.addAndMakeVisible(ed);
  window.addToDesktop(0); // B5.7: no title bar (a fixed aspect ratio would count it in the height)
  window.setTopLeftPosition(60, 60);
  window.setVisible(true);
  if (g_octaves > 0) { // the Range parameter, as the rack sets it
    auto* range = proc.parameters().getParameter(bounce::plugin::param_id::kRange);
    range->setValueNotifyingHost(range->convertTo0to1(static_cast<float>(g_octaves)));
  }
  if (g_values) { // B7.7: the box beside the first joint
    ed.view().openValues(bounce::plugin::HandleRef{false, -1, 0, 2});
  } else if (g_drag_kind != 0) {
    // B7.8: grab the handle where it is drawn, hold it at (X, Y): the drag's snaps, guides and
    // words show as they would under the hand (the mouse is not let go). Once the window has
    // run 0.4 s, so the Range set above has reached the view.
    juce::Timer::callAfterDelay(400, [&] {
    const auto setup = proc.getSetup();
    const auto& segs = setup.curve.segments;
    bounce::core::curve::Vec2 w{};
    bool ok = false;
    if (g_drag_kind == 'p' && g_drag_index >= 0 &&
        g_drag_index < bounce::plugin::line_point_count(setup.curve)) {
      w = bounce::plugin::line_point(setup.curve, g_drag_index);
      ok = true;
    } else if (g_drag_kind == 'm' && g_drag_index >= 0 &&
               g_drag_index < static_cast<int>(segs.size())) {
      w = segs[static_cast<std::size_t>(g_drag_index)].control[1];
      ok = true;
    }
    auto& view = ed.view();
    float dx = 0.0f, dy = 0.0f, tx = 0.0f, ty = 0.0f;
    view.worldToScreen(w.x, w.y, dx, dy);
    view.worldToScreen(g_drag_x, g_drag_y, tx, ty);
    const bool ball_drag = g_drag_kind == 't' || g_drag_kind == 'b';
    if (ball_drag && bounce::plugin::is_single(setup, g_drag_index)) {
      // A single ball's throw head, to where the throw asked puts it (the arrow: the throw ×
      // kThrowArrowSeconds, from the ball's centre), or the ball itself to the place asked.
      const auto& init = setup.balls[static_cast<std::size_t>(g_drag_index)].init;
      w = {init.x0, init.y0};
      float ox = 0.0f, oy = 0.0f, ux = 0.0f, uy = 0.0f, bx = 0.0f, by = 0.0f;
      view.worldToScreen(0.0, 0.0, ox, oy);
      view.worldToScreen(1.0, 1.0, ux, uy);
      view.worldToScreen(init.x0, init.y0, bx, by);
      const auto c = view.ballCentre(g_drag_index);
      const float arrow = static_cast<float>(bounce::plugin::kThrowArrowSeconds);
      if (g_drag_kind == 't') {
        const auto head = view.throwHead(g_drag_index);
        dx = head.x;
        dy = head.y;
        tx = c.x + static_cast<float>(g_drag_x) * arrow * (ux - ox);
        ty = c.y + static_cast<float>(g_drag_y) * arrow * (uy - oy);
      } else {
        dx = c.x;
        dy = c.y;
        tx = c.x + (tx - bx);
        ty = c.y + (ty - by);
      }
      ok = true;
    }
    auto source = juce::Desktop::getInstance().getMainMouseSource();
    const auto event = [&](juce::Point<float> at, juce::Point<float> down, juce::ModifierKeys mods) {
      return juce::MouseEvent(source, at, mods, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, &view, &view,
                              juce::Time::getCurrentTime(), down, juce::Time::getCurrentTime(),
                              1, at != down);
    };
    if (g_drag_kind == 'f') {
      dragField(view, static_cast<int>(g_drag_x), g_drag_y);
      return;
    }
    const juce::Point<float> down(dx, dy), to(tx, ty);
    const auto mods = juce::ModifierKeys(juce::ModifierKeys::leftButtonModifier |
                                         (g_drag_cmd ? juce::ModifierKeys::commandModifier : 0));
    if (ok && ball_drag) {
      // A pixel a move, each timed: what the loop snap costs under the hand.
      view.mouseDown(event(down, down, juce::ModifierKeys(juce::ModifierKeys::leftButtonModifier)));
      const int moves = std::max(1, static_cast<int>(std::ceil(to.getDistanceFrom(down))));
      std::vector<double> ms;
      int paths = 0, snapped = 0;
      for (int i = 1; i <= moves; ++i) {
        const auto at = down + (to - down) * (static_cast<float>(i) / static_cast<float>(moves));
        const auto t0 = Clock::now();
        view.mouseDrag(event(i == moves ? to : at, down, mods));
        ms.push_back(std::chrono::duration<double, std::milli>(Clock::now() - t0).count());
        paths += view.loopSnap().previews;
        snapped += view.loopSnap().found ? 1 : 0;
      }
      std::sort(ms.begin(), ms.end());
      double sum = 0.0;
      for (const double m : ms) {
        sum += m;
      }
      const auto& ls = view.loopSnap();
      std::printf("ink_bench: window:   %d mouse moves: mean %.2f ms, median %.2f, p90 %.2f, worst "
                  "%.2f ms a move; %d snapped; the loop search solved %.1f paths a move\n",
                  moves, sum / moves, ms[ms.size() / 2], ms[ms.size() * 9 / 10], ms.back(),
                  snapped, static_cast<double>(paths) / moves);
      std::printf("ink_bench: window:   loop snap: %s", ls.found ? "found" : "none");
      if (ls.found) {
        std::printf(": %d hits a loop, %.2f px from the hand, %s%s", ls.loop_hits, ls.distance_px,
                    ls.on_line ? "on a line of loops" : "a point", ls.held ? ", held" : "");
      }
      view.handOverSetup();
      const auto held_setup = proc.getSetup();
      const auto& now = held_setup.balls[static_cast<std::size_t>(g_drag_index)].init;
      std::printf("; the ball: x %.12g, y %.12g, vx %.12g, vy %.12g; the paper says \"%s\"\n",
                  now.x0, now.y0, now.vx, now.vy, view.loopLabel().toRawUTF8());
    } else if (ok) {
      view.mouseDown(event(down, down, juce::ModifierKeys(juce::ModifierKeys::leftButtonModifier)));
      view.mouseDrag(event(down + (to - down) * 0.5f, down, mods));
      view.mouseDrag(event(to, down, mods));
    }
    std::printf("ink_bench: window: drag %c %d from (%.4f, %.4f) to (%.4f, %.4f)%s: %s\n",
                g_drag_kind, g_drag_index, w.x, w.y, g_drag_x, g_drag_y,
                g_drag_cmd ? " with cmd" : "", ok ? "held" : "NO SUCH HANDLE");
    std::printf("ink_bench: window:   the line's points:");
    for (int i = 0; i < bounce::plugin::line_point_count(setup.curve); ++i) {
      const auto q = bounce::plugin::line_point(setup.curve, i);
      std::printf(" %d (%.4g, %.4g)", i, q.x, q.y);
    }
    std::printf("\n");
    const auto& pr = view.proportions();
    for (const auto* q : {&pr.x, &pr.y}) {
      if (q->found()) {
        std::printf("ink_bench: window:   %s: %s, lands at %.12g (ratio %.15g, wanted %d/%d)\n",
                    q->axis == 0 ? "across" : "up",
                    bounce::plugin::proportion_label(*q).c_str(), q->value,
                    bounce::plugin::proportion_ratio(*q), q->a, q->b);
      }
    }
    for (const auto& label : view.snapLabels()) {
      std::printf("ink_bench: window:   says \"%s\"\n", label.toRawUTF8());
    }
    std::printf("ink_bench: window:   status \"%s\"\n", view.statusText().toRawUTF8());
    });
  } else if (!g_stopped) {
    proc.play();
  }

  std::atomic<bool> stop{false};
  std::thread audio([&] {
    juce::AudioBuffer<float> buffer(0, kBlock);
    juce::MidiBuffer midi;
    midi.ensureSize(2048);
    auto next = Clock::now();
    while (!stop.load()) {
      proc.processBlock(buffer, midi);
      midi.clear();
      next += std::chrono::microseconds(667); // 32 samples at 48 kHz
      std::this_thread::sleep_until(next);
    }
  });
  const double cpu0 = thread_cpu_ms();
  const auto wall0 = Clock::now();
  juce::Timer::callAfterDelay(static_cast<int>(seconds * 1000.0),
                              [] { juce::MessageManager::getInstance()->stopDispatchLoop(); });
  juce::MessageManager::getInstance()->runDispatchLoop();
  const double busy = thread_cpu_ms() - cpu0;
  const double wall = ms_since(wall0);
  stop.store(true);
  audio.join();
  {
    const auto& w = window;
    double rack_paints = 0.0;
    std::vector<double> rack_ms, paper_ms;
    for (std::size_t i = 0; i < w.ms.size(); ++i) {
      rack_paints += w.rack[i];
      (w.rack[i] > 0.0 ? rack_ms : paper_ms).push_back(w.cpu[i]);
    }
    std::printf("ink_bench: window: %.1f s, message thread CPU %.0f ms (%.1f %% of the time)\n",
                wall / 1000.0, busy, 100.0 * busy / wall);
    std::printf("ink_bench: window: %zu paints (%.1f a second): thread CPU ms mean %.3f p50 %.3f "
                "p95 %.3f max %.3f, %ld over 4 ms | wall ms mean %.3f max %.3f | area painted "
                "mean %.0f %% of the window\n",
                w.ms.size(), 1000.0 * static_cast<double>(w.ms.size()) / wall, mean(w.cpu),
                pct(w.cpu, 0.5), pct(w.cpu, 0.95), pct(w.cpu, 1.0),
                static_cast<long>(std::count_if(w.cpu.begin(), w.cpu.end(),
                                                [](double v) { return v >= 4.0; })),
                mean(w.ms), pct(w.ms, 1.0), 100.0 * mean(w.area));
    std::printf("ink_bench: window:   paints reaching the rack: %.0f (mean %.3f ms, max %.3f, %ld "
                "over 4 ms) | the paper alone: %zu (mean %.3f ms, max %.3f, %ld over 4 ms)\n",
                rack_paints, mean(rack_ms), pct(rack_ms, 1.0),
                static_cast<long>(std::count_if(rack_ms.begin(), rack_ms.end(),
                                                [](double v) { return v >= 4.0; })),
                paper_ms.size(), mean(paper_ms), pct(paper_ms, 1.0),
                static_cast<long>(std::count_if(paper_ms.begin(), paper_ms.end(),
                                                [](double v) { return v >= 4.0; })));
  }

  const auto& canvas = ed.inkCanvas();
  double display = 0.0;
  if (const auto* d = juce::Desktop::getInstance().getDisplays().getDisplayForRect(
          ed.getScreenBounds())) {
    display = d->scale;
  }
  const auto& buf = canvas.buffer();
  // B5.7: the canvas draws at the display's scale times the view's (the editor's size), D47: at most 3.
  const double want = bounce::plugin::InkCanvas::densityFor(display * ed.viewScale()); // D47: capped
  const bool built = buf.device_width() > 0 && canvas.density() == want;
  std::printf("ink_bench: window: editor %d x %d px (view scale %.3f), display scale %.2f, canvas "
              "density %.2f, paper %d x %d device px, last paint %.3f ms: %s\n",
              ed.getWidth(), ed.getHeight(), ed.viewScale(), display, canvas.density(),
              buf.device_width(), buf.device_height(), canvas.lastPaintMs(),
              built ? "built by its vblank frames at the display's density"
                    : "NOT BUILT (no vblank frame, or the density missed the display's)");
  if (png != nullptr && built) {
    const float k = static_cast<float>(canvas.density());
    const juce::Image snap = ed.createComponentSnapshot(ed.getLocalBounds(), true, k);
    juce::File file(juce::String::fromUTF8(png));
    file.deleteFile();
    juce::FileOutputStream out(file);
    juce::PNGImageFormat format;
    const bool saved = out.openedOk() && format.writeImageToStream(snap, out);
    std::printf("ink_bench: window: editor drawn at %.0fx into %s: %s\n", k, png,
                saved ? "saved" : "NOT SAVED");
  }
  window.removeFromDesktop();
  return built;
}

} // namespace

int main(int argc, char** argv) {
  if (argc >= 3 && std::strcmp(argv[1], "--window") == 0) {
    // --window <png> [--seconds S] [--scale K] [--preset NAME] (B1.7: the window's paints
    // timed; B6.1: a factory preset playing)
    double seconds = 3.0;
    double scale = 1.0;
    std::string preset, shape;
    int balls = 100;
    for (int i = 3; i + 1 < argc; i += 2) {
      if (std::strcmp(argv[i], "--seconds") == 0) {
        seconds = std::atof(argv[i + 1]);
      } else if (std::strcmp(argv[i], "--scale") == 0) {
        scale = std::atof(argv[i + 1]);
      } else if (std::strcmp(argv[i], "--ink") == 0) {
        g_soft = std::strcmp(argv[i + 1], "soft") == 0;
      } else if (std::strcmp(argv[i], "--controls") == 0) {
        g_reopen = std::strcmp(argv[i + 1], "reopen") == 0;
        g_controls = !g_reopen && std::strcmp(argv[i + 1], "hide") != 0;
      } else if (std::strcmp(argv[i], "--preset") == 0) {
        preset = argv[i + 1];
      } else if (std::strcmp(argv[i], "--shape") == 0) {
        shape = argv[i + 1]; // B7.5
      } else if (std::strcmp(argv[i], "--balls") == 0) {
        balls = std::atoi(argv[i + 1]);
      } else if (std::strcmp(argv[i], "--guide") == 0) {
        parse_guide(argv[i + 1]);
      } else if (std::strcmp(argv[i], "--drag") == 0) {
        if (!parse_drag(argv[i + 1])) {
          std::fprintf(stderr, "ink_bench: --drag wants p:I:X,Y, m:I:X,Y, t:I:VX,VY, b:I:X,Y or f:I:F,PX\n");
          return 2;
        }
      } else if (std::strcmp(argv[i], "--octaves") == 0) {
        g_octaves = std::atoi(argv[i + 1]);
      } else if (std::strcmp(argv[i], "--split") == 0) {
        g_splits = argv[i + 1];
      } else if (std::strcmp(argv[i], "--straighten") == 0) {
        g_straighten = argv[i + 1];
      } else if (std::strcmp(argv[i], "--choose") == 0) {
        g_choose = argv[i + 1];
      } else if (std::strcmp(argv[i], "--off") == 0) {
        g_offs.emplace_back(argv[i + 1]); // B7.9
      } else if (std::strcmp(argv[i], "--throw") == 0) {
        g_throws.emplace_back(argv[i + 1]);
      } else if (std::strcmp(argv[i], "--flight") == 0) {
        g_flight = std::atoi(argv[i + 1]);
      }
      if (std::strcmp(argv[i], "--stopped") == 0 || std::strcmp(argv[i], "--values") == 0 ||
          std::strcmp(argv[i], "--cmd") == 0) {
        --i; // takes no value
      }
    }
    for (int i = 3; i < argc; ++i) {
      g_stopped = g_stopped || std::strcmp(argv[i], "--stopped") == 0;
      g_values = g_values || std::strcmp(argv[i], "--values") == 0;
      g_drag_cmd = g_drag_cmd || std::strcmp(argv[i], "--cmd") == 0;
    }
    pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0);
    juce::ScopedJuceInitialiser_GUI juce_init;
    return window_check(argv[2], seconds, scale, preset, shape, balls) ? 0 : 1;
  }
  Options o;
  if (argc >= 2 && std::strcmp(argv[1], "--only-drag") == 0) {
    pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0);
    juce::ScopedJuceInitialiser_GUI juce_init;
    o.seconds = 60.0;
    o.drag_only = true;
    if (argc >= 4 && std::strcmp(argv[2], "--drag-events") == 0) {
      o.drag_events = std::atoi(argv[3]);
    }
    const EditRun run = edit(o, 120.0f, 0.05f);
    report("drag", run.drag, o);
    report_events("drag", run);
    return 0;
  }
  for (int i = 1; i + 1 < argc; i += 2) {
    const double v = std::atof(argv[i + 1]);
    if (std::strcmp(argv[i], "--density") == 0) {
      o.density = v;
    } else if (std::strcmp(argv[i], "--seconds") == 0) {
      o.seconds = v;
    } else if (std::strcmp(argv[i], "--fps") == 0) {
      o.fps = v;
    } else if (std::strcmp(argv[i], "--scale") == 0) {
      o.scale = v;
    } else if (std::strcmp(argv[i], "--ink") == 0) {
      g_soft = std::strcmp(argv[i + 1], "soft") == 0;
    } else if (std::strcmp(argv[i], "--hits-ab") == 0) {
      o.hits_ab = v != 0.0;
    } else if (std::strcmp(argv[i], "--trace-ab") == 0) {
      o.trace_ab = v != 0.0;
    } else if (std::strcmp(argv[i], "--overlay-ab") == 0) {
      o.overlay_ab = v != 0.0;
    } else if (std::strcmp(argv[i], "--drag-events") == 0) {
      o.drag_events = static_cast<int>(v);
    } else if (std::strcmp(argv[i], "--frames") == 0) {
      o.frames = argv[i + 1];
    } else if (std::strcmp(argv[i], "--guide") == 0) {
      parse_guide(argv[i + 1]);
    }
  }
  // An app's message thread runs at this priority (and so on the performance cores); a
  // command-line tool's main thread does not unless asked.
  pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0);
  juce::ScopedJuceInitialiser_GUI juce_init;
  {
    const int w = static_cast<int>(std::lround(BounceView::kBaseWidth * o.scale));
    const int h = static_cast<int>(std::lround(BounceView::kBaseHeight * o.scale));
    std::printf("ink_bench: editor %d x %d px, density %.2f, %.0f s at %.0f fps, 100 balls, "
                "guide %s\n",
                w, h, o.density, o.seconds, o.fps,
                g_guide == bounce::plugin::guide::Look::Off ? "off" : "on");
  }
  if (o.overlay_ab) { // B1.7: only the A/B, the play scenarios
    for (const bool bowl : {false, true}) {
      Series full;
      const Series clip = play(o, bowl, true, true, &full);
      report(bowl ? "bowl-clip" : "play-clip", clip, o);
      report(bowl ? "bowl-full" : "play-full", full, o);
    }
    return 0;
  }
  const Series line = play(o, false);
  report("play", line, o);
  if (o.hits_ab) {
    report("play-0hit", play(o, false, false), o);
  }
  if (o.trace_ab) {
    report("play-0trc", play(o, false, true, false), o);
  }
  const Series bowl = play(o, true);
  report("play-bowl", bowl, o);
  if (o.hits_ab) {
    report("bowl-0hit", play(o, true, false), o);
  }
  if (o.trace_ab) {
    report("bowl-0trc", play(o, true, true, false), o);
  }
  // The B5.2 drag (up to 6 px a frame), then a fast one (up to 70 px a frame).
  const EditRun slow = edit(o, 120.0f, 0.05f);
  report("drag", slow.drag, o);
  report_events("drag", slow);
  report("settle", slow.settle, o);
  std::printf("ink_bench: settle     the bank in place %.0f ms after the handle was let go%s\n",
              1000.0 * static_cast<double>(slow.settle.cpu.size()) / o.fps,
              slow.settled ? "" : " (NOT SETTLED within 5 s)");
  report("still", slow.still, o);
  const EditRun fast = edit(o, 240.0f, 0.3f);
  report("drag-fast", fast.drag, o);
  report_events("drag-fast", fast);
  report("settle-fst", fast.settle, o);
  std::printf("ink_bench: settle     the bank in place %.0f ms after the handle was let go%s\n",
              1000.0 * static_cast<double>(fast.settle.cpu.size()) / o.fps,
              fast.settled ? "" : " (NOT SETTLED within 5 s)");
  const auto under = [](const Series& x) { return pct(x.cpu, 1.0) < 4.0; };
  const bool ok = under(line) && under(bowl) && under(slow.drag) && under(slow.settle) &&
                  under(fast.drag) && under(fast.settle) && slow.settled && fast.settled &&
                  slow.still.idle == static_cast<int>(slow.still.cpu.size());
  std::printf("ink_bench: %s\n",
              ok ? "OK (every frame under 4 ms of thread CPU; the bank settles; still frames do "
                   "nothing)"
                 : "OVER BUDGET, not settled, or still frames did work");
  return ok ? 0 : 1;
}
