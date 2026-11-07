// SPDX-License-Identifier: GPL-3.0-only
// B5.7: the editor's controls and type, checked headless (no window): the real processor and
// editor, as a host opens them.
//   1. Sizes: the editor opens at the saved size; its limits are 0.75 and 2 times the base
//      size, at the base proportions; at every size the view is scaled as a whole and the ink
//      canvas draws at that scale (times the display's).
//   2. Controls: every control is on the keyboard's Tab path, has a name for screen readers,
//      lies inside the editor, and is drawn by the ink LookAndFeel (controls in a sans serif,
//      the header's name in IM Fell).
//   3. The view: white paper only; the trace switch and the size go into the host's state and
//      come back from it, also into an editor that is open when the host restores.
//   4. Reduced motion: an edit of the line is raked over many frames (eased), or with reduced
//      motion jumps into place within the per-frame cap's few frames.
// Exit 0 when everything holds.
#include "PluginEditor.hpp"
#include "PluginProcessor.hpp"

#include <juce_events/juce_events.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <memory>
#include <vector>

namespace {

using bounce::plugin::BounceAudioProcessor;
using bounce::plugin::BounceAudioProcessorEditor;
using bounce::plugin::BounceView;
using bounce::plugin::ViewPrefs;
namespace ink = bounce::plugin::ink;

int failures = 0;

void check(bool ok, const char* what) {
  std::printf("editor_check: %-4s %s\n", ok ? "ok" : "FAIL", what);
  if (!ok) {
    ++failures;
  }
}

std::unique_ptr<BounceAudioProcessorEditor> open_editor(BounceAudioProcessor& proc) {
  std::unique_ptr<juce::AudioProcessorEditor> base(proc.createEditor());
  auto* ed = dynamic_cast<BounceAudioProcessorEditor*>(base.get());
  if (ed == nullptr) {
    return nullptr;
  }
  base.release();
  return std::unique_ptr<BounceAudioProcessorEditor>(ed);
}

// A child of the view by its accessible title (the switches are the view's own).
template <typename T>
T* find_titled(juce::Component& root, const juce::String& title) {
  for (auto* c : root.getChildren()) {
    if (auto* t = dynamic_cast<T*>(c); t != nullptr && c->getTitle() == title) {
      return t;
    }
  }
  return nullptr;
}

// Lets the message loop run for `ms` (the view's 30 Hz timer picks up a restored state).
void run_messages(int ms) {
  // runDispatchLoop() returns at once in this console app; runDispatchLoopUntil() pumps.
  const double t0 = juce::Time::getMillisecondCounterHiRes();
  juce::MessageManager::getInstance()->runDispatchLoopUntil(ms);
  std::printf("editor_check: message loop ran %.0f ms\n",
              juce::Time::getMillisecondCounterHiRes() - t0);
}

void sizes() {
  std::printf("-- sizes\n");
  constexpr int bw = BounceView::kBaseWidth;
  constexpr int bh = BounceView::kBaseHeight;
  for (const double s : {0.75, 1.0, 1.5, 2.0}) {
    BounceAudioProcessor proc;
    ViewPrefs v = proc.viewPrefs();
    v.scale = s;
    proc.setViewPrefs(v);
    auto ed = open_editor(proc);
    ed->inkCanvas().setFixedDensity(0.0);
    const int w = static_cast<int>(std::lround(bw * s));
    const int h = static_cast<int>(std::lround(bh * s));
    const double k = juce::Component::getApproximateScaleFactorForComponent(&ed->inkCanvas());
    ed->inkFrame(0.0);
    const double density = ed->inkCanvas().density();
    std::printf("editor_check: saved scale %.2f: editor %d x %d px, view scale %.3f, canvas "
                "scale %.3f, ink density %.2f (headless display 1x), paper %d x %d device px\n",
                s, ed->getWidth(), ed->getHeight(), ed->viewScale(), k, density,
                ed->inkCanvas().buffer().device_width(), ed->inkCanvas().buffer().device_height());
    check(ed->getWidth() == w && ed->getHeight() == h, "opens at the saved size");
    check(std::abs(ed->viewScale() - s) < 1e-9 && std::abs(k - s) < 1e-6,
          "the view and its canvas are scaled as a whole");
    check(density == std::clamp(std::round(s * 4.0) / 4.0, 1.0, 4.0),
          "the ink is drawn at that scale");
  }
  BounceAudioProcessor proc;
  auto ed = open_editor(proc);
  auto* c = ed->getConstrainer();
  std::printf("editor_check: limits %d x %d … %d x %d px, resizable %d\n", c->getMinimumWidth(),
              c->getMinimumHeight(), c->getMaximumWidth(), c->getMaximumHeight(),
              ed->isResizable() ? 1 : 0);
  check(ed->isResizable(), "resizable");
  check(c->getMinimumWidth() == 915 && c->getMinimumHeight() == 528 &&
            c->getMaximumWidth() == 2440 && c->getMaximumHeight() == 1408,
        "limits 0.75 to 2 times 1220 x 704");
  // Asked for sizes past the limits or out of proportion, the constrainer answers.
  for (const auto& want : {juce::Rectangle<int>(0, 0, 3000, 900), juce::Rectangle<int>(0, 0, 400, 400),
                           juce::Rectangle<int>(0, 0, 1600, 704)}) {
    auto r = want;
    c->checkBounds(r, ed->getBounds(), juce::Desktop::getInstance().getDisplays().getTotalBounds(true),
                   false, false, true, true);
    ed->setBounds(r);
    const double ratio = static_cast<double>(ed->getWidth()) / ed->getHeight();
    std::printf("editor_check: asked %d x %d, got %d x %d (ratio %.4f, base %.4f), view scale %.3f, "
                "saved %.3f\n",
                want.getWidth(), want.getHeight(), ed->getWidth(), ed->getHeight(), ratio,
                static_cast<double>(bw) / bh, ed->viewScale(), proc.viewPrefs().scale);
    check(ed->getWidth() >= 915 && ed->getWidth() <= 2440 && std::abs(ratio - 1220.0 / 704.0) < 0.003,
          "kept within the limits, in proportion");
    check(std::abs(proc.viewPrefs().scale - ed->viewScale()) < 1e-9, "the new size is saved");
  }
}

void controls() {
  std::printf("-- controls\n");
  BounceAudioProcessor proc;
  auto ed = open_editor(proc);
  auto& view = ed->view();
  auto traverser = view.createKeyboardFocusTraverser();
  const auto path = traverser->getAllComponents(&view);
  int on_path = 0;
  int controls_seen = 0;
  bool all_named = true;
  bool all_inside = true;
  bool all_ink = true;
  juce::String order;
  for (auto* c : path) {
    ++on_path;
    order << (order.isEmpty() ? "" : " > ") << c->getTitle();
    all_named = all_named && c->getTitle().isNotEmpty();
    all_inside = all_inside && view.getLocalBounds().contains(c->getBoundsInParent());
    all_ink = all_ink && &c->getLookAndFeel() == &ed->look();
  }
  // Every control of the view, whether or not shown (the Standalone app hides the host's
  // transport): buttons, sliders and lists.
  int missing = 0;
  for (auto* c : view.getChildren()) {
    const bool control = dynamic_cast<juce::Button*>(c) != nullptr ||
                         dynamic_cast<juce::Slider*>(c) != nullptr ||
                         dynamic_cast<juce::ComboBox*>(c) != nullptr;
    if (!control || !c->isVisible()) {
      continue;
    }
    ++controls_seen;
    if (std::find(path.begin(), path.end(), c) == path.end()) {
      ++missing;
      std::printf("editor_check: not on the Tab path: %s\n", c->getTitle().toRawUTF8());
    }
  }
  std::printf("editor_check: Tab path (%d): %s\n", on_path, order.toRawUTF8());
  std::printf("editor_check: visible controls %d, missing from the path %d\n", controls_seen, missing);
  check(missing == 0 && controls_seen > 20, "every visible control is on the Tab path");
  check(all_named, "every control on the path has a name");
  check(all_inside, "every control lies inside the editor");
  check(all_ink, "every control is drawn by the ink LookAndFeel");
  const auto type = bounce::plugin::InkLookAndFeel::type(20.0f);
  const auto brand = bounce::plugin::InkLookAndFeel::brand(20.0f);
  std::printf("editor_check: type: controls %s, header name %s\n",
              type.getTypefaceName().toRawUTF8(), brand.getTypefaceName().toRawUTF8());
  check(!type.getTypefaceName().containsIgnoreCase("Fell") &&
            brand.getTypefaceName().containsIgnoreCase("Fell"),
        "the controls in a sans serif; the header's name in IM Fell, from the binary");
}

void view_state() {
  std::printf("-- the view, saved and restored\n");
  BounceAudioProcessor proc;
  auto ed = open_editor(proc);
  auto& view = ed->view();
  check(find_titled<juce::ToggleButton>(view, "Dark paper") == nullptr &&
            ed->look().paper() == ink::Paper::White && ed->inkCanvas().paper() == ink::Paper::White,
        "white paper only (no Dark paper switch)");
  auto* trace = find_titled<juce::ToggleButton>(view, "Orbit trace");
  if (trace == nullptr) {
    check(false, "the Orbit trace switch exists");
    return;
  }
  check(trace->getToggleState(), "new: the trace on");
  trace->setToggleState(false, juce::sendNotificationSync);
  ed->setSize(1830, 1056); // 1.5 times
  const auto v = proc.viewPrefs();
  check(!v.orbit_trace && std::abs(v.scale - 1.5) < 1e-9,
        "the switch and the size are in the processor's view");

  juce::MemoryBlock state;
  proc.getStateInformation(state);
  const auto text = state.toString();
  const int at = text.indexOf("\"view\"");
  std::printf("editor_check: state: %s\n",
              text.substring(at, text.indexOf(at, "\n")).toRawUTF8());
  BounceAudioProcessor other;
  other.setStateInformation(state.getData(), static_cast<int>(state.getSize()));
  check(other.viewPrefs() == v, "the host's state carries the view");
  auto ed2 = open_editor(other);
  auto* trace2 = find_titled<juce::ToggleButton>(ed2->view(), "Orbit trace");
  check(ed2->getWidth() == 1830 && ed2->getHeight() == 1056 && !trace2->getToggleState(),
        "a new editor opens as the state was left");

  // A host restores a 0.75, traced state while that editor is open.
  BounceAudioProcessor third;
  {
    ViewPrefs w = third.viewPrefs();
    w.scale = 0.75;
    third.setViewPrefs(w);
  }
  juce::MemoryBlock small;
  third.getStateInformation(small);
  other.setStateInformation(small.getData(), static_cast<int>(small.getSize()));
  run_messages(200);
  std::printf("editor_check: restored while open: editor %d x %d, trace %d\n", ed2->getWidth(),
              ed2->getHeight(), trace2->getToggleState() ? 1 : 0);
  check(ed2->getWidth() == 915 && ed2->getHeight() == 528 && trace2->getToggleState(),
        "an open editor follows a restored state (size, trace)");
}

int frames_to_settle(bool calm) {
  BounceAudioProcessor proc;
  auto ed = open_editor(proc);
  auto& view = ed->view();
  view.setReducedMotion(calm);
  ed->inkCanvas().setFixedDensity(2.0);
  double t = 0.0;
  ed->inkFrame(t);
  // Drag the centre handle (segment 0's last control) 60 px up, as the bench does.
  const auto setup = proc.getSetup();
  const auto c = setup.curve.segments[0].control[2];
  const auto r = ed->inkCanvas().getBounds().toFloat();
  const float hx = r.getX() + static_cast<float>((c.x + 6.5) / 13.0) * r.getWidth();
  const float hy = r.getBottom() - static_cast<float>((c.y + 1.0) / 9.0) * r.getHeight();
  auto source = juce::Desktop::getInstance().getMainMouseSource();
  auto event = [&](juce::Point<float> at, juce::Point<float> down) {
    return juce::MouseEvent(source, at, {}, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, &view, &view,
                            juce::Time::getCurrentTime(), down, juce::Time::getCurrentTime(), 1,
                            at != down);
  };
  const juce::Point<float> down(hx, hy);
  view.mouseDown(event(down, down));
  view.mouseDrag(event(down + juce::Point<float>(0.0f, -60.0f), down));
  view.mouseUp(event(down, down));
  for (int f = 1; f <= 600; ++f) {
    t += 1.0 / 60.0;
    if (ed->inkFrame(t).raking == 0) {
      return f;
    }
  }
  return -1;
}

void reduced_motion() {
  std::printf("-- reduced motion\n");
  BounceAudioProcessor proc;
  auto ed = open_editor(proc);
  std::printf("editor_check: the system asks for reduced motion: %s\n",
              ed->view().reducedMotion() ? "yes" : "no");
  const int raked = frames_to_settle(false);
  const int calm = frames_to_settle(true);
  std::printf("editor_check: a 60 px edit of the line settles after %d frames (%d with reduced "
              "motion)\n",
              raked, calm);
  check(raked > 10, "the bank is raked into its new shape over many frames");
  // Reduced motion: no easing; each grain jumps to its place, at most kRakeMovesPerFrame
  // (5000) a frame, so the 23 693 grains of the bank land within 5 frames.
  check(calm >= 1 && calm <= 5 && calm * 5 < raked, "with reduced motion it lands at once (no easing)");
}

} // namespace

int main() {
  juce::ScopedJuceInitialiser_GUI juce_init;
  sizes();
  controls();
  view_state();
  reduced_motion();
  std::printf("editor_check: %s (%d failed)\n", failures == 0 ? "OK" : "FAILED", failures);
  return failures == 0 ? 0 : 1;
}
