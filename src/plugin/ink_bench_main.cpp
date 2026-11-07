// SPDX-License-Identifier: GPL-3.0-only
// B5.2: what one frame of the ink canvas costs on this machine. The real processor and
// editor, without a window: processBlock moves the balls (48 kHz, 32-sample blocks, one
// frame's worth between frames), the editor's inkFrame() lifts and stamps what moved and
// sends the dirty tiles into the canvas's image, then the editor is painted, clipped to the
// bounding box of those tiles (macOS merges a window's dirty rectangles into one), into a
// CoreGraphics bitmap at the same density, as the window would be painted.
//
// Not a ctest: timings depend on the machine. Run it by hand; the numbers go into the journal.
//   bounce-ink-bench [--density 2] [--seconds 60] [--fps 60] [--scale 1]
//   bounce-ink-bench --window <file.png>
//   bounce-ink-bench --only-drag              (the slow drag alone for 60 s, to profile it)
//   bounce-ink-bench --hits-ab 1 [...]        (B5.4: each play scenario also run with its hits
//                                              taken away before the editor sees them)
//   bounce-ink-bench --trace-ab 1 [...]       (B5.5: each play scenario also run with the
//                                              orbit trace off)
//   bounce-ink-bench --glow-ab 1 [...]        (B5.6: each play scenario also run with the
//                                              struck zones not lit)
// B5.3: the drags rake the line's sand bank; after each, frames run until it has settled
// (`settle`), and the drag events themselves (mouseDrag, which hands the setup to the
// processor) are timed apart from the frames.
// B5.4: in the play scenarios every hit throws dust and darkens its spot; the hits per
// second, the dust in flight and the resting grains are reported.
// B5.5: every flight prints the orbit trace; its grains on the paper and laid a frame are
// reported.
// B5.6: every hit lights its zone's stretches of the line; the grains lit are reported.
// --window puts the editor in a real window for 3 s, with a thread calling processBlock as an
// audio thread would, and nothing else driving it: the canvas must be built at the display's
// density by its vertical-blank frames alone. Then the editor is drawn at that density into
// <file.png> (through paint(), not a screen capture), to look at.
#include "PluginEditor.hpp"
#include "PluginProcessor.hpp"

#include <juce_events/juce_events.h>

#include <pthread.h>
#include <time.h>

#include <juce_graphics/juce_graphics.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <thread>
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

struct Options {
  double density = 2.0;
  double seconds = 60.0;
  double fps = 60.0;
  double scale = 1.0; // editor size, 1 = 1220 x 704 (B5.7: the view scaled as a whole)
  bool drag_only = false; // --only-drag: the drag scenario alone, for 60 s (to profile it)
  bool hits_ab = false;   // --hits-ab 1: the play scenarios again without hits (B5.4)
  bool trace_ab = false;  // --trace-ab 1: the play scenarios again without the trace (B5.5)
  bool glow_ab = false;   // --glow-ab 1: the play scenarios again without the lit zones (B5.6)
};

struct Series {
  std::vector<double> update, flush, paint, total;
  std::vector<double> stamps, patches, tiles, image, cpu, rake;
  std::vector<double> strikes, dust, resting; // B5.4
  std::vector<double> trace, traced;          // B5.5
  std::vector<double> glow;                   // B5.6
  int idle = 0; // frames with nothing to do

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
    glow.push_back(static_cast<double>(st.glow));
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

void report(const char* name, const Series& s, const Options& o) {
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
  if (pct(s.glow, 1.0) > 0.0) { // B5.6
    std::printf("ink_bench: %-10s   lit zones: grains on the paper mean %.0f max %.0f\n", name,
                mean(s.glow), pct(s.glow, 1.0));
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
Series play(const Options& o, bool bowl, bool hits = true, bool trace = true, bool glow = true) {
  constexpr double kSr = 48000.0;
  constexpr int kBlock = 32;
  BounceAudioProcessor proc;
  proc.setRateAndBufferSizeDetails(kSr, kBlock);
  proc.prepareToPlay(kSr, kBlock);
  proc.setSetup(with_balls(proc.getSetup(), 100, bowl));
  std::unique_ptr<juce::AudioProcessorEditor> base(proc.createEditor());
  auto& ed = dynamic_cast<BounceAudioProcessorEditor&>(*base);
  ed.setSize(static_cast<int>(std::lround(BounceView::kBaseWidth * o.scale)),
             static_cast<int>(std::lround(BounceView::kBaseHeight * o.scale)));
  ed.inkCanvas().setFixedDensity(o.density);
  ed.setOrbitTrace(trace);
  ed.setZoneGlow(glow);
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
    const double c0 = thread_cpu_ms();
    const auto st = ed.inkFrame(static_cast<double>(f + 1) / o.fps);
    const double paint_ms = paint_dirty(ed, target, o.density);
    s.add(st, paint_ms, ed.inkCanvas().lastPaintMs(), thread_cpu_ms() - c0);
  }
  return s;
}

// 100 balls at rest on the ball line while the line's centre handle is dragged up and down
// (B5.3: the bank's grains raked towards the line every frame): `amplitude` px about 60 px
// above where it starts, `rate` radians of the swing a frame. Then the handle is let go and
// frames run until the bank has settled (`settle`), then `still` frames with nothing moving.
struct EditRun {
  Series drag, settle, still;
  std::vector<double> event_cpu; // each mouseDrag (the setup handed to the processor), ms
  bool settled = false;
};

void report_events(const char* name, const EditRun& run) {
  std::printf("ink_bench: %-10s   the drag event itself (mouseDrag: snaps, setSetup), thread CPU "
              "ms: mean %.3f p50 %.3f max %.3f  (outside the frame above)\n",
              name, mean(run.event_cpu), pct(run.event_cpu, 0.5), pct(run.event_cpu, 1.0));
}

EditRun edit(const Options& o, float amplitude, float rate) {
  EditRun run;
  BounceAudioProcessor proc;
  proc.setRateAndBufferSizeDetails(48000.0, 32);
  proc.prepareToPlay(48000.0, 32);
  proc.setSetup(with_balls(proc.getSetup(), 100, false));
  std::unique_ptr<juce::AudioProcessorEditor> base(proc.createEditor());
  auto& ed = dynamic_cast<BounceAudioProcessorEditor&>(*base);
  ed.setSize(static_cast<int>(std::lround(BounceView::kBaseWidth * o.scale)),
             static_cast<int>(std::lround(BounceView::kBaseHeight * o.scale)));
  ed.inkCanvas().setFixedDensity(o.density);
  juce::Image target(juce::Image::ARGB, static_cast<int>(std::lround(ed.getWidth() * o.density)),
                     static_cast<int>(std::lround(ed.getHeight() * o.density)), true,
                     juce::NativeImageType());
  long f = 0;
  auto now = [&] { return static_cast<double>(f) / o.fps; };
  ed.inkFrame(now());
  paint_dirty(ed, target, o.density);

  // Where the editor draws the centre handle (segment 0's last control, at x = 0), with
  // the editor's viewport (x -6.5 … 6.5, y -1 … 8) over the canvas.
  const auto setup = proc.getSetup();
  const auto c = setup.curve.segments[0].control[2];
  const auto r = ed.inkCanvas().getBounds().toFloat();
  const float hx = r.getX() + static_cast<float>((c.x + 6.5) / 13.0) * r.getWidth();
  const float hy = r.getBottom() - static_cast<float>((c.y + 1.0) / 9.0) * r.getHeight();
  auto source = juce::Desktop::getInstance().getMainMouseSource();
  auto& view = ed.view(); // B5.7: the editor's contents (the canvas's coordinates are its)
  auto event = [&](juce::Point<float> at, juce::Point<float> down) {
    return juce::MouseEvent(source, at, {}, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, &view, &view,
                            juce::Time::getCurrentTime(), down, juce::Time::getCurrentTime(), 1,
                            at != down);
  };
  auto measure = [&](Series& into) {
    ++f;
    const double c0 = thread_cpu_ms();
    const auto st = ed.inkFrame(now());
    const double paint_ms = paint_dirty(ed, target, o.density);
    into.add(st, paint_ms, ed.inkCanvas().lastPaintMs(), thread_cpu_ms() - c0);
    return st;
  };
  const juce::Point<float> down(hx, hy);
  view.mouseDown(event(down, down));
  const long frames = static_cast<long>((o.drag_only ? o.seconds : std::min(o.seconds, 10.0)) * o.fps);
  for (long i = 0; i < frames; ++i) {
    const float dy = amplitude * std::sin(static_cast<float>(i) * rate) - 60.0f;
    const double e0 = thread_cpu_ms();
    view.mouseDrag(event(down + juce::Point<float>(0.0f, dy), down));
    run.event_cpu.push_back(thread_cpu_ms() - e0);
    measure(run.drag);
  }
  view.mouseUp(event(down, down));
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

// The editor in a window for 3 s, 100 balls playing, the canvas driven only by its vblank.
bool window_check(const char* png) {
  constexpr double kSr = 48000.0;
  constexpr int kBlock = 32;
  BounceAudioProcessor proc;
  proc.setRateAndBufferSizeDetails(kSr, kBlock);
  proc.prepareToPlay(kSr, kBlock);
  proc.setSetup(with_balls(proc.getSetup(), 100, true));
  std::unique_ptr<juce::AudioProcessorEditor> base(proc.createEditor());
  auto& ed = dynamic_cast<BounceAudioProcessorEditor&>(*base);
  ed.setOpaque(true);
  ed.addToDesktop(0); // B5.7: no title bar (a fixed aspect ratio would count it in the height)
  ed.setTopLeftPosition(60, 60);
  ed.setVisible(true);
  proc.play();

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
  juce::Timer::callAfterDelay(3000, [] { juce::MessageManager::getInstance()->stopDispatchLoop(); });
  juce::MessageManager::getInstance()->runDispatchLoop();
  stop.store(true);
  audio.join();

  const auto& canvas = ed.inkCanvas();
  double display = 0.0;
  if (const auto* d = juce::Desktop::getInstance().getDisplays().getDisplayForRect(
          ed.getScreenBounds())) {
    display = d->scale;
  }
  const auto& buf = canvas.buffer();
  // B5.7: the canvas draws at the display's scale times the view's (the editor's size).
  const double want = std::clamp(std::round(display * ed.viewScale() * 4.0) / 4.0, 1.0, 4.0);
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
  ed.removeFromDesktop();
  return built;
}

} // namespace

int main(int argc, char** argv) {
  if (argc == 3 && std::strcmp(argv[1], "--window") == 0) {
    pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0);
    juce::ScopedJuceInitialiser_GUI juce_init;
    return window_check(argv[2]) ? 0 : 1;
  }
  Options o;
  if (argc >= 2 && std::strcmp(argv[1], "--only-drag") == 0) {
    pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0);
    juce::ScopedJuceInitialiser_GUI juce_init;
    o.seconds = 60.0;
    o.drag_only = true;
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
    } else if (std::strcmp(argv[i], "--hits-ab") == 0) {
      o.hits_ab = v != 0.0;
    } else if (std::strcmp(argv[i], "--trace-ab") == 0) {
      o.trace_ab = v != 0.0;
    } else if (std::strcmp(argv[i], "--glow-ab") == 0) {
      o.glow_ab = v != 0.0;
    }
  }
  // An app's message thread runs at this priority (and so on the performance cores); a
  // command-line tool's main thread does not unless asked.
  pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0);
  juce::ScopedJuceInitialiser_GUI juce_init;
  {
    const int w = static_cast<int>(std::lround(BounceView::kBaseWidth * o.scale));
    const int h = static_cast<int>(std::lround(BounceView::kBaseHeight * o.scale));
    std::printf("ink_bench: editor %d x %d px, density %.2f, %.0f s at %.0f fps, 100 balls\n", w,
                h, o.density, o.seconds, o.fps);
  }
  const Series line = play(o, false);
  report("play", line, o);
  if (o.hits_ab) {
    report("play-0hit", play(o, false, false), o);
  }
  if (o.trace_ab) {
    report("play-0trc", play(o, false, true, false), o);
  }
  if (o.glow_ab) {
    report("play-0glw", play(o, false, true, true, false), o);
  }
  const Series bowl = play(o, true);
  report("play-bowl", bowl, o);
  if (o.hits_ab) {
    report("bowl-0hit", play(o, true, false), o);
  }
  if (o.trace_ab) {
    report("bowl-0trc", play(o, true, true, false), o);
  }
  if (o.glow_ab) {
    report("bowl-0glw", play(o, true, true, true, false), o);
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
  report("settle", fast.settle, o);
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
