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
//   bounce-ink-bench --window <file.png>      (or --window-dark: on dark paper)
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
  double scale = 1.0; // editor size, 1 = 1220 x 660
};

struct Series {
  std::vector<double> update, flush, paint, total;
  std::vector<double> stamps, patches, tiles, image, cpu;
  int idle = 0; // frames with nothing to do

  void add(const bounce::plugin::InkCanvas::FrameStats& st, double paint_ms, double image_ms,
           double cpu_ms) {
    image.push_back(image_ms);
    cpu.push_back(cpu_ms);
    patches.push_back(static_cast<double>(st.patches));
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
              "p99 %.3f max %.3f  (budget 4 ms: %s)\n",
              name, s.cpu.size(), s.idle, mean(s.cpu), pct(s.cpu, 0.5), pct(s.cpu, 0.95),
              pct(s.cpu, 0.99), pct(s.cpu, 1.0), pct(s.cpu, 1.0) < 4.0 ? "max under" : "MAX OVER");
  std::printf("ink_bench: %-10s   wall ms: mean %.3f p50 %.3f p95 %.3f p99 %.3f max %.3f\n", name,
              mean(s.total), pct(s.total, 0.5), pct(s.total, 0.95), pct(s.total, 0.99),
              pct(s.total, 1.0));
  std::printf("ink_bench: %-10s   update mean %.3f max %.3f | tiles mean %.3f max %.3f | "
              "paint mean %.3f max %.3f (of which the image: mean %.3f max %.3f) | stamps/frame mean %.0f max %.0f | patches/frame "
              "mean %.0f max %.0f | tiles/frame mean %.0f max %.0f | density %.2f, %.0f fps\n",
              name, mean(s.update), pct(s.update, 1.0), mean(s.flush), pct(s.flush, 1.0),
              mean(s.paint), pct(s.paint, 1.0), mean(s.image), pct(s.image, 1.0), mean(s.stamps), pct(s.stamps, 1.0), mean(s.patches),
              pct(s.patches, 1.0),
              mean(s.tiles), pct(s.tiles, 1.0), o.density, o.fps);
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
    g.reduceClipRegion(dirty.getBounds() + canvas.getPosition());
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
Series play(const Options& o, bool bowl) {
  constexpr double kSr = 48000.0;
  constexpr int kBlock = 32;
  BounceAudioProcessor proc;
  proc.setRateAndBufferSizeDetails(kSr, kBlock);
  proc.prepareToPlay(kSr, kBlock);
  proc.setSetup(with_balls(proc.getSetup(), 100, bowl));
  std::unique_ptr<juce::AudioProcessorEditor> base(proc.createEditor());
  auto& ed = dynamic_cast<BounceAudioProcessorEditor&>(*base);
  ed.setSize(static_cast<int>(std::lround(1220 * o.scale)),
             static_cast<int>(std::lround(660 * o.scale)));
  ed.inkCanvas().setFixedDensity(o.density);
  juce::Image target(juce::Image::ARGB, static_cast<int>(std::lround(ed.getWidth() * o.density)),
                     static_cast<int>(std::lround(ed.getHeight() * o.density)), true,
                     juce::NativeImageType());
  // The first frame stamps everything (the paper is new): not counted.
  ed.inkFrame();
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
    const double c0 = thread_cpu_ms();
    const auto st = ed.inkFrame();
    const double paint_ms = paint_dirty(ed, target, o.density);
    s.add(st, paint_ms, ed.inkCanvas().lastPaintMs(), thread_cpu_ms() - c0);
  }
  return s;
}

// 100 balls at rest on the ball line while the line's centre handle is dragged up and down
// (the line's grains lifted and stamped again every frame); then `still` frames with
// nothing moving.
void edit(const Options& o, Series& drag, Series& still) {
  BounceAudioProcessor proc;
  proc.setRateAndBufferSizeDetails(48000.0, 32);
  proc.prepareToPlay(48000.0, 32);
  proc.setSetup(with_balls(proc.getSetup(), 100, false));
  std::unique_ptr<juce::AudioProcessorEditor> base(proc.createEditor());
  auto& ed = dynamic_cast<BounceAudioProcessorEditor&>(*base);
  ed.setSize(static_cast<int>(std::lround(1220 * o.scale)),
             static_cast<int>(std::lround(660 * o.scale)));
  ed.inkCanvas().setFixedDensity(o.density);
  juce::Image target(juce::Image::ARGB, static_cast<int>(std::lround(ed.getWidth() * o.density)),
                     static_cast<int>(std::lround(ed.getHeight() * o.density)), true,
                     juce::NativeImageType());
  ed.inkFrame();
  paint_dirty(ed, target, o.density);

  // Where the editor draws the centre handle (segment 0's last control, at x = 0), with
  // the editor's viewport (x -6.5 … 6.5, y -1 … 8) over the canvas.
  const auto setup = proc.getSetup();
  const auto c = setup.curve.segments[0].control[2];
  const auto r = ed.inkCanvas().getBounds().toFloat();
  const float hx = r.getX() + static_cast<float>((c.x + 6.5) / 13.0) * r.getWidth();
  const float hy = r.getBottom() - static_cast<float>((c.y + 1.0) / 9.0) * r.getHeight();
  auto source = juce::Desktop::getInstance().getMainMouseSource();
  auto event = [&](juce::Point<float> at, juce::Point<float> down) {
    return juce::MouseEvent(source, at, {}, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, &ed, &ed,
                            juce::Time::getCurrentTime(), down, juce::Time::getCurrentTime(), 1,
                            at != down);
  };
  const juce::Point<float> down(hx, hy);
  ed.mouseDown(event(down, down));
  const long frames = static_cast<long>(std::min(o.seconds, 10.0) * o.fps);
  for (long f = 0; f < frames; ++f) {
    const float dy = 120.0f * std::sin(static_cast<float>(f) * 0.05f) - 60.0f;
    ed.mouseDrag(event(down + juce::Point<float>(0.0f, dy), down));
    const double c0 = thread_cpu_ms();
    const auto st = ed.inkFrame();
    const double paint_ms = paint_dirty(ed, target, o.density);
    drag.add(st, paint_ms, ed.inkCanvas().lastPaintMs(), thread_cpu_ms() - c0);
  }
  ed.mouseUp(event(down, down));
  ed.inkFrame();
  paint_dirty(ed, target, o.density);
  for (long f = 0; f < static_cast<long>(o.fps * 5.0); ++f) {
    const double c0 = thread_cpu_ms();
    const auto st = ed.inkFrame();
    const double paint_ms = paint_dirty(ed, target, o.density);
    still.add(st, paint_ms, 0.0, thread_cpu_ms() - c0);
  }
}

// The editor in a window for 3 s, 100 balls playing, the canvas driven only by its vblank.
bool window_check(const char* png, bool dark) {
  constexpr double kSr = 48000.0;
  constexpr int kBlock = 32;
  BounceAudioProcessor proc;
  proc.setRateAndBufferSizeDetails(kSr, kBlock);
  proc.prepareToPlay(kSr, kBlock);
  proc.setSetup(with_balls(proc.getSetup(), 100, true));
  std::unique_ptr<juce::AudioProcessorEditor> base(proc.createEditor());
  auto& ed = dynamic_cast<BounceAudioProcessorEditor&>(*base);
  ed.setOpaque(true);
  if (dark) {
    ed.inkCanvas().setPaper(bounce::plugin::ink::Paper::Dark); // as the Dark paper switch does
  }
  ed.addToDesktop(juce::ComponentPeer::windowHasTitleBar);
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
  const bool built = buf.device_width() > 0 && canvas.density() == display;
  std::printf("ink_bench: window: display scale %.2f, canvas density %.2f, paper %d x %d device "
              "px, last paint %.3f ms: %s\n",
              display, canvas.density(), buf.device_width(), buf.device_height(),
              canvas.lastPaintMs(),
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
  if (argc == 3 && (std::strcmp(argv[1], "--window") == 0 ||
                    std::strcmp(argv[1], "--window-dark") == 0)) {
    pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0);
    juce::ScopedJuceInitialiser_GUI juce_init;
    return window_check(argv[2], std::strcmp(argv[1], "--window-dark") == 0) ? 0 : 1;
  }
  Options o;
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
    }
  }
  // An app's message thread runs at this priority (and so on the performance cores); a
  // command-line tool's main thread does not unless asked.
  pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0);
  juce::ScopedJuceInitialiser_GUI juce_init;
  {
    const int w = static_cast<int>(std::lround(1220 * o.scale));
    const int h = static_cast<int>(std::lround(660 * o.scale));
    std::printf("ink_bench: editor %d x %d px, density %.2f, %.0f s at %.0f fps, 100 balls\n", w,
                h, o.density, o.seconds, o.fps);
  }
  const Series line = play(o, false);
  report("play", line, o);
  const Series bowl = play(o, true);
  report("play-bowl", bowl, o);
  Series drag, still;
  edit(o, drag, still);
  report("drag", drag, o);
  report("still", still, o);
  const bool ok = pct(line.cpu, 1.0) < 4.0 && pct(bowl.cpu, 1.0) < 4.0 &&
                  pct(drag.cpu, 1.0) < 4.0 && still.idle == static_cast<int>(still.cpu.size());
  std::printf("ink_bench: %s\n",
              ok ? "OK (every frame under 4 ms of thread CPU; still frames do nothing)"
                 : "OVER BUDGET or still frames did work");
  return ok ? 0 : 1;
}
