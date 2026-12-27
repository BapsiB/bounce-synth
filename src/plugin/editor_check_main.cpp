// SPDX-License-Identifier: GPL-3.0-only
// B5.7: the editor's controls and type, checked headless (no window): the real processor and
// editor, as a host opens them.
//   1. Sizes: the editor opens at the saved size; its limits are 0.75 and 2 times the base
//      size, at the base proportions; at every size the view is scaled as a whole and the ink
//      canvas draws at that scale (times the display's).
//   2. Controls: every control is on the keyboard's Tab path, has a name for screen readers,
//      lies inside the editor, and is drawn by the ink LookAndFeel (controls in a sans serif,
//      the header's name in IM Fell). The keyboard adjusts the pitch parameters together.
//      Follow host is retained for DAW automation and saved state.
//   3. The view: white paper only; the trace switch and the size go into the host's state and
//      come back from it, also into an editor that is open when the host restores.
//   4. The soft bank follows the handle on each frame in both motion modes.
//      The chevron stays attached to the rack and reaches the bottom when folded.
//   5. B5.9: the parts get the real hits: after 3 s of processBlock, the view's hit feed holds
//      hits whose notes are the zones' and whose velocities lie between Vel min and max.
//   6. B1.8 (D49): a drag hands its setup to the processor at most once a frame (the vertical
//      blank's handOverSetup) and once at release, however many mouse events come between;
//      a state the host saves mid-drag is the one handed over at the last frame; a state the
//      host restores mid-drag wins over the edit not yet handed over.
//   7. B1.9: the parts' cached images: no part is opaque and every part and button paints
//      unclipped (no clip change a part, L-73); a paint with nothing changed draws no still
//      image again; a number, a word or a caption changed draws its own again; the font
//      helper turns JUCE's fallback off only for text the font covers.
//   8. B6.1: presets through the real processor and the header's menu: each factory preset
//      loads (its name shown, not edited), plays bit-identically twice through processBlock,
//      and saved as a user preset (Save as…) and loaded back plays the same MIDI; an edit
//      shows "edited", a load clears it; ‹ › step through the list and wrap; a host's state
//      keeps the preset and whether it was edited; damaged or old files say so on the paper
//      and change nothing, or load as far as they can. Uses a temporary preset folder
//      (BOUNCE_PRESET_DIR), never the user's.
//   9. Editor diagnostics across playback and host states.
//  10. B7.3: Custom notes on the keyboard strip, through the real processor and editor: the
//      strip takes the focus (right after Scale on the Tab path) in Position mode; a
//      click on a key turns its note off and on in the processor, a drag still moves the Root,
//      the Root's key stays on; Right then Space turns the next note off; the notes go into the
//      host's state and come back from it (and into an editor that is open); a mask played
//      twice through processBlock gives the same MIDI, every note-on in the mask, and a change
//      while playing is heard from the next hits.
//  11. B7.2: where each note is, in the real editor: the guide drawn follows the Pitch settings
//      (its zones the processor's, one key per zone and side); every line drawn starts on the
//      keyboard and ends on the curve at a zone edge; Classic shows nothing;
//      the cached overlay is blitted wherever it has ink
//      (the area known from what is drawn holds every inked pixel).
//  12. B7.11: the note zones' width: the grips stand on the keyboard's ends (the right one on
//      the Tab path after keyboard); a grip dragged sets W where it is let go (both ends
//      follow; past the paper, its edge); the arrows step W by 0.1 (Shift: 1), never under the
//      narrowest; Fit makes W the line's reach and follows a dragged end (its note the top one,
//      the guide's outer line meeting it); W and Fit in the host's state and back; a change
//      while playing heard and replayed the same; Classic: no grips.
//  13. B7.4: points added and removed in the real editor: a double-click on the line splits the
//      piece there (the processor holds the new line at once, the new joint chosen); a
//      double-click on that joint removes it (the line as it was, to the last bits); on an end:
//      refused, the diagnostic text says why; off the line or while playing: nothing. A click on a
//      joint then Delete removes it. "The line's points" is on the Tab path after the trace
//      switch: Left / Right choose, + adds, Delete removes; a joint dragged within 4 px of a note
//      zone's edge lands on it exactly (8 px off: not); up to 64 pieces (the 65th refused,
//      said); the edited line goes into the host's state and comes back bit for bit, and plays
//      the same MIDI twice through processBlock.
//  14. B7.5: the starting shapes in the real editor: the Shapes button is first on the Tab path
//      (left of play), named; each shape chosen as the menu does reaches the processor at once,
//      every ball above the new line; Steps in time also sets the ball count (the Balls
//      parameter follows) and says its hits a bar; while playing nothing changes and the paper
//      says why; a shaped line goes into the host's state and back bit for bit and plays the
//      same MIDI twice.
//  15. The loop snap in the real editor: on Sunflower, a throw's head dragged a few pixels off
//      its arch is drawn onto it (level, the preset's speed), the path closes and the paper
//      and the status line say so; it is held as the hand moves on; with the command key the
//      throw goes where the hand is; a thrown ball dragged by its place lands on the height
//      where its arch closes. A ball at rest dragged by its place lands on the places it loops
//      from and slides along them: on Rain in 3 hits; on the Parabola in 4 (down, over, straight
//      up the other side and back), there by the ball panel's Position Y as well.
//  16. The path ahead: a ball dragged (its own, or one of a ball line) or thrown shows its path,
//      kept when it is let go; an end of a ball line dragged shows none, during the drag and
//      after, also when a ball's path was showing; a handle of the drawn line keeps it.
//  17. Playing with partial repaints: a window painted again only where the editor asks shows, at
//      every frame, what a full redraw shows (a ball chosen or not, window and display scales,
//      both papers, the paper's edges, 100 balls, Stop, Play, seeking): no ring left behind.
//  18. A ball put on the drawn line: a ball dragged within a few pixels of the line goes on it
//      (it rolls, and the status line says so); straight over the centre, at x 0 exactly; its
//      throw's head dragged aims it along the line; dragged away, it is off the line again.
// Exit 0 when everything holds.
#include "curve_roll.hpp"
#include "PluginEditor.hpp"
#include "PluginProcessor.hpp"
#include "reduced_motion.hpp"

#include <juce_events/juce_events.h>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstdlib>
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
    check(ed->inkCanvas().getY() == 50 && ed->inkCanvas().getHeight() == 444,
          "the paper starts directly below the header controls");
    check(ed->getWidth() == w && ed->getHeight() == h, "opens at the saved size");
    check(std::abs(ed->viewScale() - s) < 1e-9 && std::abs(k - s) < 1e-6,
          "the view and its canvas are scaled as a whole");
    check(density == std::clamp(std::round(s * 4.0) / 4.0, 1.0, 4.0),
          "the ink is drawn at that scale");
  }
  // D47: on a Retina screen (2x) the 1.5x and 2x editors ask 3 and 4; the ink stops at 3.
  {
    const double d15 = bounce::plugin::InkCanvas::densityFor(2.0 * 1.5);
    const double d20 = bounce::plugin::InkCanvas::densityFor(2.0 * 2.0);
    const double d075 = bounce::plugin::InkCanvas::densityFor(2.0 * 0.75);
    std::printf("editor_check: on a 2x display: editor 0.75x -> density %.2f, 1.5x -> %.2f, 2x -> %.2f "
                "(cap %.1f)\n", d075, d15, d20, bounce::plugin::InkCanvas::kMaxDensity);
    check(!(d075 < 1.5) && !(d075 > 1.5) && !(d15 < 3.0) && !(d15 > 3.0) && !(d20 < 3.0) && !(d20 > 3.0),
          "the ink density stops at 3 (D47)");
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

// The editor's clock (the view's vblank uses the same), seconds.
double clock_s() { return juce::Time::getMillisecondCounterHiRes() * 1.0e-3; }

// B5.9: a parameter's value in its own units.
float value_of(BounceAudioProcessor& proc, const char* id) {
  auto* p = proc.parameters().getParameter(id);
  return p->convertFrom0to1(p->getValue());
}

void set_value(BounceAudioProcessor& proc, const char* id, float v) {
  auto* p = proc.parameters().getParameter(id);
  p->setValueNotifyingHost(p->convertTo0to1(v));
}

void controls() {
  std::printf("-- controls\n");
  BounceAudioProcessor proc;
  auto ed = open_editor(proc);
  auto& view = ed->view();
  auto traverser = view.createKeyboardFocusTraverser();
  int controls_seen = 0;
  juce::StringArray reached; // the parameters of the controls on the Tab path
  auto walk = [&](const char* state) {
    view.refreshParts();
    const auto path = traverser->getAllComponents(&view);
    int on_path = 0;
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
      if (const auto id = c->getProperties()["param"].toString(); id.isNotEmpty()) {
        reached.addIfNotAlreadyThere(id);
      }
    }
    // Every control of the view that is shown now: whatever takes the keyboard's focus.
    int missing = 0;
    int seen = 0;
    for (auto* c : view.getChildren()) {
      if (!c->getWantsKeyboardFocus() || !c->isVisible()) {
        continue;
      }
      ++seen;
      if (std::find(path.begin(), path.end(), c) == path.end()) {
        ++missing;
        std::printf("editor_check: not on the Tab path: %s\n", c->getTitle().toRawUTF8());
      }
    }
    controls_seen = std::max(controls_seen, seen);
    std::printf("editor_check: %s: Tab path (%d): %s\n", state, on_path, order.toRawUTF8());
    std::printf("editor_check: %s: visible controls %d, missing from the path %d\n", state, seen,
                missing);
    check(missing == 0 && seen >= 18, "every visible control is on the Tab path");
    check(all_named, "every control on the path has a name");
    check(all_inside, "every control lies inside the editor");
    check(all_ink, "every control is drawn by the ink LookAndFeel");
  };
  walk("free, fixed length");
  // The other modes show the controls the first one put away.
  set_value(proc, bounce::plugin::param_id::kTempoLock, 1.0f);
  set_value(proc, bounce::plugin::param_id::kNoteLength,
            static_cast<float>(bounce::plugin::LengthMode::AirTime));
  walk("tempo, air time");
  // Swing and Triplets apply (and take the focus) only with a grid.
  set_value(proc, bounce::plugin::param_id::kQuantize, 2.0f);
  walk("1/8 grid");
  set_value(proc, bounce::plugin::param_id::kTempoLock, 0.0f);
  set_value(proc, bounce::plugin::param_id::kNoteLength, 0.0f);
  set_value(proc, bounce::plugin::param_id::kQuantize, 0.0f);

  int sliders = 0;
  for (auto* c : view.getChildren()) {
    sliders += dynamic_cast<juce::Slider*>(c) != nullptr || dynamic_cast<juce::ComboBox*>(c) != nullptr;
  }
  juce::StringArray unreached;
  for (auto* p : proc.getParameters()) {
    if (auto* r = dynamic_cast<juce::RangedAudioParameter*>(p);
        r != nullptr && !reached.contains(r->getParameterID())) {
      unreached.add(r->getParameterID());
    }
  }
  std::printf("editor_check: sliders and lists left %d; parameters reached by the keyboard %d of "
              "%d%s%s\n",
              sliders, reached.size(), proc.getParameters().size(),
              unreached.isEmpty() ? "" : ", not reached: ",
              unreached.joinIntoString(", ").toRawUTF8());
  check(sliders == 0, "no slider or list left (mock B's parts instead)");
  namespace pid = bounce::plugin::param_id;
  // The keyboard controls these three together (tested below). Follow host remains
  // available for saved projects and DAW automation.
  for (const auto* id : {pid::kRoot, pid::kTranspose, pid::kRange, pid::kFollowHost}) {
    unreached.removeString(id);
  }
  check(unreached.isEmpty(), "all remaining parameters have controls on the Tab path");

  // The keys move the parameters: arrows on a number (Shift: ten steps) and on words.
  auto* balls = find_titled<juce::Component>(view, "Balls");
  auto* vmin = find_titled<juce::Component>(view, "Velocity min");
  auto* scale = find_titled<juce::Component>(view, "Scale");
  auto* root = find_titled<bounce::plugin::KeysDrawing>(view, "Pitch: the played range on a keyboard");
  if (balls == nullptr || vmin == nullptr || scale == nullptr || root == nullptr) {
    check(false, "the Balls, Velocity min, Scale and Root controls exist");
  } else {
    using bounce::plugin::param_id::kBalls;
    using bounce::plugin::param_id::kRoot;
    using bounce::plugin::param_id::kScale;
    using bounce::plugin::param_id::kVelocityMin;
    set_value(proc, kBalls, 20.0f);
    view.refreshParts();
    const float b0 = value_of(proc, kBalls);
    balls->keyPressed(juce::KeyPress(juce::KeyPress::upKey));
    const float b1 = value_of(proc, kBalls);
    const float v0 = value_of(proc, kVelocityMin);
    vmin->keyPressed(juce::KeyPress(juce::KeyPress::upKey, juce::ModifierKeys::shiftModifier, 0));
    const float v1 = value_of(proc, kVelocityMin);
    const float s0 = value_of(proc, kScale);
    scale->keyPressed(juce::KeyPress(juce::KeyPress::rightKey));
    const float s1 = value_of(proc, kScale);
    const float r0 = value_of(proc, kRoot);
    root->keyPressed(juce::KeyPress(juce::KeyPress::downKey));
    const float r1 = value_of(proc, kRoot);
    const float range = value_of(proc, pid::kRange);
    const float shift = value_of(proc, pid::kTranspose);
    root->keyPressed(juce::KeyPress(juce::KeyPress::upKey, juce::ModifierKeys::shiftModifier, 0));
    root->keyPressed(juce::KeyPress(juce::KeyPress::downKey, juce::ModifierKeys::altModifier, 0));
    check(value_of(proc, pid::kRange) == range + 1 && value_of(proc, pid::kTranspose) == shift - 1,
          "the pitch keyboard adjusts range and transpose");
    std::printf("editor_check: keys: Balls %.0f -> %.0f (up), Velocity min %.0f -> %.0f "
                "(shift up), Scale %.0f -> %.0f (right), Root %.0f -> %.0f (down)\n",
                b0, b1, v0, v1, s0, s1, r0, r1);
    check(b1 == b0 + 1.0f && v1 == v0 + 10.0f && s1 == s0 + 1.0f && r1 == r0 - 1.0f,
          "arrows move numbers and words; Shift moves ten steps");
  }

  const auto type = bounce::plugin::InkLookAndFeel::type(20.0f);
  const auto brand = bounce::plugin::InkLookAndFeel::brand(20.0f);
  std::printf("editor_check: type: controls %s, header name %s\n",
              type.getTypefaceName().toRawUTF8(), brand.getTypefaceName().toRawUTF8());
  check(!type.getTypefaceName().containsIgnoreCase("Fell") &&
            brand.getTypefaceName().containsIgnoreCase("Fell"),
        "the controls in a sans serif; the header's name in IM Fell, from the binary");
}

// B5.9: the parts' hits are the real ones: run the processor 3 s (24 balls), pulling the hits
// as the ink frames do.
void part_hits() {
  std::printf("-- the parts' hits\n");
  using namespace bounce::plugin;
  BounceAudioProcessor proc;
  auto ed = open_editor(proc);
  auto& view = ed->view();
  set_value(proc, param_id::kVelocityMin, 40.0f);
  set_value(proc, param_id::kVelocityMax, 90.0f);
  set_value(proc, param_id::kBalls, 24.0f);
  view.refreshParts();
  constexpr int kBlock = 512;
  constexpr double kRate = 48000.0;
  proc.prepareToPlay(kRate, kBlock);
  proc.play();
  juce::AudioBuffer<float> audio(2, kBlock);
  juce::MidiBuffer midi;
  int notes = 0;
  for (int i = 0; i < static_cast<int>(3.0 * kRate / kBlock); ++i) {
    audio.clear();
    midi.clear();
    proc.processBlock(audio, midi);
    for (const auto m : midi) {
      notes += m.getMessage().isNoteOn() ? 1 : 0;
    }
    if (i % 8 == 0) {
      ed->inkFrame(clock_s()); // the hits are pulled as the frames come
    }
  }
  ed->inkFrame(clock_s());
  view.refreshParts();
  const auto& ctx = view.partContext();
  const PitchMap m = ctx.pitch;
  std::array<bool, 128> zone_note{};
  for (int z = 0; z < zone_count(m); ++z) {
    zone_note[static_cast<std::size_t>(zone_pitch(m, z))] = true;
  }
  int ok_note = 0;
  int ok_vel = 0;
  int balls_ok = 0;
  for (int i = 0; i < ctx.hits.size(); ++i) {
    const auto& h = ctx.hits[i];
    ok_note += zone_note[static_cast<std::size_t>(std::clamp(h.note, 0, 127))] ? 1 : 0;
    ok_vel += h.velocity >= 40 && h.velocity <= 90 ? 1 : 0;
    balls_ok += h.ball >= 0 && h.ball < proc.ballCount() ? 1 : 0;
  }
  std::printf("editor_check: 3 s played: %d note-ons sent; the parts' feed holds %d hits (of "
              "the last %d kept): %d on a zone's note, %d with velocity 40..90, %d of a ball on "
              "the paper\n",
              notes, ctx.hits.size(), HitFeed::kCapacity, ok_note, ok_vel, balls_ok);
  check(ctx.hits.size() > 0 && ok_note == ctx.hits.size() && ok_vel == ctx.hits.size() &&
            balls_ok == ctx.hits.size(),
        "the parts see the real hits: their notes, velocities and balls");

  // What the parts cost this thread, painted at 2x: the header and the whole rack (an
  // opening or a resize), and a tick's share: the parts that move or light up at the view's
  // timer (the fall, the playhead; the rings, keys, curve and grid while hits are fresh).
  // Measured, not checked. B1.7: twice, in JUCE's software renderer and
  // through CoreGraphics (the path a window on macOS paints with).
  auto timed_in = [&](const juce::RectangleList<int>& clip, const char* what,
                      const juce::ImageType& type, const char* renderer) {
    constexpr float kScale = 2.0f;
    juce::Image img(juce::Image::ARGB, static_cast<int>(BounceView::kBaseWidth * kScale),
                    static_cast<int>(BounceView::kBaseHeight * kScale), true, type);
    std::vector<double> ms;
    for (int i = 0; i < 120; ++i) {
      view.refreshParts(); // the hits stay fresh: the feedback parts are lit
      juce::Graphics g(img);
      g.addTransform(juce::AffineTransform::scale(kScale));
      g.reduceClipRegion(clip);
      const double t0 = juce::Time::getMillisecondCounterHiRes();
      view.paintEntireComponent(g, false);
      ms.push_back(juce::Time::getMillisecondCounterHiRes() - t0);
    }
    std::sort(ms.begin(), ms.end());
    double sum = 0.0;
    for (const double m : ms) {
      sum += m;
    }
    std::printf("editor_check: %s painted at 2x (%s): mean %.3f ms, p50 %.3f, max %.3f (120 "
                "paints)\n",
                what, renderer, sum / static_cast<double>(ms.size()), ms[ms.size() / 2],
                ms.back());
  };
  auto timed = [&](const juce::RectangleList<int>& clip, const char* what) {
    timed_in(clip, what, juce::SoftwareImageType(), "software");
    timed_in(clip, what, juce::NativeImageType(), "CoreGraphics");
  };
  const double fresh = view.partContext().now - view.partContext().hits.newestWall();
  std::printf("editor_check: the newest hit is %.0f ms old when the parts are painted\n",
              fresh * 1000.0);
  {
    juce::RectangleList<int> all(juce::Rectangle<int>(0, 0, BounceView::kBaseWidth, view.inkCanvas().getY()));
    all.add({0, 438, BounceView::kBaseWidth, 266}); // not the paper between them
    timed(all, "the header and the rack");
  }
  {
    juce::RectangleList<int> tick;
    for (auto* c : view.getChildren()) {
      const auto t = c->getTitle();
      if (t.startsWith("Ball count") || t.startsWith("Fall:") || t.startsWith("Pitch:") ||
          t.startsWith("Note length:") || t.startsWith("Velocity curve:") ||
          t.startsWith("Quantize:")) {
        tick.add(c->getBounds());
      }
    }
    timed(tick, "a tick's parts (lit by hits)");
  }
  proc.releaseResources();
}

void view_state() {
  std::printf("-- the view, saved and restored\n");
  BounceAudioProcessor proc;
  auto ed = open_editor(proc);
  auto& view = ed->view();
  check(find_titled<juce::ToggleButton>(view, "Dark paper") == nullptr &&
            ed->look().paper() == ink::Paper::White && ed->inkCanvas().paper() == ink::Paper::White,
        "white paper only (no Dark paper switch)");
  auto* trace = find_titled<juce::Button>(view, "Orbit trace");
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
  auto* trace2 = find_titled<juce::Button>(ed2->view(), "Orbit trace");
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

void soft_bank_drag(bool calm) {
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
  float hx = 0.0f;
  float hy = 0.0f;
  view.worldToScreen(c.x, c.y, hx, hy); // B5.9: the view's own mapping
  auto source = juce::Desktop::getInstance().getMainMouseSource();
  auto event = [&](juce::Point<float> at, juce::Point<float> down) {
    return juce::MouseEvent(source, at, {}, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, &view, &view,
                            juce::Time::getCurrentTime(), down, juce::Time::getCurrentTime(), 1,
                            at != down);
  };
  const juce::Point<float> down(hx, hy);
  view.mouseDown(event(down, down));
  const auto& canvas = ed->inkCanvas();
  const auto& ink = canvas.buffer();
  const int x = static_cast<int>(std::lround((hx - canvas.getX()) * ink.density()));
  const auto has_grains = [&](float y) {
    const int top = static_cast<int>(std::lround((y - canvas.getY()) * ink.density()));
    int count = 0;
    for (int col = x - 12; col <= x + 12; ++col) {
      for (int row = top + 5; row < top + 30; ++row) {
        if (row >= 0 && row < ink.device_height() && col >= 0 && col < ink.device_width() &&
            ink.count(col, row) > 0) ++count;
      }
    }
    return count > 40;
  };
  bool follows = has_grains(hy);
  for (int step = 1; step <= 12; ++step) {
    const float dy = -5.0f * static_cast<float>(step);
    view.mouseDrag(event(down + juce::Point<float>(0, dy), down));
    ed->inkFrame(t += 1.0 / 60.0);
    follows = follows && has_grains(hy + dy);
  }
  view.mouseUp(event(down + juce::Point<float>(0, -60), down));
  check(follows, calm ? "soft ink tracks every edit with reduced motion"
                      : "soft ink tracks every edit during a drag");
}

void controls_tab() {
  BounceAudioProcessor proc;
  auto ed = open_editor(proc);
  auto& view = ed->view();
  view.setReducedMotion(true);
  auto* tab = find_titled<juce::Button>(view, "Hide controls");
  check(tab != nullptr && !find_titled<juce::Button>(view, "Soft ink"),
        "one named panel tab and no ink switch");
  if (tab == nullptr) return;
  const auto open = tab->getBounds();
  check(open.getX() > view.getWidth() * 9 / 10 && open.getBottom() == ed->inkCanvas().getBottom() + 6,
        "tab sits on the right end of the rack");
  view.setControlsVisible(false);
  check(tab->getX() == open.getX() && tab->getBottom() == view.getHeight() &&
            tab->getTitle() == "Show controls" && view.getComponentAt(tab->getBounds().getCentre()) == tab,
        "the same tab remains clickable on the bottom edge");
  view.setControlsVisible(true);
  check(tab->getBounds() == open, "tab returns to the rack");
}

// Mouse events on the view, as JUCE would send them.
struct Mouse {
  BounceView& view;
  juce::MouseInputSource source = juce::Desktop::getInstance().getMainMouseSource();
  juce::MouseEvent at(juce::Point<float> p, juce::Point<float> down) const {
    return juce::MouseEvent(source, p, {}, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, &view, &view,
                            juce::Time::getCurrentTime(), down, juce::Time::getCurrentTime(), 1,
                            p != down);
  }
};

juce::MemoryBlock saved(BounceAudioProcessor& proc) {
  juce::MemoryBlock m;
  proc.getStateInformation(m);
  return m;
}

void drag_handover() {
  std::printf("-- the drag's hand-over (B1.8)\n");
  BounceAudioProcessor proc;
  proc.setBallCount(100);
  auto ed = open_editor(proc);
  auto& view = ed->view();
  ed->inkCanvas().setFixedDensity(1.0);
  view.refreshParts(); // the 100 balls into the editor's copy
  view.handOverSetup();
  double t = 0.0;
  ed->inkFrame(t);
  const auto c = proc.getSetup().curve.segments[0].control[2];
  float hx = 0.0f;
  float hy = 0.0f;
  view.worldToScreen(c.x, c.y, hx, hy);
  const Mouse mouse{view};
  const juce::Point<float> down(hx, hy);
  view.mouseDown(mouse.at(down, down));

  constexpr int kFrames = 30;
  constexpr int kEvents = 4; // mouse events a frame (a fast mouse on a 60 Hz display)
  const std::uint64_t s0 = proc.setupStageCount();
  int events = 0;
  int frame_stages_max = 0;
  int stale_saves = 0;  // a save mid-drag other than the last frame's hand-over
  int moved = 0;        // hand-overs that changed the saved state
  int idle_stages = 0;  // hand-overs with nothing pending that staged
  juce::MemoryBlock last = saved(proc);
  for (int f = 0; f < kFrames; ++f) {
    const std::uint64_t before = proc.setupStageCount();
    for (int k = 0; k < kEvents; ++k) {
      const float dy = -3.0f * static_cast<float>(f * kEvents + k + 1);
      view.mouseDrag(mouse.at(down + juce::Point<float>(0.0f, dy), down));
      ++events;
      if (saved(proc) != last) {
        ++stale_saves;
      }
    }
    view.handOverSetup(); // the vertical blank, before its frame
    if (view.handOverSetup()) {
      ++idle_stages;
    }
    frame_stages_max =
        std::max(frame_stages_max, static_cast<int>(proc.setupStageCount() - before));
    const juce::MemoryBlock now = saved(proc);
    moved += now != last ? 1 : 0;
    last = now;
    t += 1.0 / 60.0;
    ed->inkFrame(t);
  }
  const auto during = static_cast<int>(proc.setupStageCount() - s0);
  // One more event, then let go: the last edit is handed over at release.
  view.mouseDrag(mouse.at(down + juce::Point<float>(0.0f, -1.0f), down));
  ++events;
  const bool pending = view.setupPending();
  const std::uint64_t r0 = proc.setupStageCount();
  view.mouseUp(mouse.at(down, down));
  const auto at_release = static_cast<int>(proc.setupStageCount() - r0);
  const bool released_new = saved(proc) != last && !view.setupPending();
  std::printf("editor_check: %d drag events over %d frames: %d setups staged (at most %d a "
              "frame), %d at release; %d of %d mid-drag saves not the last frame's; %d of %d "
              "hand-overs changed the saved state\n",
              events, kFrames, during, frame_stages_max, at_release, stale_saves,
              kFrames * kEvents, moved, kFrames);
  check(during == kFrames && frame_stages_max == 1 && idle_stages == 0,
        "while dragging, one stage a frame however many events (none with nothing new)");
  check(pending && at_release == 1 && released_new, "the last edit is staged at release");
  check(stale_saves == 0 && moved == kFrames,
        "a state saved mid-drag holds the setup handed over at the last frame");
  {
    // Released with nothing new since the last frame: nothing more to stage.
    view.mouseDown(mouse.at(down, down));
    view.mouseDrag(mouse.at(down + juce::Point<float>(0.0f, -30.0f), down));
    view.handOverSetup();
    const std::uint64_t q0 = proc.setupStageCount();
    view.mouseUp(mouse.at(down, down));
    check(proc.setupStageCount() == q0, "released after a frame's hand-over: no second stage");
  }
  {
    // A host restores a state mid-drag: the restored setup stays, the pending edit is dropped.
    BounceAudioProcessor other;
    other.setBallCount(7);
    other.setSetup(other.getSetup());
    const juce::MemoryBlock restore = saved(other);
    view.mouseDown(mouse.at(down, down));
    view.mouseDrag(mouse.at(down + juce::Point<float>(0.0f, -45.0f), down));
    proc.setStateInformation(restore.getData(), static_cast<int>(restore.getSize()));
    view.refreshParts(); // the view's timer: it reloads the restored setup
    const bool dropped = !view.setupPending();
    view.handOverSetup();
    view.mouseUp(mouse.at(down, down));
    const auto now = proc.getSetup();
    const auto want = other.getSetup();
    check(dropped && now.line_count == 7 &&
              now.curve.segments[0].control[2].y == want.curve.segments[0].control[2].y,
          "a state restored mid-drag wins over the edit not yet handed over");
  }
}

// B1.9: the parts' still images, drawn again when (and only when) what they show changes.
void paint_caches() {
  std::printf("-- the parts' cached images (B1.9)\n");
  using bounce::plugin::InkLookAndFeel;
  using bounce::plugin::InkPart;
  BounceAudioProcessor proc;
  auto ed = open_editor(proc);
  auto& view = ed->view();
  std::vector<InkPart*> parts;
  bool none_opaque = true;
  bool all_unclipped = true;
  for (auto* c : view.getChildren()) {
    if (auto* p = dynamic_cast<InkPart*>(c)) {
      parts.push_back(p);
    }
    if (dynamic_cast<InkPart*>(c) != nullptr || dynamic_cast<juce::Button*>(c) != nullptr) {
      none_opaque = none_opaque && !c->isOpaque();
      all_unclipped = all_unclipped && c->isPaintingUnclipped();
    }
  }
  check(!parts.empty() && none_opaque, "no part or button is opaque (no sibling cut from a clip)");
  check(all_unclipped, "every part and button paints unclipped");

  juce::Image img(juce::Image::ARGB, BounceView::kBaseWidth * 2, BounceView::kBaseHeight * 2,
                  true, juce::NativeImageType());
  const auto paint = [&] {
    juce::Graphics g(img);
    g.addTransform(juce::AffineTransform::scale(2.0f));
    view.paintEntireComponent(g, false);
  };
  const auto draws = [&](juce::Component* only) {
    int n = 0;
    for (auto* p : parts) {
      if (only == nullptr || p == only) {
        n += p->stillDraws();
      }
    }
    return n;
  };
  view.refreshParts();
  paint();
  const int d0 = draws(nullptr);
  paint();
  paint();
  const int d1 = draws(nullptr);
  std::printf("editor_check: %zu parts: %d still images drawn by the first paint, %d more by two "
              "paints with nothing changed\n",
              parts.size(), d0, d1 - d0);
  check(d0 > 0 && d1 == d0, "a paint with nothing changed draws no still image again");

  auto* balls = find_titled<juce::Component>(view, "Balls");
  auto* scale = find_titled<juce::Component>(view, "Scale");
  if (balls == nullptr || scale == nullptr) {
    check(false, "the Balls and Scale controls exist");
    return;
  }
  const int b0 = draws(balls);
  const int s0 = draws(scale);
  const int all0 = draws(nullptr);
  balls->keyPressed(juce::KeyPress(juce::KeyPress::upKey));
  scale->keyPressed(juce::KeyPress(juce::KeyPress::rightKey));
  view.refreshParts();
  paint();
  const int b1 = draws(balls);
  const int s1 = draws(scale);
  const int all1 = draws(nullptr);
  std::printf("editor_check: Balls up and Scale right: the number drawn %d more, the words %d "
              "more, all parts %d more\n",
              b1 - b0, s1 - s0, all1 - all0);
  check(b1 == b0 + 1 && s1 == s0 + 1, "a number or a word changed draws its own image again");
  check(all1 - all0 <= 6, "only the parts that show the change draw again");

  const auto f = InkLookAndFeel::type(13.0f);
  const juce::String status = juce::String::fromUTF8("host stopped: start the host to play \xc2\xb7 4 balls from the next Play");
  const bool plain_off = !InkLookAndFeel::forText(f, "Fixed 100 ms").getFallbackEnabled();
  const bool status_off = !InkLookAndFeel::forText(f, status).getFallbackEnabled();
  const bool cjk_on = InkLookAndFeel::forText(f, juce::String::fromUTF8("\xe9\x9f\xb3")).getFallbackEnabled();
  std::printf("editor_check: fallback off for plain text: %s, for the diagnostic text: %s; kept on "
              "for a character the font lacks: %s\n",
              plain_off ? "yes" : "no", status_off ? "yes" : "no", cjk_on ? "yes" : "no");
  check(plain_off && cjk_on, "the font helper keeps fallback only where the font lacks a character");
}

// B6.1: MIDI of `seconds` of processBlock from Play at t = 0, hashed (bytes, sample positions).
struct MidiRun {
  long note_on = 0;
  std::uint64_t hash = 1469598103934665603ull;
};
MidiRun play_hash(BounceAudioProcessor& proc, double seconds) {
  constexpr double kSr = 48000.0;
  constexpr int kBlock = 256;
  proc.prepareToPlay(kSr, kBlock);
  juce::AudioBuffer<float> buffer(0, kBlock);
  juce::MidiBuffer midi;
  midi.ensureSize(2048);
  // A reset's note-offs for what still sounds come in the next block: flushed (stopped)
  // before the run, so a run never begins with the previous run's tail.
  proc.resetPlay();
  for (int k = 0; k < 4; ++k) {
    proc.processBlock(buffer, midi);
  }
  proc.play();
  MidiRun r;
  const long blocks = static_cast<long>(seconds * kSr / kBlock);
  for (long b = 0; b < blocks; ++b) {
    proc.processBlock(buffer, midi);
    for (const auto meta : midi) {
      const auto* d = meta.data;
      r.note_on += ((d[0] & 0xF0) == 0x90 && d[2] > 0) ? 1 : 0;
      for (int k = 0; k < meta.numBytes; ++k) {
        r.hash = (r.hash ^ d[k]) * 1099511628211ull;
      }
      r.hash = (r.hash ^ static_cast<std::uint64_t>(b * kBlock + meta.samplePosition)) *
               1099511628211ull;
    }
  }
  proc.resetPlay();
  for (int k = 0; k < 4; ++k) {
    proc.processBlock(buffer, midi);
  }
  return r;
}

void presets() {
  std::printf("-- presets (B6.1)\n");
  const auto dir = juce::File::getSpecialLocation(juce::File::tempDirectory)
                       .getChildFile("bounce-editor-check-presets");
  dir.deleteRecursively();
  setenv("BOUNCE_PRESET_DIR", dir.getFullPathName().toRawUTF8(), 1);
  BounceAudioProcessor proc;
  auto ed = open_editor(proc);
  auto& view = ed->view();
  auto& bar = view.presetBar();
  check(bar.shownName() == "No preset" && !bar.shownEdited(), "a new instance: no preset");
  check(bar.entries().size() == bounce::plugin::factory_presets().size(),
        "the menu lists the factory presets (no user folder yet)");

  // Each factory preset: loaded, named, not edited, the same MIDI twice; saved and loaded back.
  bool all_named = true, all_clean = true, all_twice = true, all_heard = true, all_saved = true;
  const auto factory = bounce::plugin::factory_presets();
  for (const auto& e : factory) {
    bar.loadEntry(e);
    run_messages(60);
    bar.refresh();
    const bool named = bar.shownName() == juce::String::fromUTF8(e.name.c_str());
    const bool clean = !proc.presetEdited() && !bar.shownEdited();
    const auto a = play_hash(proc, 12.0);
    const auto b = play_hash(proc, 12.0);
    // Save as… "<name> copy", load another preset, load the copy: the same MIDI.
    bar.beginSaveAs();
    const bool saved = bar.commitSaveAs(juce::String::fromUTF8(e.name.c_str()) + " copy");
    bar.loadEntry(factory[(&e == &factory.front()) ? 1 : 0]);
    bool back = false;
    for (const auto& u : bar.entries()) {
      if (u.kind == bounce::plugin::PresetEntry::Kind::User && u.name == e.name + " copy") {
        back = bar.loadEntry(u);
      }
    }
    const auto c = play_hash(proc, 12.0);
    std::printf("editor_check: %-14s note-ons %ld, hash %016llx, again %016llx, saved and loaded "
                "%016llx%s%s\n",
                e.name.c_str(), a.note_on, static_cast<unsigned long long>(a.hash),
                static_cast<unsigned long long>(b.hash), static_cast<unsigned long long>(c.hash),
                named ? "" : " (name not shown)", clean ? "" : " (edited at load)");
    all_named = all_named && named;
    all_clean = all_clean && clean;
    all_twice = all_twice && a.hash == b.hash && a.note_on == b.note_on;
    all_heard = all_heard && a.note_on > 10;
    all_saved = all_saved && saved && back && c.hash == a.hash && !proc.presetEdited();
  }
  check(all_named && all_clean, "each factory preset loads with its name, not edited");
  check(all_heard && all_twice, "each factory preset plays bit-identically twice (processBlock)");
  check(all_saved, "each, saved (Save as…) and loaded back, plays the same MIDI, not edited");
  check(bar.entries().size() == 2 * factory.size(), "the saved presets are listed under Yours");

  // An edit shows "edited"; loading clears it; the host's state keeps both.
  bar.loadEntry(factory[0]);
  set_value(proc, bounce::plugin::param_id::kBalls, static_cast<float>(proc.ballCount() + 1));
  bar.refresh();
  run_messages(300);
  bar.refresh();
  const bool edited = bar.shownEdited();
  juce::MemoryBlock state;
  proc.getStateInformation(state);
  BounceAudioProcessor other;
  other.setStateInformation(state.getData(), static_cast<int>(state.getSize()));
  const bool kept = other.presetTag().name == factory[0].name && other.presetEdited();
  bar.loadEntry(factory[0]);
  run_messages(300);
  bar.refresh();
  check(edited && !bar.shownEdited(), "an edit shows edited; loading the preset again clears it");
  proc.getStateInformation(state);
  BounceAudioProcessor clean_copy;
  clean_copy.setStateInformation(state.getData(), static_cast<int>(state.getSize()));
  check(kept && clean_copy.presetTag().name == factory[0].name && !clean_copy.presetEdited(),
        "the host's state keeps the preset's name and whether it was edited");

  // ‹ › step through the list, factory then the user's, and wrap.
  const auto list = bar.entries();
  bar.loadEntry(list.front());
  bar.step(-1);
  const bool wrapped_back = bar.currentIndex(list) == static_cast<int>(list.size()) - 1;
  bar.step(+1);
  const bool wrapped_on = bar.currentIndex(list) == 0;
  bar.step(+1);
  const bool stepped = bar.currentIndex(list) == 1 &&
                       bar.shownName() == juce::String::fromUTF8(list[1].name.c_str());
  check(wrapped_back && wrapped_on && stepped, "the arrows step through the list and wrap");

  // Save as… over a name that exists asks for a second Enter; a factory preset is never
  // written over (Save on it is Save as…).
  bar.loadEntry(factory[2]);
  bar.saveCurrent();
  const bool save_is_save_as = bar.namingOpen();
  const bool first = bar.commitSaveAs(juce::String::fromUTF8(factory[0].name.c_str()) + " copy");
  const bool second = bar.commitSaveAs(juce::String::fromUTF8(factory[0].name.c_str()) + " copy");
  bar.beginSaveAs();
  const bool empty_refused = !bar.commitSaveAs("  ../ ");
  bar.cancelSaveAs();
  check(save_is_save_as && !first && second && empty_refused && !bar.namingOpen(),
        "Save on a factory preset asks for a name; replacing a file takes a second Enter");

  // Damaged files: refused with a reason on the paper, nothing changed; an old or odd file
  // loads as far as it can and says so.
  const auto before = proc.getSetup();
  dir.getChildFile("Broken.bounce").replaceWithText("{\"schema\": \"bounce-plugin-setup\", ");
  dir.getChildFile("Odd.bounce").replaceWithText(
      R"({"schema": "bounce-plugin-setup", "version": 3, "gravity": 9,
          "line": {"count": 4, "p0": [-3, 7], "p1": [3, 7]},
          "tempo": {"quantize": "1/5"}})");
  bool broken_ok = false, odd_ok = false;
  juce::String broken_status, odd_status;
  for (const auto& u : bar.entries()) {
    if (u.name == "Broken") {
      broken_ok = !bar.loadEntry(u);
      view.refreshParts();
      run_messages(80);
      broken_status = view.statusText();
    }
  }
  const bool unchanged = bounce::plugin::preset_fingerprint(proc.getSetup()) ==
                         bounce::plugin::preset_fingerprint(before);
  for (const auto& u : bar.entries()) {
    if (u.name == "Odd") {
      odd_ok = bar.loadEntry(u);
      run_messages(80);
      odd_status = view.statusText();
    }
  }
  std::printf("editor_check: broken file: \"%s\"\n", broken_status.toRawUTF8());
  std::printf("editor_check: odd file: \"%s\"\n", odd_status.toRawUTF8());
  check(broken_ok && unchanged && broken_status.contains("could not open"),
        "a damaged file is refused, says why on the paper, and changes nothing");
  check(odd_ok && proc.ballCount() == 4 && odd_status.contains("as far as it could"),
        "an old or odd file loads as far as it can and says so on the paper");
  ed.reset();
  dir.deleteRecursively();
}

// B7.1: a host's transport, as rt-check fakes it.
class FakePlayHead final : public juce::AudioPlayHead {
public:
  PositionInfo info;
  juce::Optional<PositionInfo> getPosition() const override { return info; }
};

void editor_diagnostics() {
  std::printf("-- the diagnostic text\n");
  using namespace bounce::plugin;
  constexpr int kBlock = 512;
  constexpr double kRate = 48000.0;
  juce::AudioBuffer<float> audio(2, kBlock);
  juce::MidiBuffer midi;
  auto run = [&](BounceAudioProcessor& proc, int blocks) {
    for (int i = 0; i < blocks; ++i) {
      audio.clear();
      midi.clear();
      proc.processBlock(audio, midi);
    }
  };
  int counters = 0;
  auto said = [&](BounceView& view, const char* state) {
    view.refreshParts();
    const juce::String t = view.statusText();
    std::printf("editor_check: %-34s \"%s\"\n", state, t.toRawUTF8());
    // A counter: the clock, the hits, the balls on the paper, the tempo, the host's bar.
    if (t.startsWith("t ") || t.contains(" hits") || t.contains("BPM") || t.contains(" bar") ||
        t.contains("host playing") || (t.contains(" balls") && !t.contains("from the next"))) {
      ++counters;
    }
    return t;
  };

  // The Standalone's own Run: stopped, playing, a ball count waiting for the next Play.
  juce::String stopped, playing, waiting_balls, lock_waiting, host_stopped, host_playing;
  {
    BounceAudioProcessor proc;
    proc.prepareToPlay(kRate, kBlock);
    auto ed = open_editor(proc);
    auto& view = ed->view();
    run(proc, 2);
    stopped = said(view, "stopped:");
    proc.play();
    run(proc, 8);
    playing = said(view, "playing:");
    set_value(proc, param_id::kBalls, static_cast<float>(proc.ballCount() + 3));
    view.refreshParts();
    run(proc, 8);
    waiting_balls = said(view, "playing, Balls changed:");
    ed.reset();
    proc.releaseResources();
  }
  // Tempo lock on, the ball line set under the curve (no line under it at the centre); first
  // with a host
  // stopped (every reason at once: the longest the line gets), then playing.
  juce::String everything;
  {
    BounceAudioProcessor proc;
    FakePlayHead head;
    head.info.setBpm(120.0);
    head.info.setPpqPosition(0.0);
    head.info.setIsPlaying(false);
    proc.setPlayHead(&head);
    proc.prepareToPlay(kRate, kBlock);
    LiveSetup high = proc.getSetup();
    SetupLoadReport report;
    const bool parsed = parse_setup_json(
        R"({"schema": "bounce-plugin-setup", "version": 8,
            "line": {"count": 4, "p0": [-3, -0.6], "p1": [3, -0.6]}})",
        high, report);
    if (parsed) {
      proc.setSetup(high);
    }
    set_value(proc, param_id::kTempoLock, 1.0f);
    auto ed = open_editor(proc);
    run(proc, 4);
    everything = said(ed->view(), "host stopped, tempo lock waiting:");
    head.info.setIsPlaying(true);
    run(proc, 8);
    lock_waiting = said(ed->view(), "tempo lock waiting, playing:");
    check(parsed, "the low ball line's setup parses");
    ed.reset();
    proc.setPlayHead(nullptr);
    proc.releaseResources();
  }
  // A host in charge (Follow host on): stopped, then playing.
  {
    BounceAudioProcessor proc;
    FakePlayHead head;
    head.info.setBpm(120.0);
    head.info.setPpqPosition(0.0);
    head.info.setTimeSignature(juce::AudioPlayHead::TimeSignature{4, 4});
    head.info.setIsPlaying(false);
    proc.setPlayHead(&head);
    proc.prepareToPlay(kRate, kBlock);
    auto ed = open_editor(proc);
    run(proc, 4);
    host_stopped = said(ed->view(), "host stopped:");
    head.info.setIsPlaying(true);
    for (int i = 0; i < 16; ++i) {
      run(proc, 1);
      head.info.setPpqPosition(head.info.getPpqPosition().orFallback(0.0) +
                               kBlock / kRate * 2.0);
    }
    host_playing = said(ed->view(), "host playing:");
    ed.reset();
    proc.setPlayHead(nullptr);
    proc.releaseResources();
  }
  check(counters == 0, "no counter in any state (time, hits, balls, tempo, bar)");
  check(stopped.contains("draw a ball line") && stopped.contains("drag the line") &&
            stopped.contains("Alt-double-click"), "stopped: the paper's editing hints");
  check(playing.isEmpty(), "playing with nothing to explain: nothing shows");
  check(waiting_balls.contains("balls from the next Play"),
        "a ball count set while playing waits for the next Play, and says so");
  check(lock_waiting.contains("tempo lock waiting"), "Tempo lock waiting says why");
  check(host_stopped.startsWith("host stopped: start the host to play"),
        "host stopped says so");
  check(host_playing.isEmpty(), "host playing with nothing to explain: nothing shows");
}

// B7.3: the Custom notes, by mouse and keyboard, saved and played.
void custom_notes() {
  std::printf("-- custom notes (B7.3)\n");
  using bounce::plugin::KeysDrawing;
  using bounce::plugin::kAllSemitones;
  namespace pid = bounce::plugin::param_id;
  BounceAudioProcessor proc;
  proc.setBallCount(24);
  auto ed = open_editor(proc);
  auto& view = ed->view();
  view.refreshParts();
  auto* keys = find_titled<KeysDrawing>(view, "Pitch: the played range on a keyboard");
  const bool major_focus = keys != nullptr && keys->getWantsKeyboardFocus();
  set_value(proc, pid::kScale, 5.0f); // Custom
  view.refreshParts();
  keys = find_titled<KeysDrawing>(view, "Custom notes");
  if (keys == nullptr) {
    check(false, "the strip is titled Custom notes with Custom chosen");
    return;
  }
  auto traverser = view.createKeyboardFocusTraverser();
  const auto path = traverser->getAllComponents(&view);
  const auto at = std::find(path.begin(), path.end(), keys);
  const bool after_scale = at != path.begin() && at != path.end() && (*(at - 1))->getTitle() == "Scale";
  std::printf("editor_check: strip takes the focus: major %s, custom %s; on the Tab path after "
              "Scale: %s\n",
              major_focus ? "yes" : "no", keys->getWantsKeyboardFocus() ? "yes" : "no",
              after_scale ? "yes" : "no");
  check(major_focus && keys->getWantsKeyboardFocus() && after_scale,
        "the strip is on the Tab path (after Scale) in Position mode");

  // Mouse: a click on a key of the Root's octave (C#3 over the C3 Root) turns it off, again on.
  auto source = juce::Desktop::getInstance().getMainMouseSource();
  auto event = [&](juce::Point<float> p, juce::Point<float> down) {
    return juce::MouseEvent(source, p, {}, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, keys, keys,
                            juce::Time::getCurrentTime(), down, juce::Time::getCurrentTime(), 1,
                            p != down);
  };
  auto click = [&](int note) {
    const auto c = keys->keyBounds(note).getCentre();
    keys->mouseDown(event(c, c));
    keys->mouseUp(event(c, c));
    view.refreshParts();
  };
  const int root_note = keys->noteOfSemitone(0);
  const std::uint16_t m0 = proc.customMask();
  click(keys->noteOfSemitone(1));
  const std::uint16_t m1 = proc.customMask();
  click(keys->noteOfSemitone(1) + 24); // two octaves up: the same note
  const std::uint16_t m2 = proc.customMask();
  click(root_note);
  const std::uint16_t m3 = proc.customMask();
  std::printf("editor_check: mask %03x -> click C#3 %03x -> click C#5 %03x -> click the Root %03x\n",
              m0, m1, m2, m3);
  check(m0 == kAllSemitones && m1 == (kAllSemitones & ~2u) && m2 == kAllSemitones && m3 == m2,
        "a click turns a note off and on in every octave; the Root stays on");
  // A drag from a key moves the Root instead.
  const float r0 = value_of(proc, pid::kRoot);
  {
    const auto c = keys->keyBounds(root_note).getCentre();
    const auto to = keys->keyBounds(root_note + 2).getCentre().withY(c.y);
    keys->mouseDown(event(c, c));
    keys->mouseDrag(event(to, c));
    keys->mouseUp(event(to, c));
    view.refreshParts();
  }
  const float r1 = value_of(proc, pid::kRoot);
  std::printf("editor_check: drag along the keys: Root %.0f -> %.0f, mask %03x\n", r0, r1,
              proc.customMask());
  check(r1 == r0 + 2.0f && proc.customMask() == kAllSemitones, "a drag moves the Root, no note changes");
  set_value(proc, pid::kRoot, r0);
  view.refreshParts();

  // Keyboard: Right moves to the next note, Space turns it off; Left, Return back on.
  keys->grabKeyboardFocus();
  const int c0 = keys->cursor();
  keys->keyPressed(juce::KeyPress(juce::KeyPress::rightKey));
  keys->keyPressed(juce::KeyPress(juce::KeyPress::rightKey));
  keys->keyPressed(juce::KeyPress(juce::KeyPress::spaceKey));
  view.refreshParts();
  const std::uint16_t k1 = proc.customMask();
  keys->keyPressed(juce::KeyPress(juce::KeyPress::returnKey));
  view.refreshParts();
  const std::uint16_t k2 = proc.customMask();
  keys->keyPressed(juce::KeyPress(juce::KeyPress::homeKey));
  keys->keyPressed(juce::KeyPress(juce::KeyPress::spaceKey)); // the Root: stays on
  view.refreshParts();
  const std::uint16_t k3 = proc.customMask();
  std::printf("editor_check: keys: cursor %d, right right space -> %03x, return -> %03x, home "
              "space -> %03x\n", c0, k1, k2, k3);
  check(c0 == 0 && k1 == (kAllSemitones & ~4u) && k2 == kAllSemitones && k3 == kAllSemitones,
        "the arrows move along the notes, Space and Return turn one on and off");

  // A pentatonic of the user's own: 0 3 5 7 10 (minor pentatonic), by clicks.
  for (const int st : {1, 2, 4, 6, 8, 9, 11}) {
    click(keys->noteOfSemitone(st));
  }
  const std::uint16_t mine = proc.customMask();
  constexpr std::uint16_t kMinorPenta = (1u << 0) | (1u << 3) | (1u << 5) | (1u << 7) | (1u << 10);
  std::printf("editor_check: seven clicks leave %03x (minor pentatonic %03x)\n", mine, kMinorPenta);
  check(mine == kMinorPenta, "the clicks leave the notes chosen");

  // The host's state keeps them; a restore brings them back, also into the open editor.
  const auto blob = saved(proc);
  const juce::String json = juce::String::fromUTF8(static_cast<const char*>(blob.getData()),
                                                   static_cast<int>(blob.getSize()));
  const bool in_json = json.contains("\"custom\": [0, 3, 5, 7, 10]");
  BounceAudioProcessor other;
  other.setStateInformation(blob.getData(), static_cast<int>(blob.getSize()));
  proc.setCustomMask(kAllSemitones);
  view.refreshParts();
  proc.setStateInformation(blob.getData(), static_cast<int>(blob.getSize()));
  run_messages(100);
  view.refreshParts();
  std::printf("editor_check: state: \"custom\": [0, 3, 5, 7, 10] in the JSON %s; restored into a "
              "new processor %03x, into this one %03x, its open editor shows %03x\n",
              in_json ? "yes" : "no", other.customMask(), proc.customMask(),
              ed->view().pitchShown().custom_mask);
  check(in_json && other.customMask() == kMinorPenta && proc.customMask() == kMinorPenta &&
            ed->view().pitchShown().custom_mask == kMinorPenta,
        "the Custom notes go into the host's state and come back from it");

  // Played twice: the same MIDI, every note in the mask.
  const auto a = play_hash(other, 10.0);
  const auto b = play_hash(other, 10.0);
  std::printf("editor_check: 10 s, 24 balls, Custom 0 3 5 7 10: %ld note-ons, hash %016llx / "
              "%016llx\n", a.note_on, static_cast<unsigned long long>(a.hash),
              static_cast<unsigned long long>(b.hash));
  check(a.note_on > 0 && a.note_on == b.note_on && a.hash == b.hash,
        "replayed twice, the same MIDI");
  {
    constexpr double kSr = 48000.0;
    constexpr int kBlock = 256;
    juce::AudioBuffer<float> buffer(0, kBlock);
    juce::MidiBuffer midi;
    midi.ensureSize(2048);
    other.prepareToPlay(kSr, kBlock);
    other.resetPlay();
    other.play();
    const int root = other.pitchMap().root;
    int before_ok = 0, before = 0, after_ok = 0, after = 0;
    const int blocks = static_cast<int>(6.0 * kSr / kBlock);
    for (int k = 0; k < blocks; ++k) {
      const bool late = k >= blocks / 2;
      if (k == blocks / 2) {
        other.setCustomMask((1u << 0) | (1u << 7)); // while playing: root and fifth only
      }
      other.processBlock(buffer, midi);
      for (const auto meta : midi) {
        const auto* d = meta.data;
        if ((d[0] & 0xF0) != 0x90 || d[2] == 0) {
          continue;
        }
        const int st = ((d[1] - root) % 12 + 12) % 12;
        const std::uint16_t m = late ? static_cast<std::uint16_t>((1u << 0) | (1u << 7)) : kMinorPenta;
        (late ? after : before) += 1;
        (late ? after_ok : before_ok) += ((m >> st) & 1u) != 0 ? 1 : 0;
      }
    }
    other.resetPlay();
    std::printf("editor_check: 6 s playing, mask changed at 3 s: before %d/%d note-ons in "
                "0 3 5 7 10, after %d/%d in 0 7\n", before_ok, before, after_ok, after);
    check(before > 0 && after > 0 && before_ok == before && after_ok == after,
          "every note-on is in the mask; a change while playing is heard from the next hits");
  }
}

// B7.2: the note guide through the real processor and editor.
void note_guide() {
  std::printf("-- note guide (B7.2)\n");
  namespace pid = bounce::plugin::param_id;
  namespace guide = bounce::plugin::guide;
  BounceAudioProcessor proc;
  auto ed = open_editor(proc);
  auto& view = ed->view();
  juce::Image img(juce::Image::ARGB, BounceView::kBaseWidth, BounceView::kBaseHeight, true);
  const auto paint = [&] {
    view.refreshParts();
    juce::Graphics g(img);
    view.paintEntireComponent(g, false);
  };
  // Every line drawn: from the band's top to the curve, at a zone edge of the mapping shown.
  const auto lines_ok = [&](int& shown) {
    const auto& gd = view.noteGuideShown();
    const auto m = bounce::plugin::sanitized(view.pitchShown());
    const int n = bounce::plugin::zone_count(m);
    bool ok = gd.zones == n;
    shown = 0;
    for (const auto& l : gd.lines) {
      if (!l.shown()) {
        continue;
      }
      ++shown;
      const double a = std::fabs(l.x);
      const bool edge = l.edge < n ? a == bounce::plugin::zone_lower_bound(m.field_half_width, n, l.edge)
                                   : bounce::plugin::zone_of_x(a, m.field_half_width, n) == n - 1;
      double y = 0.0;
      const bool on = guide::lowest_crossing(proc.getSetup().curve, l.x, y) && y == l.y;
      ok = ok && edge && on && l.foot_y == gd.band_top && l.top_y < l.foot_y;
    }
    return ok && shown > 0;
  };

  paint();
  // Where the cached overlay is blitted is known from what is drawn (no pixel scan): it must
  // hold every inked pixel, in each state below.
  int ink_outside = view.overlayInkOutside();
  int shown_a = 0;
  const bool a_ok = lines_ok(shown_a);
  const int n0 = view.noteGuideShown().zones;
  std::printf("editor_check: A on the default: %d zones, %zu keys, %d lines drawn\n", n0,
              view.noteGuideShown().keys.size(), shown_a);
  check(view.noteGuide() == guide::Look::Keys && a_ok &&
            static_cast<int>(view.noteGuideShown().keys.size()) == 2 * n0 - 1,
        "A: one key per zone and side, every line from the keys to the curve at a zone edge");

  // A drag of the centre handle: while it moves the lines leave the cached overlay; at release
  // they come back where the line now is. Only their strips are drawn again each time: the
  // overlay must then be what a fresh drawing gives, pixel for pixel.
  int stale = view.overlayStalePixels();
  {
    const auto c = proc.getSetup().curve.segments[0].control[2];
    float hx = 0.0f;
    float hy = 0.0f;
    view.worldToScreen(c.x, c.y, hx, hy);
    const Mouse mouse{view};
    const juce::Point<float> down(hx, hy);
    view.mouseDown(mouse.at(down, down));
    view.mouseDrag(mouse.at(down + juce::Point<float>(0.0f, -60.0f), down));
    paint();
    stale += view.overlayStalePixels();
    ink_outside += view.overlayInkOutside();
    view.mouseUp(mouse.at(down + juce::Point<float>(0.0f, -60.0f), down));
    paint();
    stale += view.overlayStalePixels();
    ink_outside += view.overlayInkOutside();
  }
  int shown_drag = 0;
  const bool drag_ok = lines_ok(shown_drag);
  std::printf("editor_check: after a drag of the centre handle 60 px up: %d lines drawn; the "
              "overlay's pixels unlike a fresh drawing: %d\n",
              shown_drag, stale);
  check(drag_ok && stale == 0,
        "after a drag the lines meet the moved line, and the overlay is as if drawn afresh");

  set_value(proc, pid::kScale, 1.0f); // Minor
  set_value(proc, pid::kRange, 3.0f);
  paint();
  ink_outside += view.overlayInkOutside();
  stale += view.overlayStalePixels();
  int shown_minor = 0;
  const bool minor_ok = lines_ok(shown_minor);
  std::printf("editor_check: minor over 3 octaves: %d zones (the processor's %d), %d lines\n",
              view.noteGuideShown().zones, bounce::plugin::zone_count(proc.pitchMap()),
              shown_minor);
  check(minor_ok && view.noteGuideShown().zones == bounce::plugin::zone_count(proc.pitchMap()) &&
            view.noteGuideShown().zones == 22,
        "the guide follows Scale and Range");

  set_value(proc, pid::kRoot, 50.0f); // D3
  set_value(proc, pid::kTranspose, 12.0f);
  paint();
  bool notes_ok = !view.noteGuideShown().keys.empty();
  for (const auto& k : view.noteGuideShown().keys) {
    notes_ok = notes_ok && k.note == bounce::plugin::zone_pitch(proc.pitchMap(), k.zone);
  }
  std::printf("editor_check: Root D3, Transpose +12: the centre key %s, the top key %s\n",
              bounce::plugin::note_name(view.noteGuideShown().keys.front().note).c_str(),
              bounce::plugin::note_name(view.noteGuideShown().keys.back().note).c_str());
  check(notes_ok, "the keys follow Root and Transpose: each the note its zone plays");

  set_value(proc, pid::kPitchSource, 1.0f); // Classic
  paint();
  ink_outside += view.overlayInkOutside();
  check(view.noteGuideShown().look == guide::Look::Off && view.noteGuideShown().keys.empty() &&
            view.noteGuideShown().lines.empty(),
        "Classic: nothing at the paper's foot");

  set_value(proc, pid::kPitchSource, 0.0f); // Position, the guide off (the old names)
  view.setNoteGuide(guide::Look::Off);
  paint();
  ink_outside += view.overlayInkOutside();
  view.setNoteGuide(guide::Look::Keys);
  paint();
  ink_outside += view.overlayInkOutside();
  stale += view.overlayStalePixels();
  std::printf("editor_check: the cached overlay's inked pixels outside where it is blitted: %d; "
              "unlike a fresh drawing: %d\n",
              ink_outside, stale);
  check(ink_outside == 0 && stale == 0,
        "the overlay is blitted wherever it has ink, and never stale (A, drag, minor, Classic, off)");
}

} // namespace

// B7.11: the note zones' width, by the grips on the keyboard's ends (mouse and keyboard) and
// Fit, through the real processor and editor; saved in the host's state; played.
void zone_width() {
  std::printf("-- the note zones' width (B7.11)\n");
  using bounce::plugin::WordChoice;
  namespace pid = bounce::plugin::param_id;
  BounceAudioProcessor proc;
  proc.setBallCount(24);
  auto ed = open_editor(proc);
  auto& view = ed->view();
  juce::Image img(juce::Image::ARGB, BounceView::kBaseWidth, BounceView::kBaseHeight, true);
  const auto paint = [&] {
    view.refreshParts();
    juce::Graphics g(img);
    view.paintEntireComponent(g, false);
  };
  paint();
  auto* right = view.zoneGrip(1);
  auto* left = view.zoneGrip(-1);
  check(!find_titled<WordChoice>(view, "Note zones' width") &&
            !find_titled<juce::Component>(view, "Follow host"), "no duplicate rack controls");
  if (right == nullptr || left == nullptr) {
    check(false, "both grips exist");
    return;
  }
  // Where the grips are: on the keyboard's ends, x = ±W.
  const auto grip_at = [&](double w, juce::Component* g, int side) {
    float sx = 0.0f, sy = 0.0f;
    view.worldToScreen(side * w, 0.0, sx, sy);
    return std::fabs(g->getBounds().toFloat().getCentreX() - sx) <= 1.0f;
  };
  auto traverser = view.createKeyboardFocusTraverser();
  const auto path = traverser->getAllComponents(&view);
  const auto at = std::find(path.begin(), path.end(), right);
  const bool on_path = at != path.begin() && at != path.end() && dynamic_cast<bounce::plugin::KeysDrawing*>(*(at - 1)) != nullptr &&
                       std::find(path.begin(), path.end(), left) == path.end();
  std::printf("editor_check: W %.3f; grips at the keyboard's ends: %s; the right one on the Tab "
              "path after keyboard: %s\n", proc.zoneWidth(),
              grip_at(6.0, right, 1) && grip_at(6.0, left, -1) ? "yes" : "no",
              on_path ? "yes" : "no");
  check(proc.pitchMap().field_fit && proc.zoneWidth() == 6.0 && grip_at(6.0, right, 1) && grip_at(6.0, left, -1) && on_path &&
            right->isVisible() && left->isVisible(),
        "the grips stand on the keyboard's ends (W = 6), the right one on the Tab path");

  // Mouse: the right grip dragged 60 px right; the left one dragged past the paper's edge.
  auto source = juce::Desktop::getInstance().getMainMouseSource();
  const auto drag = [&](juce::Component* g, float dx) {
    const auto c = g->getLocalBounds().toFloat().getCentre();
    const auto ev = [&](juce::Point<float> p) {
      return juce::MouseEvent(source, p, {}, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, g, g,
                              juce::Time::getCurrentTime(), c, juce::Time::getCurrentTime(), 1,
                              p != c);
    };
    g->mouseDown(ev(c));
    g->mouseDrag(ev(c + juce::Point<float>(dx, 0.0f)));
    g->mouseUp(ev(c + juce::Point<float>(dx, 0.0f)));
    paint();
  };
  float s6 = 0.0f, s7 = 0.0f, sy = 0.0f;
  view.worldToScreen(6.0, 0.0, s6, sy);
  view.worldToScreen(7.0, 0.0, s7, sy);
  const double px = 1.0 / (s7 - s6); // world units a px
  drag(right, 60.0f);
  const double w1 = proc.zoneWidth();
  const bool w1_ok = std::fabs(w1 - (6.0 + 60.0 * px)) <= px && !proc.pitchMap().field_fit &&
                     grip_at(w1, right, 1) && grip_at(w1, left, -1);
  drag(left, -2000.0f);
  const double w2 = proc.zoneWidth();
  float edge_x = 0.0f;
  view.worldToScreen(w2, 0.0, edge_x, sy);
  const auto paper = view.inkCanvas().getBounds().toFloat();
  std::printf("editor_check: right grip +60 px: W %.4f (expected %.4f, %.4f a px); left grip "
              "past the paper: W %.4f, its end at %.1f px (paper's right %.1f)\n", w1,
              6.0 + 60.0 * px, px, w2, edge_x, paper.getRight());
  drag(right, s6 - edge_x + 6.0f); // at the paper edge the grip is inset by half its width
  check(proc.pitchMap().field_fit && proc.zoneWidth() == 6.0,
        "snapping a grip back to the line restores automatic width");
  check(w1_ok, "a grip dragged sets W where it is let go, both ends follow, Fit off");
  check(std::fabs(edge_x - paper.getRight()) < 0.5f,
        "dragged past the paper, W stops at the paper's edge");

  // Keyboard: Right ×3, then Shift+Left: 0.1 and 1 world unit steps on the 0.1 grid.
  right->grabKeyboardFocus();
  proc.setZoneWidth(6.04, false);
  view.refreshParts();
  for (int i = 0; i < 3; ++i) {
    right->keyPressed(juce::KeyPress(juce::KeyPress::rightKey));
  }
  const double k1 = proc.zoneWidth();
  right->keyPressed(juce::KeyPress(juce::KeyPress::leftKey, juce::ModifierKeys::shiftModifier, 0));
  const double k2 = proc.zoneWidth();
  for (int i = 0; i < 200; ++i) {
    right->keyPressed(juce::KeyPress(juce::KeyPress::leftKey, juce::ModifierKeys::shiftModifier, 0));
  }
  const double k3 = proc.zoneWidth();
  std::printf("editor_check: keys from W 6.04: Right x3 -> %.4f, Shift+Left -> %.4f, Shift+Left "
              "x200 -> %.4f\n", k1, k2, k3);
  check(std::fabs(k1 - 6.3) < 1e-9 && std::fabs(k2 - 5.3) < 1e-9 && k3 == bounce::plugin::kMinFieldHalfWidth,
        "the arrows widen and narrow W by 0.1 (Shift: 1), never under the narrowest");

  // Fit: W is the line's reach (the default line: 6); a drag of the line's right end moves it.
  proc.setZoneWidth(3.0, false);
  view.refreshParts();
  right->keyPressed(juce::KeyPress(juce::KeyPress::homeKey));
  paint();
  const double f0 = proc.zoneWidth();
  const bool fit_on = proc.pitchMap().field_fit;
  double y_end = 0.0;
  {
    const auto c = proc.getSetup().curve.segments.back().control[2];
    float hx = 0.0f, hy = 0.0f;
    view.worldToScreen(c.x, c.y, hx, hy);
    const Mouse mouse{view};
    const juce::Point<float> down(hx, hy);
    view.mouseDown(mouse.at(down, down));
    view.mouseDrag(mouse.at(down + juce::Point<float>(90.0f, 0.0f), down));
    paint();
    view.mouseUp(mouse.at(down + juce::Point<float>(90.0f, 0.0f), down));
    paint();
  }
  const auto after = proc.getSetup();
  const auto end = after.curve.segments.back().control[2];
  y_end = end.y;
  const double reach = bounce::plugin::line_reach(after.curve);
  const double f1 = proc.zoneWidth();
  // The guide's outer line on the right: x = W, meeting the line at its end.
  const auto& gd = view.noteGuideShown();
  bool outer_meets = false;
  for (const auto& l : gd.lines) {
    if (l.edge == gd.zones && l.x > 0.0) {
      double y = 0.0;
      outer_meets = l.x == end.x && l.meets && l.shown() &&
                    bounce::plugin::guide::lowest_crossing(after.curve, l.x, y) && y == l.y &&
                    l.y <= y_end;
    }
  }
  const auto m = proc.pitchMap();
  int top = 0;
  for (int z = 0; z < bounce::plugin::zone_count(m); ++z) {
    top = std::max(top, bounce::plugin::zone_pitch(m, z));
  }
  std::printf("editor_check: Fit: W %.4f (the line reaches %.4f); the right end dragged 90 px: "
              "end x %.4f, W %.4f, grip there %s, its note %d (top %d), the outer guide line meets "
              "it %s\n", f0, 6.0, end.x, f1, grip_at(f1, right, 1) ? "yes" : "no",
              bounce::plugin::position_pitch(m, end.x), top, outer_meets ? "yes" : "no");
  check(fit_on && f0 == 6.0, "Fit the line: W is the line's reach");
  check(f1 == reach && f1 == end.x && grip_at(f1, right, 1) &&
            view.pitchShown().field_half_width == f1 &&
            bounce::plugin::position_pitch(m, end.x) == top && outer_meets,
        "with Fit, a dragged end takes W along: it plays the top note, the guide's outer line meets it");

  // The host's state: Fit and W saved, restored into another processor; Fixed has no field_fit.
  const auto blob = saved(proc);
  const juce::String json = juce::String::fromUTF8(static_cast<const char*>(blob.getData()),
                                                   static_cast<int>(blob.getSize()));
  BounceAudioProcessor other;
  other.setStateInformation(blob.getData(), static_cast<int>(blob.getSize()));
  proc.setZoneWidth(4.5, false);
  const auto blob2 = saved(proc);
  const juce::String json2 = juce::String::fromUTF8(static_cast<const char*>(blob2.getData()),
                                                    static_cast<int>(blob2.getSize()));
  BounceAudioProcessor third;
  third.setStateInformation(blob2.getData(), static_cast<int>(blob2.getSize()));
  std::printf("editor_check: state: Fit in the JSON %s, restored W %.4f fit %s; Fixed 4.5: "
              "field_fit in the JSON %s, restored W %.4f fit %s\n",
              json.contains("\"field_fit\": true") ? "yes" : "no", other.zoneWidth(),
              other.pitchMap().field_fit ? "on" : "off",
              json2.contains("field_fit") ? "yes" : "no", third.zoneWidth(),
              third.pitchMap().field_fit ? "on" : "off");
  check(json.contains("\"field_fit\": true") && other.zoneWidth() == f1 &&
            other.pitchMap().field_fit && !json2.contains("field_fit") &&
            third.zoneWidth() == 4.5 && !third.pitchMap().field_fit,
        "W and Fit go into the host's state and come back from it");

  // Played: W changed at the same block in two runs gives the same MIDI, unlike no change.
  const auto run = [&](BounceAudioProcessor& p, double w_after) {
    constexpr double kSr = 48000.0;
    constexpr int kBlock = 256;
    p.setZoneWidth(4.5, false);
    p.prepareToPlay(kSr, kBlock);
    juce::AudioBuffer<float> buffer(0, kBlock);
    juce::MidiBuffer midi;
    midi.ensureSize(2048);
    p.resetPlay();
    for (int k = 0; k < 4; ++k) {
      p.processBlock(buffer, midi);
    }
    p.play();
    std::uint64_t h = 1469598103934665603ull;
    long ons = 0;
    const int blocks = static_cast<int>(8.0 * kSr / kBlock);
    for (int b = 0; b < blocks; ++b) {
      if (b == blocks / 2) {
        p.setZoneWidth(w_after, false); // as a grip does, while playing
      }
      p.processBlock(buffer, midi);
      for (const auto meta : midi) {
        ons += ((meta.data[0] & 0xF0) == 0x90 && meta.data[2] > 0) ? 1 : 0;
        for (int k = 0; k < meta.numBytes; ++k) {
          h = (h ^ meta.data[k]) * 1099511628211ull;
        }
        h = (h ^ static_cast<std::uint64_t>(b * kBlock + meta.samplePosition)) * 1099511628211ull;
      }
    }
    p.resetPlay();
    for (int k = 0; k < 4; ++k) {
      p.processBlock(buffer, midi);
    }
    return std::pair<std::uint64_t, long>{h, ons};
  };
  const auto a = run(third, 9.0);
  const auto b = run(third, 9.0);
  const auto c = run(third, 4.5);
  std::printf("editor_check: 8 s, 24 balls, W 4.5 -> 9 at 4 s: %ld note-ons, hash %016llx / "
              "%016llx; without the change %016llx\n", a.second,
              static_cast<unsigned long long>(a.first), static_cast<unsigned long long>(b.first),
              static_cast<unsigned long long>(c.first));
  check(a.second > 0 && a == b && a.first != c.first,
        "a change while playing is heard, and replays the same MIDI");

  // Classic: no keyboard, no grips; Fixed / Fit faint.
  set_value(proc, pid::kPitchSource, 1.0f);
  paint();
  check(!right->isVisible() && !left->isVisible(), "Classic: no grips");
}

// A note zone's note set by hand: a double-click on a key of the keyboard, a note typed, Enter.
void zone_notes() {
  std::printf("-- a zone's note set by hand\n");
  using bounce::plugin::zone_pitch;
  using bounce::plugin::zone_note_set;
  BounceAudioProcessor proc;
  proc.setBallCount(6);
  auto ed = open_editor(proc);
  auto& view = ed->view();
  juce::Image img(juce::Image::ARGB, BounceView::kBaseWidth, BounceView::kBaseHeight, true);
  const auto paint = [&] {
    view.refreshParts();
    juce::Graphics g(img);
    view.paintEntireComponent(g, false);
  };
  paint();
  auto source = juce::Desktop::getInstance().getMainMouseSource();
  auto event = [&](juce::Point<float> p, int clicks) {
    return juce::MouseEvent(source, p, {}, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, &view, &view,
                            juce::Time::getCurrentTime(), p, juce::Time::getCurrentTime(), clicks,
                            false);
  };
  auto double_click = [&](juce::Point<float> p) {
    view.mouseDown(event(p, 1));
    view.mouseUp(event(p, 1));
    view.mouseDown(event(p, 2));
    view.mouseUp(event(p, 2));
    view.mouseDoubleClick(event(p, 2));
    view.refreshParts();
  };
  auto press = [&](int key) {
    view.zoneNoteField()->keyPressed(juce::KeyPress(key));
    juce::MessageManager::getInstance()->runDispatchLoopUntil(30);
    view.refreshParts();
  };
  // Zone 3's key right of the centre, found as the mouse finds it.
  const int zone = 3;
  const float y = static_cast<float>(view.noteNamesBand().getCentreY());
  float lo = -1.0f, hi = -1.0f;
  for (float x = static_cast<float>(view.getWidth()) - 1.0f; x >= 0.0f; x -= 0.5f) {
    if (view.guideKeyAt(x, y) == zone) {
      hi = hi < 0.0f ? x : hi;
      lo = x;
    } else if (hi >= 0.0f) {
      break;
    }
  }
  check(hi > lo, "the key of zone 3 is under the mouse");
  const juce::Point<float> key(0.5f * (lo + hi), y);
  const int balls = static_cast<int>(proc.getSetup().balls.size());
  const int scale_note = zone_pitch(proc.pitchMap(), zone); // F3 in C major
  double_click(key);
  const bool opened = view.zoneNoteOpen();
  const juce::String shown = opened ? view.zoneNoteField()->getText() : juce::String();
  std::printf("editor_check: double-click on zone %d's key at (%.1f, %.1f): box %s, showing "
              "\"%s\"\n", zone, key.x, key.y, opened ? "open" : "closed", shown.toRawUTF8());
  check(opened && shown == juce::String(bounce::plugin::note_name(scale_note).c_str()),
        "a double-click on a key opens its zone's note");
  check(static_cast<int>(proc.getSetup().balls.size()) == balls,
        "a double-click on a key adds no ball");

  // D3, Enter: the zone plays it (both sides: one zone), the key says so.
  view.zoneNoteField()->setText("D3", juce::sendNotification);
  press(juce::KeyPress::returnKey);
  paint();
  const auto m = proc.pitchMap();
  bool keys_ok = true;
  int keys = 0;
  for (const auto& k : view.noteGuideShown().keys) {
    if (k.zone == zone) {
      ++keys;
      keys_ok = keys_ok && k.note == 50 && k.manual;
    } else {
      keys_ok = keys_ok && !k.manual;
    }
  }
  std::printf("editor_check: typed D3: box %s, zone %d plays %d (set by hand: %s), %d keys "
              "show it\n", view.zoneNoteOpen() ? "open" : "closed", zone, zone_pitch(m, zone),
              zone_note_set(m, zone) ? "yes" : "no", keys);
  check(!view.zoneNoteOpen() && zone_pitch(m, zone) == 50 && zone_note_set(m, zone) &&
            keys == 2 && keys_ok,
        "Enter sets the zone's note, on both sides of the centre");
  check(zone_pitch(m, zone + 1) == zone_pitch(bounce::plugin::PitchMap{}, zone + 1),
        "the other zones keep their notes");

  // Not a note: still open, nothing changed; Escape leaves.
  double_click(key);
  view.zoneNoteField()->setText("H9", juce::sendNotification);
  press(juce::KeyPress::returnKey);
  const bool still = view.zoneNoteOpen();
  press(juce::KeyPress::escapeKey);
  check(still && !view.zoneNoteOpen() && zone_pitch(proc.pitchMap(), zone) == 50,
        "a word that is not a note keeps the box open and changes nothing");

  // Saved with the host's state.
  juce::MemoryBlock state;
  proc.getStateInformation(state);
  BounceAudioProcessor other;
  other.setStateInformation(state.getData(), static_cast<int>(state.getSize()));
  check(zone_pitch(other.pitchMap(), zone) == 50 && zone_note_set(other.pitchMap(), zone),
        "the zone's note is saved with the host's state");

  // While playing too; emptied: the scale's note again.
  proc.play();
  run_messages(60);
  double_click(key);
  const bool open_playing = view.zoneNoteOpen();
  view.zoneNoteField()->setText("", juce::sendNotification);
  press(juce::KeyPress::returnKey);
  paint();
  bool none_manual = true;
  for (const auto& k : view.noteGuideShown().keys) {
    none_manual = none_manual && !k.manual;
  }
  check(open_playing && zone_pitch(proc.pitchMap(), zone) == scale_note &&
            !zone_note_set(proc.pitchMap(), zone) && none_manual,
        "while playing too; an empty box gives the zone back to the scale");
  proc.pause();
}

// B7.4: adding and removing the line's points, through the real processor and editor.
void line_points() {
  std::printf("-- the line's points (B7.4)\n");
  namespace curve = bounce::core::curve;
  BounceAudioProcessor proc;
  proc.setBallCount(12);
  auto ed = open_editor(proc);
  auto& view = ed->view();
  view.refreshParts();
  auto* points = view.linePoints();
  auto pieces = [&] { return static_cast<int>(proc.getSetup().curve.segments.size()); };
  const auto line0 = proc.getSetup().curve;

  // On the Tab path, right after the trace switch, named.
  auto traverser = view.createKeyboardFocusTraverser();
  const auto path = traverser->getAllComponents(&view);
  const auto at = std::find(path.begin(), path.end(), points);
  const bool after_trace = at != path.begin() && at != path.end() &&
                           (*(at - 1))->getTitle().containsIgnoreCase("trace");
  std::printf("editor_check: \"%s\" on the Tab path after the trace switch: %s\n",
              points->getTitle().toRawUTF8(), after_trace ? "yes" : "no");
  check(after_trace && points->getTitle().isNotEmpty(),
        "the line's points are on the Tab path, after the trace switch");

  auto source = juce::Desktop::getInstance().getMainMouseSource();
  auto event = [&](juce::Point<float> p, int clicks) {
    return juce::MouseEvent(source, p, {}, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, &view, &view,
                            juce::Time::getCurrentTime(), p, juce::Time::getCurrentTime(), clicks,
                            false);
  };
  // A double-click as JUCE sends it: down, up, down, up, then the double-click.
  auto double_click = [&](juce::Point<float> p) {
    view.mouseDown(event(p, 1));
    view.mouseUp(event(p, 1));
    view.mouseDown(event(p, 2));
    view.mouseUp(event(p, 2));
    view.mouseDoubleClick(event(p, 2));
    view.refreshParts();
  };
  auto screen = [&](curve::Vec2 w) {
    float x = 0.0f, y = 0.0f;
    view.worldToScreen(w.x, w.y, x, y);
    return juce::Point<float>(x, y);
  };
  auto same_line = [](const curve::CompiledPiecewiseBezier& a, const curve::CompiledPiecewiseBezier& b,
                      double tol) {
    if (a.segments.size() != b.segments.size()) {
      return false;
    }
    for (std::size_t i = 0; i < a.segments.size(); ++i) {
      for (std::size_t c = 0; c < 3; ++c) {
        const auto& p = a.segments[i].control[c];
        const auto& q = b.segments[i].control[c];
        if (std::abs(p.x - q.x) > tol || std::abs(p.y - q.y) > tol) {
          return false;
        }
      }
    }
    return true;
  };

  // A double-click on the line, on the left piece at about 0.4 of it.
  const auto on_line = screen(curve::eval(line0.segments[0], 0.4));
  double_click(on_line);
  const auto line1 = proc.getSetup().curve;
  const int chosen1 = view.selectedPoint();
  std::printf("editor_check: double-click on the line at (%.1f, %.1f): pieces %zu -> %d in the "
              "processor, chosen point %d, setup pending %s\n", on_line.x, on_line.y,
              line0.segments.size(), pieces(), chosen1, view.setupPending() ? "yes" : "no");
  check(pieces() == 3 && chosen1 == 1 && !view.setupPending(),
        "a double-click on the line adds a point there, handed over at once, chosen");
  // The halves trace the piece it was: each of their points lies on it (to the sampling).
  double off = 0.0;
  for (int k = 0; k <= 40; ++k) {
    const auto a = curve::eval(line1.segments[k <= 20 ? 0 : 1], (k % 21) / 20.0);
    double best = 1e9;
    for (int j = 0; j <= 4000; ++j) {
      const auto q = curve::eval(line0.segments[0], j / 4000.0);
      best = std::min(best, std::hypot(a.x - q.x, a.y - q.y));
    }
    off = std::max(off, best);
  }
  std::printf("editor_check: the new left half lies on the old piece within %.2g world units "
              "(sampled at 1/4000)\n", off);
  check(off < 2e-3, "the split keeps the line's shape");

  // A double-click on the new joint removes it: the line as it was.
  double_click(screen(curve::eval(line1.segments[1], 0.0)));
  const auto line2 = proc.getSetup().curve;
  std::printf("editor_check: double-click on the new joint: pieces %d, the line as it was within "
              "1e-9: %s\n", pieces(), same_line(line2, line0, 1e-9) ? "yes" : "no");
  check(pieces() == 2 && same_line(line2, line0, 1e-9), "a double-click on a joint removes it");

  // On an end: refused, and said. Off the line: nothing.
  double_click(screen(curve::eval(line0.segments[0], 0.0)));
  const juce::String end_said = view.statusText();
  const int after_end = pieces();
  double_click(on_line + juce::Point<float>(0.0f, -40.0f));
  const int after_off = pieces();
  std::printf("editor_check: double-click on an end: pieces %d, status \"%s\"; 40 px off the "
              "line: pieces %d\n", after_end, end_said.toRawUTF8(), after_off);
  check(after_end == 2 && end_said.contains("ends") && after_off == 2,
        "an end stays (and the paper says why); off the line nothing changes");

  // A click on a joint chooses it; Delete removes it.
  double_click(on_line);
  const auto joint = screen(bounce::plugin::line_point(proc.getSetup().curve, 1));
  view.mouseDown(event(joint, 1));
  view.mouseUp(event(joint, 1));
  const int chosen = view.selectedPoint();
  view.keyPressed(juce::KeyPress(juce::KeyPress::deleteKey));
  std::printf("editor_check: click on the joint chooses point %d, Delete: pieces %d\n", chosen,
              pieces());
  check(chosen == 1 && pieces() == 2, "a click chooses a joint, Delete removes it");

  // The keyboard: Left / Right choose, + adds, Delete removes.
  points->grabKeyboardFocus();
  view.selectPoint(0);
  points->keyPressed(juce::KeyPress('+', juce::ModifierKeys(), '+'));
  const int k_add = pieces();
  const int k_chosen = view.selectedPoint();
  points->keyPressed(juce::KeyPress(juce::KeyPress::rightKey));
  points->keyPressed(juce::KeyPress(juce::KeyPress::leftKey));
  const int k_back = view.selectedPoint();
  points->keyPressed(juce::KeyPress(juce::KeyPress::deleteKey));
  const int k_del = pieces();
  points->keyPressed(juce::KeyPress(juce::KeyPress::rightKey));
  points->keyPressed(juce::KeyPress(juce::KeyPress::rightKey));
  points->keyPressed(juce::KeyPress(juce::KeyPress::rightKey));
  const int k_end = view.selectedPoint();
  std::printf("editor_check: keys: + from the left end -> %d pieces, point %d chosen; right left "
              "-> %d; Delete -> %d pieces; right x3 stops at point %d\n", k_add, k_chosen, k_back,
              k_del, k_end);
  check(k_add == 3 && k_chosen == 1 && k_back == 1 && k_del == 2 && k_end == 2,
        "the keyboard chooses, adds and removes points");

  // A joint dragged near a note zone's edge lands on it exactly (within 4 px); 8 px off, not.
  {
    const auto pitch = view.pitchShown();
    const int nz = bounce::plugin::zone_count(pitch);
    const double edge = -bounce::plugin::zone_lower_bound(pitch.field_half_width, nz, 2);
    const auto j = bounce::plugin::line_point(proc.getSetup().curve, 1);
    float ex = 0.0f, ey = 0.0f, ex1 = 0.0f, unused = 0.0f;
    view.worldToScreen(edge, j.y + 1.0, ex, ey);
    view.worldToScreen(edge + 1.0, j.y + 1.0, ex1, unused);
    const float px_per_unit = ex1 - ex;
    auto drag_joint_to = [&](float dx_px) {
      const auto from = screen(bounce::plugin::line_point(proc.getSetup().curve, 1));
      const juce::Point<float> to(ex + dx_px, ey);
      view.mouseDown(event(from, 1));
      view.mouseDrag(juce::MouseEvent(source, to, {}, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, &view, &view,
                                      juce::Time::getCurrentTime(), from,
                                      juce::Time::getCurrentTime(), 1, true));
      view.mouseUp(event(to, 1));
      return bounce::plugin::line_point(proc.getSetup().curve, 1).x;
    };
    const double near_x = drag_joint_to(2.0f);
    const double far_x = drag_joint_to(8.0f);
    const int zone_at = bounce::plugin::zone_of_x(near_x, pitch.field_half_width, nz);
    const int zone_in = bounce::plugin::zone_of_x(std::nextafter(near_x, 0.0), pitch.field_half_width, nz);
    std::printf("editor_check: zone edge at x = %.17g (%.1f px a unit): joint dragged 2 px off -> "
                "x = %.17g (zones %d | %d either side), 8 px off -> x = %.6g\n", edge,
                static_cast<double>(px_per_unit), near_x, zone_in, zone_at, far_x);
    check(near_x == edge && zone_at == 2 && zone_in == 1 && far_x != edge,
          "a joint snaps onto a note zone's edge exactly within 4 px, not from 8 px");
  }

  // Up to 64 pieces; the 65th refused, and said.
  int guard = 0;
  while (pieces() < bounce::plugin::kMaxLinePieces && guard++ < 200) {
    view.selectPoint(guard % pieces());
    points->keyPressed(juce::KeyPress('+', juce::ModifierKeys(), '+'));
  }
  const int full = pieces();
  points->keyPressed(juce::KeyPress('+', juce::ModifierKeys(), '+'));
  view.refreshParts();
  const juce::String full_said = view.statusText();
  std::printf("editor_check: %d pieces after %d presses of +; one more: %d pieces, status \"%s\"\n",
              full, guard, pieces(), full_said.toRawUTF8());
  check(full == 64 && pieces() == 64 && full_said.contains("64"),
        "64 pieces at most, the 65th refused and said");

  // While playing: nothing.
  proc.play();
  const int before_play = pieces();
  double_click(on_line);
  view.selectPoint(3);
  view.keyPressed(juce::KeyPress(juce::KeyPress::deleteKey));
  const int while_playing = pieces();
  proc.pause();
  std::printf("editor_check: while playing a double-click and Delete: pieces %d -> %d\n",
              before_play, while_playing);
  check(while_playing == before_play, "while playing the line is not edited");

  // Down to 5 pieces, then the host's state and back, bit for bit.
  while (pieces() > 5) {
    view.removePoint(1 + pieces() / 3);
  }
  const auto edited = proc.getSetup().curve;
  const auto blob = saved(proc);
  BounceAudioProcessor other;
  other.setStateInformation(blob.getData(), static_cast<int>(blob.getSize()));
  const bool back = same_line(other.getSetup().curve, edited, 0.0);
  std::printf("editor_check: 5 pieces into the host's state and back into a new processor: bit "
              "for bit %s\n", back ? "yes" : "no");
  check(back, "the edited line goes into the host's state and comes back bit for bit");
  const auto a = play_hash(other, 10.0);
  const auto b = play_hash(other, 10.0);
  std::printf("editor_check: 10 s, 12 balls, the edited line: %ld note-ons, hash %016llx / "
              "%016llx\n", a.note_on, static_cast<unsigned long long>(a.hash),
              static_cast<unsigned long long>(b.hash));
  check(a.note_on > 0 && a.note_on == b.note_on && a.hash == b.hash,
        "the edited line replayed twice, the same MIDI");
}

// B7.5: the starting shapes, through the real processor and editor.
void line_shapes() {
  std::printf("-- the starting shapes (B7.5)\n");
  using bounce::plugin::LineShape;
  BounceAudioProcessor proc;
  proc.setBallCount(12);
  auto ed = open_editor(proc);
  auto& view = ed->view();
  view.refreshParts();

  auto traverser = view.createKeyboardFocusTraverser();
  const auto path = traverser->getAllComponents(&view);
  const bool first = !path.empty() && path.front() == &view.shapesButton();
  std::printf("editor_check: \"%s\" first on the Tab path: %s\n",
              view.shapesButton().getTitle().toRawUTF8(), first ? "yes" : "no");
  check(first && view.shapesButton().getTitle().isNotEmpty(),
        "the Shapes button is first on the Tab path, named");

  auto clear_of_line = [](const bounce::plugin::LiveSetup& s) {
    std::vector<double> hs;
    for (const auto& b : s.balls) {
      bounce::plugin::line_heights_at(s.curve, b.init.x0, hs);
      if (hs.empty()) {
        return false;
      }
      for (double y : hs) {
        if (!(y < b.init.y0)) {
          return false;
        }
      }
    }
    return true;
  };
  bool all_ok = true;
  for (int k = 0; k < bounce::plugin::kLineShapeCount; ++k) {
    const auto shape = static_cast<LineShape>(k);
    const bool done = view.applyShape(shape, 4);
    view.refreshParts();
    const auto s = proc.getSetup();
    const bool ok = done && !view.setupPending() && clear_of_line(s) &&
                    bounce::plugin::line_valid(s.curve);
    std::printf("editor_check: %-14s pieces %2zu, balls %2zu, every ball above it: %s; status "
                "\"%s\"\n", std::string(bounce::plugin::line_shape_name(shape)).c_str(),
                s.curve.segments.size(), s.balls.size(), ok ? "yes" : "no",
                view.statusText().toRawUTF8());
    all_ok = all_ok && ok;
  }
  check(all_ok, "each shape reaches the processor at once, every ball above the line");
  const auto timed = proc.getSetup(); // Steps in time, 4 steps
  check(timed.line_count == 4 && proc.ballCount() == 4 &&
            view.statusText().contains("1 2 3 4"),
        "Steps in time sets 4 balls (the parameter follows) and says 1 2 3 4 hits a bar");

  proc.play();
  const auto before = proc.getSetup().curve.segments.size();
  const bool refused = !view.applyShape(LineShape::Bowl, 0);
  view.refreshParts();
  const juce::String said = view.statusText();
  proc.pause();
  std::printf("editor_check: while playing, Bowl: refused %s, pieces %zu -> %zu, status \"%s\"\n",
              refused ? "yes" : "no", before, proc.getSetup().curve.segments.size(),
              said.toRawUTF8());
  check(refused && proc.getSetup().curve.segments.size() == before && said.contains("pause"),
        "while playing no shape is applied, and the paper says why");

  view.applyShape(LineShape::Steps, 6);
  const auto shaped = proc.getSetup().curve;
  const auto blob = saved(proc);
  BounceAudioProcessor other;
  other.setStateInformation(blob.getData(), static_cast<int>(blob.getSize()));
  bool back = other.getSetup().curve.segments.size() == shaped.segments.size();
  for (std::size_t i = 0; back && i < shaped.segments.size(); ++i) {
    for (std::size_t c = 0; c < 3; ++c) {
      back = back && other.getSetup().curve.segments[i].control[c].x == shaped.segments[i].control[c].x &&
             other.getSetup().curve.segments[i].control[c].y == shaped.segments[i].control[c].y;
    }
  }
  const auto a = play_hash(other, 10.0);
  const auto b = play_hash(other, 10.0);
  std::printf("editor_check: Steps (6) into the host's state and back: bit for bit %s; 10 s: %ld "
              "note-ons, hash %016llx / %016llx\n", back ? "yes" : "no", a.note_on,
              static_cast<unsigned long long>(a.hash), static_cast<unsigned long long>(b.hash));
  check(back && a.note_on > 0 && a.hash == b.hash,
        "a shaped line goes into the host's state and back, and replays the same MIDI");
}

// B7.6 (D56): room beyond the paper. Every factory preset's points grabbed where they are
// drawn (pinned on the edge where they lie off the paper) and moved; a point dragged off the
// paper grabbed again and brought back.
void paper_room() {
  std::printf("-- room beyond the paper (B7.6)\n");
  using bounce::plugin::PinnedPoint;
  namespace curve = bounce::core::curve;
  BounceAudioProcessor proc;
  auto ed = open_editor(proc);
  auto& view = ed->view();
  view.refreshParts();
  const auto canvas = view.inkCanvas().getBounds().toFloat();
  auto source = juce::Desktop::getInstance().getMainMouseSource();
  auto at = [&](juce::Point<float> p, juce::Point<float> down) {
    return juce::MouseEvent(source, p, {}, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, &view, &view,
                            juce::Time::getCurrentTime(), down, juce::Time::getCurrentTime(), 1,
                            p != down);
  };
  auto drawn = [&](curve::Vec2 w) {
    const PinnedPoint q = view.onPaper(w.x, w.y);
    return juce::Point<float>(static_cast<float>(q.x), static_cast<float>(q.y));
  };
  auto points_of = [&](const bounce::plugin::LiveSetup& s) {
    return bounce::plugin::grab_points(s.curve, s.line_p0, s.line_p1);
  };

  const auto factory = bounce::plugin::factory_presets();
  {
    const char* name = "pinned";
    int total = 0, grabbed = 0, off_drawn = 0, pinned_n = 0, shadowed = 0, undrawn = 0;
    for (const auto& e : factory) {
      bounce::plugin::LiveSetup preset;
      bounce::plugin::SetupLoadReport report;
      bounce::plugin::load_preset(e, preset, report);
      proc.loadPreset(preset);
      view.refreshParts();
      const auto pts = points_of(proc.getSetup());
      const auto world = view.paperWorld();
      // B7.12: a straight piece's handle is not drawn (grab_points lists piece k's controls at
      // 3k … 3k + 2, its handle at 3k + 1).
      const auto& segs = proc.getSetup().curve.segments;
      const auto not_drawn = [&](std::size_t i) {
        return i < 3 * segs.size() && i % 3 == 1 && !view.middleShown(static_cast<int>(i / 3));
      };
      int n_grabbed = 0, n_pinned = 0, n_undrawn = 0;
      for (std::size_t i = 0; i < pts.size(); ++i) {
        if (not_drawn(i)) {
          ++n_undrawn;
          continue;
        }
        const auto from = drawn(pts[i]);
        if (!canvas.contains(from)) {
          ++off_drawn;
        }
        if (view.onPaper(pts[i].x, pts[i].y).pinned()) {
          ++n_pinned;
        }
        // Drawn on the very place of another point that is not the same point: one hides it.
        for (std::size_t j = 0; j < pts.size(); ++j) {
          if (j != i && !not_drawn(j) && from.getDistanceFrom(drawn(pts[j])) < 0.5f &&
              (pts[j].x != pts[i].x || pts[j].y != pts[i].y)) {
            ++shadowed;
            break;
          }
        }
        // Grabbed where it is drawn, dragged 30 px towards the paper's middle, let go.
        const float dy = from.y > canvas.getCentreY() ? -30.0f : 30.0f;
        const auto to = from + juce::Point<float>(0.0f, dy);
        view.mouseDown(at(from, from));
        view.mouseDrag(at(from + juce::Point<float>(0.0f, dy / 2.0f), from));
        view.mouseDrag(at(to, from));
        view.mouseUp(at(to, from));
        view.refreshParts();
        const auto after = points_of(proc.getSetup());
        const bool moved = after.size() == pts.size() &&
                           (after[i].x != pts[i].x || after[i].y != pts[i].y);
        n_grabbed += moved ? 1 : 0;
        proc.loadPreset(preset); // back as it was, for the next point
        view.refreshParts();
      }
      std::printf("editor_check: %s %-14s world y %6.2f … %5.2f: %2d of %2zu points grabbed and "
                  "moved, %d pinned on the edge (%d handles of straight pieces not drawn)\n",
                  name, e.name.c_str(), world.y_min, world.y_max, n_grabbed,
                  pts.size() - static_cast<std::size_t>(n_undrawn), n_pinned, n_undrawn);
      total += static_cast<int>(pts.size()) - n_undrawn;
      undrawn += n_undrawn;
      grabbed += n_grabbed;
      pinned_n += n_pinned;
    }
    std::printf("editor_check: %s: %d of %d points grabbed and moved; drawn off the canvas %d; "
                "pinned %d; hidden under another %d; straight pieces' handles not drawn %d\n",
                name, grabbed, total, off_drawn, pinned_n, shadowed, undrawn);
    check(grabbed == total && off_drawn == 0 && shadowed == 0 && pinned_n > 0,
          "every factory preset's point drawn on the paper (pinned where off it), grabbed and "
          "moved");
  }

  // A point dragged off the paper (the mouse 300 px under it), let go, grabbed again where it
  // is drawn, and brought back.
  {
    const char* name = "pinned";
    proc.loadPreset(BounceAudioProcessor().getSetup()); // the default line
    view.refreshParts();
    const auto base = view.paperWorld();
    const int joint = 1; // the default line's centre
    const auto p0 = bounce::plugin::line_point(proc.getSetup().curve, joint);
    const auto from = drawn(p0);
    const auto far = juce::Point<float>(from.x, canvas.getBottom() + 300.0f);
    view.mouseDown(at(from, from));
    view.mouseDrag(at(far, from));
    view.mouseUp(at(far, from));
    view.refreshParts();
    const auto off = bounce::plugin::line_point(proc.getSetup().curve, joint);
    const auto room_world = bounce::plugin::drag_room(base);
    const auto world = view.paperWorld();
    const PinnedPoint shown = view.onPaper(off.x, off.y);
    const auto again = drawn(off);
    // A click that wobbles 2 px moves a pinned point nowhere (handed over at the release);
    // then it is grabbed again and dragged up onto the paper's middle.
    const auto wobble = again + juce::Point<float>(0.0f, -2.0f);
    view.mouseDown(at(again, again));
    view.mouseDrag(at(wobble, again));
    view.mouseUp(at(wobble, again));
    view.refreshParts();
    const auto wobbled = bounce::plugin::line_point(proc.getSetup().curve, joint);
    // The user (D56): "it should move from where it is". Grabbed on the edge, it moves by the
    // mouse's motion from where it lies, not to the mouse: dragged up a whole number of px that
    // brings it to y 3.37, it is half way there with the mouse half way, then there.
    const double px_per_unit = drawn({0.0, 1.0}).y - drawn({0.0, 2.0}).y;
    const double goal_y = 3.37;
    const float lift = static_cast<float>(std::round((goal_y - wobbled.y) * px_per_unit));
    const auto grab = drawn(wobbled);
    const auto half = juce::Point<float>(grab.x, grab.y - std::round(lift / 2.0f));
    const auto target = juce::Point<float>(grab.x, grab.y - lift);
    // Where the mouse is, half way, in the world (the paper's scale from y 0).
    const double mouse_half_y =
        (drawn({0.0, 0.0}).y - static_cast<float>(juce::roundToInt(half.y))) / px_per_unit;
    view.mouseDown(at(grab, grab));
    view.mouseDrag(at(half, grab));
    view.handOverSetup();
    const auto midway = bounce::plugin::line_point(proc.getSetup().curve, joint);
    view.mouseDrag(at(target, grab));
    view.mouseUp(at(target, grab));
    view.refreshParts();
    const auto back = bounce::plugin::line_point(proc.getSetup().curve, joint);
    const PinnedPoint back_shown = view.onPaper(back.x, back.y);
    const double want_mid = wobbled.y + std::round(lift / 2.0f) / px_per_unit;
    const double want_back = wobbled.y + lift / px_per_unit;
    std::printf("editor_check: %s: the centre dragged 300 px under the paper -> y %.3f (room "
                "%.2f), drawn at (%.0f, %.0f) %s, world y %.2f … %.2f; a 2 px wobble -> y %.3f; "
                "grabbed there and lifted %.0f px (%.1f px a unit): half way y %.4f (wanted "
                "%.4f; the mouse at y %.4f), then y %.4f (wanted %.4f) %s, x %.4f -> %.4f, "
                "world y %.2f … %.2f; gaps %.1e, %.1e\n", name, off.y, room_world.y_min, shown.x, shown.y,
                shown.pinned() ? "pinned" : "on the paper", world.y_min, world.y_max, wobbled.y,
                lift, px_per_unit, midway.y, want_mid, mouse_half_y, back.y, want_back,
                back_shown.pinned() ? "pinned" : "on the paper", wobbled.x, back.x,
                view.paperWorld().y_min, view.paperWorld().y_max, midway.y - want_mid,
                back.y - want_back);
    const bool clamped = off.y == room_world.y_min;
    const bool shown_ok = canvas.contains(again) && shown.pinned() && shown.out_y == -1 &&
                          world == base;
    const bool wobble_ok = wobbled.y == off.y && wobbled.x == off.x; // pinned, it holds still
    // Within 1e-4 (0.004 px): the px are floats on the way; the mouse is far away (> 1).
    const bool relative_ok = std::abs(midway.y - want_mid) < 1e-4 &&
                             std::abs(midway.y - mouse_half_y) > 1.0 &&
                             std::abs(back.y - want_back) < 1e-4 && back.x == wobbled.x;
    const bool back_ok = back.y > base.y_min && back.y < base.y_max && !back_shown.pinned() &&
                         view.paperWorld() == base;
    check(clamped && shown_ok && wobble_ok && relative_ok && back_ok,
          "a point dragged off the paper stops half a paper below, is pinned, holds still under "
          "a 2 px wobble, and grabbed there moves by the mouse's motion from where it lies "
          "back onto the paper");
  }
}

// B7.7: exact values and the time grid, through the real processor and editor.
void exact_values() {
  std::printf("-- exact values (B7.7)\n");
  namespace curve = bounce::core::curve;
  using bounce::plugin::HandleRef;
  BounceAudioProcessor proc;
  proc.setBallCount(12);
  auto ed = open_editor(proc);
  auto& view = ed->view();
  view.refreshParts();
  auto* points = view.linePoints();
  auto source = juce::Desktop::getInstance().getMainMouseSource();
  auto event = [&](juce::Point<float> p, int clicks, juce::ModifierKeys mods) {
    return juce::MouseEvent(source, p, mods, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, &view, &view,
                            juce::Time::getCurrentTime(), p, juce::Time::getCurrentTime(), clicks,
                            false);
  };
  auto double_click = [&](juce::Point<float> p, juce::ModifierKeys mods) {
    view.mouseDown(event(p, 1, mods));
    view.mouseUp(event(p, 1, mods));
    view.mouseDown(event(p, 2, mods));
    view.mouseUp(event(p, 2, mods));
    view.mouseDoubleClick(event(p, 2, mods));
    view.refreshParts();
  };
  auto screen = [&](curve::Vec2 w) {
    float x = 0.0f, y = 0.0f;
    view.worldToScreen(w.x, w.y, x, y);
    return juce::Point<float>(x, y);
  };
  auto bits = [](double a, double b) {
    return std::bit_cast<std::uint64_t>(a) == std::bit_cast<std::uint64_t>(b);
  };
  // Types into a field as a hand does (its text replaced), then Return or Escape; the
  // editor's Return and Escape arrive through the message loop.
  auto type = [&](int axis, const char* text) {
    auto* f = view.valuesField(axis);
    f->setText(juce::String::fromUTF8(text), juce::sendNotification);
  };
  auto press = [&](int key) {
    view.valuesField(0)->keyPressed(juce::KeyPress(key));
    juce::MessageManager::getInstance()->runDispatchLoopUntil(30);
    view.refreshParts();
  };
  auto seg = [&](int i) { return proc.getSetup().curve.segments[static_cast<std::size_t>(i)]; };

  // The keyboard alone: the line's points, Right to the joint, Enter, x, Tab, y, Enter.
  view.selectPoint(0);
  points->keyPressed(juce::KeyPress(juce::KeyPress::rightKey));
  points->keyPressed(juce::KeyPress(juce::KeyPress::returnKey));
  const bool opened = view.valuesOpen();
  const juce::String shown_x = view.valuesField(0)->getText();
  const juce::String shown_y = view.valuesField(1)->getText();
  // Tab goes from x to y inside the box (its focus order).
  auto* box = view.valuesField(0)->getParentComponent();
  auto order = box->createKeyboardFocusTraverser()->getAllComponents(box);
  const bool tab_order = order.size() == 2 && order[0] == view.valuesField(0) &&
                         order[1] == view.valuesField(1);
  type(0, "0.3");
  type(1, "\xe2\x88\x92" "3.25"); // −3.25
  press(juce::KeyPress::returnKey);
  const auto j0 = seg(0).control[2];
  const auto j1 = seg(1).control[0];
  std::printf("editor_check: keys: Right, Enter on point %d: box open %s (shows x %s, y %s; Tab "
              "x -> y: %s); typed 0.3, \xe2\x88\x92" "3.25, Enter: the joint at (%.17g, %.17g) in "
              "the processor, both pieces' copies bit for bit: %s; box closed: %s\n",
              view.selectedPoint(), opened ? "yes" : "no", shown_x.toRawUTF8(),
              shown_y.toRawUTF8(), tab_order ? "yes" : "no", j0.x, j0.y,
              bits(j0.x, j1.x) && bits(j0.y, j1.y) ? "yes" : "no",
              view.valuesOpen() ? "no" : "yes");
  check(opened && tab_order && bits(j0.x, 0.3) && bits(j0.y, -3.25) && bits(j1.x, 0.3) &&
            bits(j1.y, -3.25) && !view.valuesOpen(),
        "by keyboard, a joint's typed x and y land in the setup bit for bit");

  // Shift + Right walks onto the next piece's middle handle; only y typed.
  points->keyPressed(juce::KeyPress(juce::KeyPress::rightKey, juce::ModifierKeys::shiftModifier, 0));
  const int middle = view.selectedMiddle();
  const double mx = seg(1).control[1].x;
  points->keyPressed(juce::KeyPress(juce::KeyPress::returnKey));
  type(1, "0.7");
  press(juce::KeyPress::returnKey);
  std::printf("editor_check: Shift+Right -> middle handle of piece %d; y typed 0.7: (%.17g, "
              "%.17g), x untouched bit for bit: %s\n", middle, seg(1).control[1].x,
              seg(1).control[1].y, bits(seg(1).control[1].x, mx) ? "yes" : "no");
  check(middle == 1 && bits(seg(1).control[1].y, 0.7) && bits(seg(1).control[1].x, mx),
        "Shift + arrows reach a middle handle; a field left alone keeps its value");

  // A value the box shows rounded (1/3) is kept bit for bit when its field is left alone.
  points->keyPressed(juce::KeyPress(juce::KeyPress::returnKey));
  type(0, "0.333333333333333314829616256247");
  press(juce::KeyPress::returnKey);
  points->keyPressed(juce::KeyPress(juce::KeyPress::returnKey));
  const juce::String third = view.valuesField(0)->getText();
  press(juce::KeyPress::returnKey);
  std::printf("editor_check: x typed as 1/3 to 30 digits: shown again as %s, Enter: x is 1/3 "
              "bit for bit: %s\n", third.toRawUTF8(),
              bits(seg(1).control[1].x, 1.0 / 3.0) ? "yes" : "no");
  check(bits(seg(1).control[1].x, 1.0 / 3.0) && third == "0.3333",
        "a rounded value shown and left alone stays exact");

  // Not a number: the box stays, the paper says why, nothing changes; Escape leaves it.
  const auto before = proc.getSetup().curve;
  points->keyPressed(juce::KeyPress(juce::KeyPress::returnKey));
  type(1, "abc");
  press(juce::KeyPress::returnKey);
  const bool kept_open = view.valuesOpen();
  const juce::String said = view.statusText();
  press(juce::KeyPress::escapeKey);
  const auto after = proc.getSetup().curve;
  bool same = after.segments.size() == before.segments.size();
  for (std::size_t i = 0; same && i < after.segments.size(); ++i) {
    for (std::size_t c = 0; c < 3; ++c) {
      same = same && bits(after.segments[i].control[c].x, before.segments[i].control[c].x) &&
             bits(after.segments[i].control[c].y, before.segments[i].control[c].y);
    }
  }
  std::printf("editor_check: y \"abc\", Enter: box open %s, status \"%s\"; Escape: closed %s, the "
              "line unchanged %s\n", kept_open ? "yes" : "no", said.toRawUTF8(),
              view.valuesOpen() ? "no" : "yes", same ? "yes" : "no");
  check(kept_open && said.contains("not a number") && !view.valuesOpen() && same,
        "text that is not a number changes nothing and says why");

  // Past the room: on its edge, and said.
  points->keyPressed(juce::KeyPress(juce::KeyPress::returnKey));
  type(1, "100");
  press(juce::KeyPress::returnKey);
  const juce::String clamp_said = view.statusText();
  std::printf("editor_check: y 100 -> %.17g, status \"%s\"\n", seg(1).control[1].y,
              clamp_said.toRawUTF8());
  check(seg(1).control[1].y > 12.0 && seg(1).control[1].y < 13.0 &&
            clamp_said.contains("kept within"),
        "a value past the room lands on its edge and says so");

  // Alt + double-click on the ball line's left end; a plain double-click on a middle handle
  // opens nothing.
  const int pieces0 = static_cast<int>(proc.getSetup().curve.segments.size());
  double_click(screen(seg(0).control[1]), {});
  const bool plain_opened = view.valuesOpen();
  const auto p0 = proc.getSetup().line_p0;
  double_click(screen(p0), juce::ModifierKeys(juce::ModifierKeys::altModifier));
  const bool alt_opened = view.valuesOpen();
  type(0, "-2.5");
  type(1, "6.25");
  press(juce::KeyPress::returnKey);
  const auto q0 = proc.getSetup().line_p0;
  const auto b0 = proc.getSetup().balls.front().init;
  std::printf("editor_check: plain double-click on a middle handle: box %s, pieces %d -> %zu; "
              "Alt+double-click on the ball line's end: box %s; typed -2.5, 6.25: P0 (%.17g, "
              "%.17g), first ball at (%g, %g)\n", plain_opened ? "open" : "closed", pieces0,
              proc.getSetup().curve.segments.size(), alt_opened ? "open" : "closed", q0.x, q0.y,
              b0.x0, b0.y0);
  check(!plain_opened && alt_opened && bits(q0.x, -2.5) && bits(q0.y, 6.25) &&
            bits(b0.x0, -2.5) && bits(b0.y0, 6.25),
        "Alt + double-click opens a ball line end's values; its balls follow");

  // Into the host's state and back: every typed value as it was.
  juce::MemoryBlock state;
  proc.getStateInformation(state);
  BounceAudioProcessor proc2;
  proc2.setStateInformation(state.getData(), static_cast<int>(state.getSize()));
  const auto& r2 = proc2.getSetup();
  const bool round_trip = bits(r2.curve.segments[0].control[2].x, 0.3) &&
                          bits(r2.curve.segments[0].control[2].y, -3.25) &&
                          bits(r2.curve.segments[1].control[1].x, 1.0 / 3.0) &&
                          bits(r2.line_p0.x, -2.5) && bits(r2.line_p0.y, 6.25);
  std::printf("editor_check: the host's state and back: typed values bit for bit %s\n",
              round_trip ? "yes" : "no");
  check(round_trip, "typed values survive the host's state bit for bit");

  // While playing: no box.
  proc.play();
  const bool refused = !view.openValues(HandleRef{false, -1, 0, 0});
  const juce::String play_said = view.statusText();
  proc.pause();
  std::printf("editor_check: while playing: refused %s, status \"%s\"\n", refused ? "yes" : "no",
              play_said.toRawUTF8());
  check(refused && !view.valuesOpen(), "no values typed while playing");

  // The time grid: Steps in time (4), Tempo on, Fall 2; a step's joint dragged 2 px above its
  // height lands on it exactly ("2 hits a bar"); 12 px above, it does not.
  {
    BounceAudioProcessor tp;
    set_value(tp, bounce::plugin::param_id::kTempoLock, 1.0f);
    auto ted = open_editor(tp);
    auto& tv = ted->view();
    tv.refreshParts();
    tv.applyShape(bounce::plugin::LineShape::StepsInTime, 4);
    const auto s = tp.getSetup();
    std::vector<bounce::plugin::TimeStep> grid;
    bounce::plugin::time_grid(s, 0.0, grid);
    // Step 1 (2 hits per centre hit): its floor's first joint right of the centre's riser.
    int seg_i = -1;
    for (std::size_t i = 0; i < s.curve.segments.size(); ++i) {
      const auto& c = s.curve.segments[i].control;
      if (c[0].x > 0.0 && c[0].y == c[2].y && std::abs(c[0].y - grid[1].y) < 1e-9) {
        seg_i = static_cast<int>(i);
        break;
      }
    }
    auto drag_to = [&](float dy_px) {
      const auto w = tp.getSetup().curve.segments[static_cast<std::size_t>(seg_i)].control[2];
      const auto from = [&] {
        float x = 0.0f, y = 0.0f;
        tv.worldToScreen(w.x, w.y, x, y);
        return juce::Point<float>(x, y);
      }();
      const auto to = from + juce::Point<float>(0.0f, -dy_px);
      tv.mouseDown(juce::MouseEvent(source, from, {}, 0, 0, 0, 0, 0, &tv, &tv,
                                    juce::Time::getCurrentTime(), from,
                                    juce::Time::getCurrentTime(), 1, false));
      // Away first (no snap), then to the place.
      const auto away = from + juce::Point<float>(0.0f, -40.0f);
      tv.mouseDrag(juce::MouseEvent(source, away, {}, 0, 0, 0, 0, 0, &tv, &tv,
                                    juce::Time::getCurrentTime(), from,
                                    juce::Time::getCurrentTime(), 1, true));
      tv.mouseDrag(juce::MouseEvent(source, to, {}, 0, 0, 0, 0, 0, &tv, &tv,
                                    juce::Time::getCurrentTime(), from,
                                    juce::Time::getCurrentTime(), 1, true));
      const juce::String label = tv.timeSnapLabel();
      tv.mouseUp(juce::MouseEvent(source, to, {}, 0, 0, 0, 0, 0, &tv, &tv,
                                  juce::Time::getCurrentTime(), from,
                                  juce::Time::getCurrentTime(), 1, true));
      return label;
    };
    const juce::String near_label = seg_i >= 0 ? drag_to(2.0f) : juce::String();
    const double y_near = seg_i >= 0 ? tp.getSetup().curve.segments[static_cast<std::size_t>(seg_i)].control[2].y : 0.0;
    const juce::String far_label = seg_i >= 0 ? drag_to(12.0f) : juce::String();
    const double y_far = seg_i >= 0 ? tp.getSetup().curve.segments[static_cast<std::size_t>(seg_i)].control[2].y : 0.0;
    std::printf("editor_check: time grid (Steps in time 4, Tempo, Fall 2): step 1's joint dragged "
                "2 px above its height -> y %.17g (grid %.17g), \"%s\"; 12 px above -> y %.6f, "
                "\"%s\"\n", y_near, grid.size() > 1 ? grid[1].y : 0.0, near_label.toRawUTF8(),
                y_far, far_label.toRawUTF8());
    check(seg_i >= 0 && bits(y_near, grid[1].y) && near_label == "2 hits a bar" &&
              !bits(y_far, grid[1].y) && far_label.isEmpty(),
          "a dragged point snaps onto the time grid within 4 px and says what it gives");
  }
}

// B7.8 (D58): proportion helpers through the real view's drag: a joint held near ⅓ of the way
// between its neighbours lands there exactly and the paper says so; with ⌘ held (or pressed
// once it landed) it goes where the hand puts it; an exact snap nearer than the proportion
// wins, and where the two fall on one place both are said; a middle handle is centred on its
// piece; while dragging, the diagnostic text says how to place a point freely.
void proportions() {
  std::printf("-- proportions (B7.8)\n");
  namespace curve = bounce::core::curve;
  using bounce::plugin::line_point;
  BounceAudioProcessor proc;
  proc.setBallCount(12);
  auto ed = open_editor(proc);
  auto& view = ed->view();
  view.refreshParts();
  auto source = juce::Desktop::getInstance().getMainMouseSource();
  const auto ev = [&](juce::Point<float> p, juce::Point<float> down, juce::ModifierKeys mods) {
    return juce::MouseEvent(source, p, mods, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, &view, &view,
                            juce::Time::getCurrentTime(), down, juce::Time::getCurrentTime(), 1,
                            p != down);
  };
  const auto screen = [&](double x, double y) {
    float sx = 0.0f, sy = 0.0f;
    view.worldToScreen(x, y, sx, sy);
    return juce::Point<float>(sx, sy);
  };
  const auto world_x = [&](juce::Point<float> p) {
    // Where the view puts a point under the mouse at p (as dragTo reads it).
    float x0 = 0.0f, y0 = 0.0f, x1 = 0.0f, y1 = 0.0f;
    view.worldToScreen(0.0, 0.0, x0, y0);
    view.worldToScreen(1.0, 0.0, x1, y1);
    return static_cast<double>(p.x - x0) / static_cast<double>(x1 - x0);
  };
  const auto bits = [](double a, double b) {
    return std::bit_cast<std::uint64_t>(a) == std::bit_cast<std::uint64_t>(b);
  };
  struct Held {
    curve::Vec2 at{};      // where the handle lies once let go
    double mouse_x = 0.0;  // where the mouse was, in world units
    bounce::plugin::Proportions pr{};
    juce::StringArray says;
    juce::String status;
  };
  // The default line, at `octaves` (a setup's load sets the Range from it).
  const auto default_line = [&](int octaves) {
    auto s = BounceAudioProcessor().getSetup();
    s.pitch.range_octaves = octaves;
    proc.loadPreset(s);
    view.refreshParts();
  };
  // Grabs point i (or piece i's middle handle), moves it 40 px away, then holds it at world
  // (x, y) with `mods`; `cmd_after`: ⌘ then pressed and let go without moving (`cmd_state`:
  // what is read while it is down).
  const auto hold = [&](bool middle, int i, double x, double y, juce::ModifierKeys mods,
                        Held* cmd_state = nullptr) {
    const auto s = proc.getSetup();
    const auto w = middle ? s.curve.segments[static_cast<std::size_t>(i)].control[1]
                          : line_point(s.curve, i);
    const auto from = screen(w.x, w.y);
    const auto to = screen(x, y);
    view.mouseDown(ev(from, from, {}));
    view.mouseDrag(ev(from + juce::Point<float>(0.0f, -40.0f), from, {}));
    view.mouseDrag(ev(to, from, mods));
    view.refreshParts();
    Held h;
    h.mouse_x = world_x(to);
    h.pr = view.proportions();
    h.says = view.snapLabels();
    h.status = view.statusText();
    if (cmd_state != nullptr) {
      view.modifierKeysChanged(juce::ModifierKeys(juce::ModifierKeys::commandModifier));
      cmd_state->pr = view.proportions();
      cmd_state->says = view.snapLabels();
      view.modifierKeysChanged(juce::ModifierKeys());
      h.pr = view.proportions(); // snapped again once let go
    }
    view.mouseUp(ev(to, from, {}));
    const auto after = proc.getSetup();
    h.at = middle ? after.curve.segments[static_cast<std::size_t>(i)].control[1]
                  : line_point(after.curve, i);
    if (cmd_state != nullptr) {
      cmd_state->at = h.at;
    }
    return h;
  };

  for (bool left : {true, false}) {
    default_line(1);
    const auto setup = proc.getSetup();
    const auto end = left ? setup.line_p0 : setup.line_p1;
    const auto other = left ? setup.line_p1 : setup.line_p0;
    const auto from = screen(end.x, end.y);
    const auto near = screen(-other.x, end.y - 0.5) + juce::Point<float>(1.0f, 0.0f);
    const auto away = near + juce::Point<float>(20.0f, 0.0f);
    view.mouseDown(ev(from, from, {}));
    view.mouseDrag(ev(away, from, {}));
    check(view.snapLabels().isEmpty(), "an off-centre ball line has no ratio");
    view.mouseDrag(ev(near, from, {}));
    check(view.snapLabels().contains("1:1"), "either ball line end shows 1:1 at mirrored x");
    view.mouseUp(ev(near, from, {}));
    check(view.snapLabels().isEmpty(), "the ball line ratio clears on release");
  }

  // A: the default line's lowest point (between its ends) held 2.4 px from ⅓ of the way.
  default_line(1);
  const auto line0 = proc.getSetup().curve;
  const auto a = line_point(line0, 0);
  const auto b = line_point(line0, 2);
  const double third = a.x + (b.x - a.x) / 3.0;
  const auto snapped = hold(false, 1, third - 0.03, 1.0, {});
  const auto after = proc.getSetup().curve;
  const double left = std::abs(line_point(after, 1).x - line_point(after, 0).x);
  const double right = std::abs(line_point(after, 2).x - line_point(after, 1).x);
  std::printf("editor_check: proportions: the lowest point held 2.4 px from 1/3 -> x %.17g "
              "(1/3: %.17g), pieces %.6f : %.6f (ratio off %.3g), says \"%s\", status \"%s\"\n",
              snapped.at.x, third, left, right, std::abs(left / right - 0.5),
              snapped.says.joinIntoString(" | ").toRawUTF8(), snapped.status.toRawUTF8());
  check(bits(snapped.at.x, third) && std::abs(left / right - 0.5) <= 1e-12 &&
            snapped.says.contains("its pieces 1 : 2 wide") &&
            snapped.pr.x.kind == bounce::plugin::ProportionKind::Pieces,
        "a joint held near 1/3 lands there exactly and the paper says \"its pieces 1 : 2 wide\"");
  check(snapped.status.contains(juce::String::fromUTF8("hold \xe2\x8c\x98")),
        "while dragging, the diagnostic text says how to place it freely");

  // B: the same with ⌘ held: no snap; then ⌘ pressed after it landed, and let go.
  default_line(1);
  const auto free = hold(false, 1, third - 0.03, 1.0,
                         juce::ModifierKeys(juce::ModifierKeys::commandModifier));
  std::printf("editor_check: proportions: with cmd held -> x %.6f (the mouse %.6f), says %d "
              "words\n", free.at.x, free.mouse_x, free.says.size());
  check(!free.pr.x.found() && !free.pr.y.found() && free.says.isEmpty() &&
            std::abs(free.at.x - free.mouse_x) < 1e-4 && !bits(free.at.x, third),
        "with cmd held, the point goes where the hand puts it, nothing said");
  default_line(1);
  Held during{};
  const auto again = hold(false, 1, third - 0.03, 1.0, {}, &during);
  std::printf("editor_check: proportions: cmd pressed once landed -> %s, says %d words; let go "
              "-> %s; x on release %.17g\n", during.pr.x.found() ? "still snapped" : "free",
              during.says.size(), again.pr.x.found() ? "snapped again" : "free", again.at.x);
  check(!during.pr.x.found() && during.says.isEmpty() && again.pr.x.found() &&
            bits(again.at.x, third),
        "cmd pressed or let go without moving frees the point or snaps it again");

  // C: an exact snap nearer than the proportion wins. Neighbours at −6 and 1.6: ½ at −2.2, a
  // zone's edge at −2.25 (1 octave). Held at −2.24, the edge; at −2.21, ½.
  {
    auto s = BounceAudioProcessor().getSetup();
    s.pitch.range_octaves = 1;
    auto& segs = s.curve.segments;
    segs.back().control[2].x = 1.6;
    segs.back().control[1].x = 0.8;
    proc.loadPreset(s);
    view.refreshParts();
    const auto m = proc.getSetup().pitch;
    const double edge = -bounce::plugin::zone_lower_bound(m.field_half_width,
                                                          bounce::plugin::zone_count(m), 3);
    const auto l0 = line_point(proc.getSetup().curve, 0);
    const auto l2 = line_point(proc.getSetup().curve, 2);
    const double half = l0.x + 0.5 * (l2.x - l0.x);
    const auto near_edge = hold(false, 1, -2.24, 1.0, {});
    proc.loadPreset(s);
    view.refreshParts();
    const auto near_half = hold(false, 1, -2.21, 1.0, {});
    std::printf("editor_check: proportions: 1/2 at %.17g, an edge at %.17g; held at -2.24 -> "
                "%.17g (%s); at -2.21 -> %.17g (\"%s\")\n", half, edge, near_edge.at.x,
                near_edge.pr.x.found() ? "a proportion" : "the edge", near_half.at.x,
                near_half.says.joinIntoString(" | ").toRawUTF8());
    check(bits(near_edge.at.x, edge) && !near_edge.pr.x.found() && bits(near_half.at.x, half) &&
              near_half.says.contains("its pieces 1 : 1 wide"),
          "the nearer of an exact snap and a proportion wins");
  }

  // D: where they fall on one place (2 octaves: ⅓ of the default line is the edge at −2), the
  // point takes the edge and the proportion is said too.
  default_line(2);
  {
    const auto m = proc.getSetup().pitch;
    const int n = bounce::plugin::zone_count(m);
    const double edge = -bounce::plugin::zone_lower_bound(m.field_half_width, n, 5);
    const auto both = hold(false, 1, third - 0.03, 1.0, {});
    std::printf("editor_check: proportions: 2 octaves, the edge at %.17g, 1/3 at %.17g -> x "
                "%.17g, says \"%s\"\n", edge, third, both.at.x,
                both.says.joinIntoString(" | ").toRawUTF8());
    check(bits(both.at.x, edge) && std::abs(edge - third) <= 1e-9 &&
              both.says.contains("its pieces 1 : 2 wide"),
          "an exact snap and a proportion on one place: the exact place, both said");
  }

  // E: a middle handle held 3.2 px from its piece's middle.
  default_line(2);
  {
    const auto c = proc.getSetup().curve.segments[0].control;
    const double mid = 0.5 * (c[0].x + c[2].x);
    const auto centred = hold(true, 0, mid + 0.04, c[1].y + 1.1, {});
    std::printf("editor_check: proportions: piece 1's middle handle held 3.2 px off its middle "
                "%.6f -> x %.17g, says \"%s\"\n", mid, centred.at.x,
                centred.says.joinIntoString(" | ").toRawUTF8());
    check(bits(centred.at.x, mid) && centred.says.contains("centred on its piece"),
          "a middle handle lands centred on its piece, and says so");
  }
}

// Bug fix ("double-click removes a point only sometimes"): double-clicks on a joint
// as a hand makes them, sent through JUCE's own path (the editor in an invisible window, events
// into its peer with their times): JUCE counts the clicks itself (MouseInputSource: presses
// within the double-click time and 8 px, the second one held under 300 ms and moved under
// 4 px). Check 13 calls the view's handlers directly and never meets those rules. Each gesture
// starts from a fresh editor; every point but the removed one must stay, bit for bit.
// The window gestures' clock (real_double_clicks, deletable_rings): always forward, since JUCE
// compares a press with the last four it saw.
juce::int64 g_event_ms = 0;

void real_double_clicks() {
  std::printf("-- double-clicks through the window (bug fix)\n");
  namespace curve = bounce::core::curve;
  using bounce::plugin::line_point;
  using bounce::plugin::line_point_count;
  const int system_ms = bounce::plugin::system_double_click_ms();
  std::printf("editor_check: the system's double-click time %d ms, JUCE's %d ms\n", system_ms,
              juce::MouseEvent::getDoubleClickTimeout());

  struct Press {
    int gap_ms = 0;  // from the previous release to this press
    int hold_ms = 0; // from press to release
    std::vector<juce::Point<float>> wobble; // the mouse's places while held, from the press
  };
  struct Outcome {
    bool shown = false; // the window came on screen and the gesture was sent
    int pieces_before = 0, pieces_after = 0;
    bool others_kept = false;  // every point but the removed one, bit for bit
    bool all_kept = false;     // the whole line, bit for bit
    curve::Vec2 joint_before{}, joint_after{}; // joint `p` (after: when still there)
  };
  const auto bits = [](curve::Vec2 a, curve::Vec2 b) {
    return std::bit_cast<std::uint64_t>(a.x) == std::bit_cast<std::uint64_t>(b.x) &&
           std::bit_cast<std::uint64_t>(a.y) == std::bit_cast<std::uint64_t>(b.y);
  };
  // The events' times: always forward (JUCE compares a press with the ones before it).
  if (g_event_ms == 0) {
    g_event_ms = juce::Time::currentTimeMillis();
  }
  juce::int64& t = g_event_ms;
  // `extra`: the default line with a joint added in the middle of its left piece (3 pieces).
  const auto run = [&](bool extra, int p, const std::vector<Press>& presses, const char* what) {
    BounceAudioProcessor proc;
    proc.setBallCount(12);
    auto ed = open_editor(proc);
    auto& view = ed->view();
    view.refreshParts();
    if (extra) {
      view.selectPoint(0);
      view.linePoints()->keyPressed(juce::KeyPress('+', juce::ModifierKeys(), '+'));
    }
    // A window nobody sees, on top for a moment (JUCE asks macOS which window lies under a
    // point, and a window deaf to the mouse is never the one). The real mouse moved over it
    // meanwhile would mix its own events in: leave the mouse still while this runs.
    ed->setAlpha(0.0f);
    ed->addToDesktop(juce::ComponentPeer::windowIsTemporary);
    ed->setAlwaysOnTop(true);
    ed->setVisible(true);
    auto* peer = ed->getPeer();
    const auto line0 = proc.getSetup().curve;
    const auto joint = line_point(line0, p);
    float jx = 0.0f, jy = 0.0f;
    view.worldToScreen(joint.x, joint.y, jx, jy);
    const juce::Point<float> at(std::round(jx) + 0.5f, std::round(jy) - 0.5f); // a pixel's centre
    t += 5000; // far from the last gesture's presses (JUCE keeps the last four)
    // JUCE asks macOS which window lies under the point: wait until ours is on screen.
    for (int k = 0; k < 200 && !peer->contains(ed->getLocalPoint(&view, at).toInt(), false); ++k) {
      juce::MessageManager::getInstance()->runDispatchLoopUntil(10);
    }
    if (!peer->contains(ed->getLocalPoint(&view, at).toInt(), false)) {
      ed->removeFromDesktop();
      std::printf("editor_check: %s: the window is not on screen\n", what);
      return Outcome{}; // no screen to show it on (locked, headless)
    }
    const auto send = [&](juce::Point<float> v, bool down) {
      peer->handleMouseEvent(juce::MouseInputSource::InputSourceType::mouse,
                             ed->getLocalPoint(&view, v),
                             down ? juce::ModifierKeys(juce::ModifierKeys::leftButtonModifier)
                                  : juce::ModifierKeys(),
                             juce::MouseInputSource::defaultPressure,
                             juce::MouseInputSource::defaultOrientation, t);
    };
    send(at, false); // the mouse arrives
    for (const auto& pr : presses) {
      t += pr.gap_ms;
      send(at, true);
      auto last = at;
      const auto n = static_cast<int>(pr.wobble.size());
      for (int k = 0; k < n; ++k) {
        last = at + pr.wobble[static_cast<std::size_t>(k)];
        send(last, true);
        t += pr.hold_ms / (n + 1);
      }
      t += pr.hold_ms - n * (pr.hold_ms / (n + 1));
      send(last, false);
    }
    view.refreshParts();
    const auto line1 = proc.getSetup().curve;
    Outcome o;
    o.shown = true;
    o.joint_before = joint;
    o.pieces_before = static_cast<int>(line0.segments.size());
    o.pieces_after = static_cast<int>(line1.segments.size());
    o.all_kept = o.pieces_after == o.pieces_before;
    for (int i = 0; o.all_kept && i < o.pieces_before; ++i) {
      for (std::size_t c = 0; c < 3; ++c) {
        o.all_kept = o.all_kept && bits(line0.segments[static_cast<std::size_t>(i)].control[c],
                                        line1.segments[static_cast<std::size_t>(i)].control[c]);
      }
    }
    if (o.pieces_after == o.pieces_before - 1) {
      o.others_kept = true;
      for (int i = 0; i < line_point_count(line0); ++i) {
        if (i != p) {
          o.others_kept = o.others_kept && bits(line_point(line0, i), line_point(line1, i < p ? i : i - 1));
        }
      }
      // Every middle handle but the merged piece's, too.
      for (int i = 0; i < o.pieces_before; ++i) {
        if (i != p - 1 && i != p) {
          o.others_kept = o.others_kept &&
                          bits(line0.segments[static_cast<std::size_t>(i)].control[1],
                               line1.segments[static_cast<std::size_t>(i < p ? i : i - 1)].control[1]);
        }
      }
    } else if (p < line_point_count(line1)) {
      o.joint_after = line_point(line1, p);
    }
    const double moved = o.pieces_after == o.pieces_before
                             ? std::hypot(o.joint_after.x - joint.x, o.joint_after.y - joint.y)
                             : 0.0;
    std::printf("editor_check: %s: pieces %d -> %d, %s\n", what, o.pieces_before, o.pieces_after,
                o.pieces_after < o.pieces_before
                    ? (o.others_kept ? "every other point and middle handle kept bit for bit"
                                     : "OTHER POINTS MOVED")
                    : (o.all_kept ? "the line kept bit for bit"
                                  : ("the line changed (the joint moved " +
                                     juce::String(moved, 4) + " world units)").toRawUTF8()));
    ed->removeFromDesktop();
    return o;
  };

  const std::vector<juce::Point<float>> still{};
  const std::vector<juce::Point<float>> wobble1{{1, 0}, {1, 1}, {2, 1}};
  const std::vector<juce::Point<float>> wobble2{{-1, 1}, {-2, 2}, {-3, 2}, {-2, 1}};
  // A quick double-click, still (as check 13 sends it).
  auto o = run(false, 1, {{0, 70, still}, {130, 70, still}},
               "default line's centre joint, quick and still");
  if (!o.shown) {
    std::printf("editor_check: skip the window never came on screen (screen locked?): these "
                "gestures were not sent\n");
    return;
  }
  check(o.pieces_after == 1 && o.others_kept, "a quick, still double-click on a joint removes it");
  // The hand wobbles 1–3 px while pressing (JUCE sends drags; under 4 px it is still a click).
  o = run(false, 1, {{0, 90, wobble1}, {150, 90, wobble2}},
          "default line's centre joint, 1-3 px wobble");
  check(o.pieces_after == 1 && o.others_kept,
        "a double-click that wobbles 1-3 px removes the joint; the rest stays bit for bit");
  o = run(true, 1, {{0, 90, wobble2}, {150, 90, wobble1}}, "added joint, 1-3 px wobble");
  check(o.pieces_after == 2 && o.others_kept,
        "the same on an added joint: removed, every other point and middle handle kept");
  // Slower, still within the system's double-click time (macOS: 500 ms by default), press to
  // press as JUCE measures it (a press held 90 ms).
  const int slow = std::max(100, system_ms - 60);
  const auto slow_text = "added joint, presses " + juce::String(slow) + " ms apart, wobbling";
  o = run(true, 1, {{0, 90, wobble1}, {slow - 90, 90, wobble2}}, slow_text.toRawUTF8());
  check(o.pieces_after == 2 && o.others_kept,
        "a double-click as slow as the system allows removes the joint");
  // Two clicks further apart than the system's time: two clicks, nothing moves.
  const int apart = system_ms + 80;
  const auto apart_text = "added joint, two clicks " + juce::String(apart) + " ms apart, wobbling";
  o = run(true, 1, {{0, 90, wobble1}, {apart - 90, 90, wobble2}}, apart_text.toRawUTF8());
  check(o.pieces_after == 3 && o.all_kept, "two separate clicks that wobble move nothing");
  // One click that wobbles 3 px: chosen, not moved.
  o = run(true, 1, {{0, 120, {{1, 1}, {3, 0}}}}, "added joint, one click wobbling 3 px");
  check(o.pieces_after == 3 && o.all_kept, "a click that wobbles under 4 px moves nothing");
  // A drag still drags.
  o = run(true, 1, {{0, 300, {{2, 0}, {6, 0}, {12, 0}, {20, 0}}}}, "added joint, dragged 20 px");
  check(o.pieces_after == 3 && !o.all_kept && o.joint_after.x > o.joint_before.x,
        "a drag of 20 px still moves the joint");
}

// ---- B7.12 (D59): every ring deletable: points and handles drawn apart ------------------

// The editor in a window nobody sees, on top for a moment (as real_double_clicks()), and real
// presses and keys sent into its peer, so JUCE counts the clicks and routes the keys itself.
class TopWindow {
public:
  explicit TopWindow(BounceAudioProcessorEditor& ed) : ed_(ed), view_(ed.view()) {
    if (g_event_ms == 0) {
      g_event_ms = juce::Time::currentTimeMillis();
    }
    ed_.setAlpha(0.0f);
    ed_.addToDesktop(juce::ComponentPeer::windowIsTemporary);
    ed_.setAlwaysOnTop(true);
    ed_.setVisible(true);
    peer_ = ed_.getPeer();
    on_screen_ = shows(view_.getLocalBounds().getCentre().toFloat());
  }
  ~TopWindow() { ed_.removeFromDesktop(); }
  // False when the window never came on screen (a locked screen): nothing sent reaches it.
  bool onScreen() const { return on_screen_; }

  // The view's pixel (a pixel's centre, as real_double_clicks() aims) where a world point lies.
  juce::Point<float> at(bounce::core::curve::Vec2 w) const {
    float x = 0.0f, y = 0.0f;
    view_.worldToScreen(w.x, w.y, x, y);
    return {std::round(x) + 0.5f, std::round(y) - 0.5f};
  }
  // Whether the window is on screen under that pixel (waits up to 2 s for it).
  bool shows(juce::Point<float> v) {
    for (int k = 0; k < 200 && !peer_->contains(local(v), false); ++k) {
      juce::MessageManager::getInstance()->runDispatchLoopUntil(10);
    }
    return peer_->contains(local(v), false);
  }
  // n presses at v (70 ms each, 130 ms apart: a quick double-click for n = 2).
  void clicks(juce::Point<float> v, int n, juce::ModifierKeys mods = {}) {
    g_event_ms += 5000;
    send(v, false, mods);
    for (int i = 0; i < n; ++i) {
      g_event_ms += i == 0 ? 0 : 130;
      send(v, true, mods);
      g_event_ms += 70;
      send(v, false, mods);
    }
    view_.refreshParts();
  }
  // A press at `from`, moved to `to` in four steps, let go there.
  void drag(juce::Point<float> from, juce::Point<float> to) {
    g_event_ms += 5000;
    send(from, false, {});
    send(from, true, {});
    for (const float k : {0.1f, 0.3f, 0.6f, 1.0f}) {
      g_event_ms += 40;
      send(from + (to - from) * k, true, {});
    }
    g_event_ms += 40;
    send(to, false, {});
    view_.refreshParts();
  }
  bool key(const juce::KeyPress& k) {
    const bool used = peer_->handleKeyPress(k);
    view_.refreshParts();
    return used;
  }

private:
  juce::Point<int> local(juce::Point<float> v) const { return ed_.getLocalPoint(&view_, v).toInt(); }
  void send(juce::Point<float> v, bool down, juce::ModifierKeys mods) {
    // JUCE reads the keys held (Alt, ⌘) from its own record of them, not from the event.
    juce::ModifierKeys::currentModifiers = mods;
    peer_->handleMouseEvent(juce::MouseInputSource::InputSourceType::mouse,
                            ed_.getLocalPoint(&view_, v),
                            down ? mods.withFlags(juce::ModifierKeys::leftButtonModifier) : mods,
                            juce::MouseInputSource::defaultPressure,
                            juce::MouseInputSource::defaultOrientation, g_event_ms);
    juce::ModifierKeys::currentModifiers = juce::ModifierKeys();
  }

  BounceAudioProcessorEditor& ed_;
  BounceView& view_;
  juce::ComponentPeer* peer_ = nullptr;
  bool on_screen_ = false;
};

void deletable_rings() {
  std::printf("-- every ring deletable, points and handles drawn apart (B7.12)\n");
  namespace curve = bounce::core::curve;
  using bounce::plugin::chord_middle;
  using bounce::plugin::LineShape;
  using bounce::plugin::piece_straight;
  const auto bits = [](curve::Vec2 a, curve::Vec2 b) {
    return std::bit_cast<std::uint64_t>(a.x) == std::bit_cast<std::uint64_t>(b.x) &&
           std::bit_cast<std::uint64_t>(a.y) == std::bit_cast<std::uint64_t>(b.y);
  };
  // Every control of `b` as in `a`, bit for bit, but piece `except`'s handle (−1: none).
  const auto kept = [&](const curve::CompiledPiecewiseBezier& a,
                        const curve::CompiledPiecewiseBezier& b, int except) {
    if (a.segments.size() != b.segments.size()) {
      return false;
    }
    for (std::size_t i = 0; i < a.segments.size(); ++i) {
      for (std::size_t c = 0; c < 3; ++c) {
        if ((static_cast<int>(i) != except || c != 1) &&
            !bits(a.segments[i].control[c], b.segments[i].control[c])) {
          return false;
        }
      }
    }
    return true;
  };
  const auto shown_count = [](BounceView& view, const curve::CompiledPiecewiseBezier& line) {
    int n = 0;
    for (int i = 0; i < static_cast<int>(line.segments.size()); ++i) {
      n += view.middleShown(i) ? 1 : 0;
    }
    return n;
  };
  // The default line with a point added in the middle of its left piece: three bent pieces.
  const auto split_default = [](BounceAudioProcessor& proc) {
    proc.setBallCount(12);
    auto ed = open_editor(proc);
    ed->view().refreshParts();
    ed->view().selectPoint(0);
    ed->view().linePoints()->keyPressed(juce::KeyPress('+', juce::ModifierKeys(), '+'));
    ed->view().selectPoint(-1);
    return ed;
  };

  // 1. Each handle the paper shows, double-clicked: its piece straight, the rest bit for bit.
  int handles = 0, straightened = 0;
  bool all_kept = true, all_exact = true, said = true;
  for (int k = 0; k < 3; ++k) {
    BounceAudioProcessor proc;
    auto ed = split_default(proc);
    auto& view = ed->view();
    TopWindow win(*ed);
    const auto line0 = proc.getSetup().curve;
    if (line0.segments.size() != 3 || !view.middleShown(k)) {
      all_kept = false;
      continue;
    }
    ++handles;
    const auto v = win.at(line0.segments[static_cast<std::size_t>(k)].control[1]);
    if (!win.shows(v)) {
      std::printf("editor_check: skip the window never came on screen (screen locked?): B7.12's "
                  "gestures were not sent\n");
      return;
    }
    win.clicks(v, 2);
    const auto line1 = proc.getSetup().curve;
    const auto& seg = line1.segments[static_cast<std::size_t>(k)];
    const bool exact = bits(seg.control[1], chord_middle(seg.control[0], seg.control[2]));
    straightened += exact && piece_straight(seg) ? 1 : 0;
    all_exact = all_exact && exact;
    all_kept = all_kept && kept(line0, line1, k);
    said = said && view.statusText().contains("straightened");
    std::printf("editor_check: handle of piece %d double-clicked: (%.6g, %.6g) -> (%.6g, %.6g), "
                "the chord's middle bit for bit: %s, shown now: %s, status \"%s\"\n", k + 1,
                line0.segments[static_cast<std::size_t>(k)].control[1].x,
                line0.segments[static_cast<std::size_t>(k)].control[1].y, seg.control[1].x,
                seg.control[1].y, exact ? "yes" : "no", view.middleShown(k) ? "yes" : "no",
                view.statusText().toRawUTF8());
    if (k == 0) {
      // 2. The straight piece's middle, double-clicked: a point added there (B7.4).
      win.clicks(win.at(seg.control[1]), 2);
      const auto line2 = proc.getSetup().curve;
      std::printf("editor_check: the straight piece's middle double-clicked: pieces %zu -> %zu\n",
                  line1.segments.size(), line2.segments.size());
      check(line2.segments.size() == 4 && piece_straight(line2.segments[0]) &&
                piece_straight(line2.segments[1]),
            "a double-click on a straight piece's middle adds a point there (two straight halves)");
      // The user: "i click on the curve, a new point appears, then i move it and 2 anchors
      // appear at its side". The new point dragged 30 px: its two pieces stay straight.
      const auto joint = bounce::plugin::line_point(line2, 1);
      win.drag(win.at(joint), win.at(joint) + juce::Point<float>(12.0f, -30.0f));
      const auto line3 = proc.getSetup().curve;
      const auto moved = bounce::plugin::line_point(line3, 1);
      std::printf("editor_check: its new point dragged 30 px: (%.6g, %.6g) -> (%.6g, %.6g); "
                  "pieces 1, 2 straight: %s, %s; handles shown %d\n", joint.x, joint.y,
                  moved.x, moved.y, piece_straight(line3.segments[0]) ? "yes" : "no",
                  piece_straight(line3.segments[1]) ? "yes" : "no", shown_count(view, line3));
      check(!bits(moved, joint) && piece_straight(line3.segments[0]) &&
                piece_straight(line3.segments[1]) && !view.middleShown(0) &&
                !view.middleShown(1) && kept(line2, line3, -1) == false &&
                bits(line3.segments[2].control[1], line2.segments[2].control[1]) &&
                bits(line3.segments[3].control[1], line2.segments[3].control[1]),
            "that point dragged: its two pieces stay straight (no handle appears), bent "
            "pieces keep their handles");
    }
  }
  check(handles == 3 && straightened == 3 && all_exact,
        "each of a split line's 3 handles, double-clicked through the window: its piece straight, "
        "the handle on the chord's middle bit for bit, no handle shown there");
  check(all_kept, "every other control of the line kept bit for bit");
  check(said, "the diagnostic text says the piece was straightened");

  // 3. A click on a handle, then Delete: the diagnostic text and the screen reader say a handle.
  {
    BounceAudioProcessor proc;
    auto ed = split_default(proc);
    auto& view = ed->view();
    TopWindow win(*ed);
    const auto line0 = proc.getSetup().curve;
    win.clicks(win.at(bounce::plugin::line_point(line0, 1)), 1);
    const auto status_point = view.statusText();
    const auto reader_point = view.linePoints()->getHelpText();
    win.clicks(win.at(line0.segments[1].control[1]), 1);
    const auto status_handle = view.statusText();
    const auto reader_handle = view.linePoints()->getHelpText();
    const bool chosen = view.selectedMiddle() == 1;
    win.key(juce::KeyPress(juce::KeyPress::deleteKey));
    const auto line1 = proc.getSetup().curve;
    std::printf("editor_check: a click on piece 2's handle: chosen %s; status \"%s\"; screen "
                "reader \"%s\"\n", chosen ? "yes" : "no", status_handle.toRawUTF8(),
                reader_handle.toRawUTF8());
    std::printf("editor_check: before it, a click on point 2: status \"%s\"; screen reader \"%s\"\n",
                status_point.toRawUTF8(), reader_point.toRawUTF8());
    check(chosen && piece_straight(line1.segments[1]) && kept(line0, line1, 1),
          "a click on a handle, then Delete: its piece straight, the rest bit for bit");
    check(status_handle.startsWith("a handle") && reader_handle.contains("handle bending piece 2"),
          "a handle chosen: the diagnostic text and the screen reader say it is a handle");
    check(status_point.startsWith("a point on the line") &&
              reader_point.contains("on the line: a joint"),
          "a point chosen: the diagnostic text and the screen reader say it is a point");
  }

  // 4. The keyboard on "The line's points": Shift + Right to a handle, Delete, Delete again.
  {
    BounceAudioProcessor proc;
    auto ed = split_default(proc);
    auto& view = ed->view();
    TopWindow win(*ed);
    view.selectPoint(0);
    view.linePoints()->grabKeyboardFocus();
    const auto line0 = proc.getSetup().curve;
    win.key(juce::KeyPress(juce::KeyPress::rightKey, juce::ModifierKeys::shiftModifier, 0));
    const bool on_handle = view.selectedMiddle() == 0;
    win.key(juce::KeyPress(juce::KeyPress::deleteKey));
    const auto line1 = proc.getSetup().curve;
    const auto reader = view.linePoints()->getHelpText();
    win.key(juce::KeyPress(juce::KeyPress::deleteKey));
    const auto line2 = proc.getSetup().curve;
    const auto again = view.statusText();
    std::printf("editor_check: keyboard: Shift+Right -> handle of piece 1: %s; Delete: straight "
                "%s; screen reader \"%s\"; Delete again: status \"%s\"\n",
                on_handle ? "yes" : "no", piece_straight(line1.segments[0]) ? "yes" : "no",
                reader.toRawUTF8(), again.toRawUTF8());
    check(on_handle && piece_straight(line1.segments[0]) && kept(line0, line1, 0) &&
              reader.contains("straight: no handle"),
          "by keyboard, Delete on a handle straightens its piece; the screen reader says straight");
    check(kept(line1, line2, -1) && again.contains("straight already"),
          "Delete on a straight piece changes nothing and says why");
  }

  // 5. Steps: straight pieces show no handle; a drag from a middle bends a flat and an upright
  // piece; the handle deleted gives the shape back bit for bit. Saved and restored.
  {
    BounceAudioProcessor proc;
    proc.setBallCount(12);
    auto ed = open_editor(proc);
    auto& view = ed->view();
    view.refreshParts();
    view.applyShape(LineShape::Steps, 4);
    const auto shape = proc.getSetup().curve;
    const int none_shown = shown_count(view, shape);
    TopWindow win(*ed);
    // The first flat and the first upright piece at least 60 px long.
    int flat = -1, upright = -1;
    for (int i = 0; i < static_cast<int>(shape.segments.size()); ++i) {
      const auto& sg = shape.segments[static_cast<std::size_t>(i)];
      const float len = win.at(sg.control[0]).getDistanceFrom(win.at(sg.control[2]));
      if (len < 60.0f) {
        continue;
      }
      if (flat < 0 && bits({0.0, sg.control[0].y}, {0.0, sg.control[2].y})) {
        flat = i;
      }
      if (upright < 0 && bits({sg.control[0].x, 0.0}, {sg.control[2].x, 0.0})) {
        upright = i;
      }
    }
    bool bent = true, back = true, shown_bent = true;
    for (const int k : {flat, upright}) {
      if (k < 0) {
        bent = false;
        continue;
      }
      const auto before = proc.getSetup().curve;
      const auto mid = win.at(before.segments[static_cast<std::size_t>(k)].control[1]);
      const juce::Point<float> by = k == flat ? juce::Point<float>(0.0f, -24.0f)
                                              : juce::Point<float>(24.0f, 0.0f);
      win.drag(mid, mid + by);
      const auto after = proc.getSetup().curve;
      const auto& sg = after.segments[static_cast<std::size_t>(k)];
      const bool this_bent = !piece_straight(sg) && kept(before, after, k);
      bent = bent && this_bent;
      shown_bent = shown_bent && view.middleShown(k);
      std::printf("editor_check: steps: %s piece %d dragged from its middle 24 px: handle "
                  "(%.6g, %.6g) -> (%.6g, %.6g), bent %s, handle shown %s\n",
                  k == flat ? "flat" : "upright", k + 1,
                  before.segments[static_cast<std::size_t>(k)].control[1].x,
                  before.segments[static_cast<std::size_t>(k)].control[1].y, sg.control[1].x,
                  sg.control[1].y, this_bent ? "yes" : "no", view.middleShown(k) ? "yes" : "no");
      win.clicks(win.at(sg.control[1]), 2);
      back = back && kept(shape, proc.getSetup().curve, -1);
    }
    std::printf("editor_check: steps: %zu pieces, handles shown %d; flat piece %d, upright piece "
                "%d; each bent then its handle double-clicked: the shape back bit for bit: %s\n",
                shape.segments.size(), none_shown, flat + 1, upright + 1, back ? "yes" : "no");
    check(none_shown == 0, "a shape of straight pieces (4 steps) shows no handle");
    check(bent && shown_bent && flat >= 0 && upright >= 0,
          "a drag from a straight piece's middle bends it again (flat and upright), its handle shown");
    check(back, "its handle double-clicked: flat and upright again exactly, the shape bit for bit");
    // A straightened, bent and straightened line, through the host's state.
    win.drag(win.at(shape.segments[static_cast<std::size_t>(flat)].control[1]),
             win.at(shape.segments[static_cast<std::size_t>(flat)].control[1]) +
                 juce::Point<float>(10.0f, -30.0f));
    const auto saved = proc.getSetup().curve;
    juce::MemoryBlock state;
    proc.getStateInformation(state);
    BounceAudioProcessor other;
    other.setStateInformation(state.getData(), static_cast<int>(state.getSize()));
    check(kept(saved, other.getSetup().curve, -1),
          "the edited line saved in the host's state and restored bit for bit");
  }

  // 6. B7.7 on the handles shown: Alt + double-click opens a handle's values.
  {
    BounceAudioProcessor proc;
    auto ed = split_default(proc);
    auto& view = ed->view();
    TopWindow win(*ed);
    const auto line0 = proc.getSetup().curve;
    win.clicks(win.at(line0.segments[2].control[1]), 2,
               juce::ModifierKeys(juce::ModifierKeys::altModifier));
    const bool open = view.valuesOpen() && view.selectedMiddle() == 2;
    std::printf("editor_check: Alt + double-click on piece 3's handle: values open %s, chosen "
                "middle %d, point %d\n", view.valuesOpen() ? "yes" : "no", view.selectedMiddle(),
                view.selectedPoint());
    view.closeValues(false);
    check(open && kept(line0, proc.getSetup().curve, -1),
          "Alt + double-click on a handle opens its x and y (B7.7), the line unchanged");
  }
}

// Every ball's throw can be grabbed: at rest, its anchor (a small ring on a stem) is pulled to
// draw the arrow out, on the ball line as off it.
void throw_anchors() {
  std::printf("-- every ball's throw pulled out by its anchor\n");
  using Point = juce::Point<float>;
  using bounce::plugin::single_count;
  const auto bits = [](double a, double b) {
    return std::bit_cast<std::uint64_t>(a) == std::bit_cast<std::uint64_t>(b);
  };
  BounceAudioProcessor proc;
  proc.setBallCount(5);
  auto ed = open_editor(proc);
  auto& view = ed->view();
  view.refreshParts();
  const Mouse mouse{view};
  const auto drag = [&](Point from, std::initializer_list<Point> to) {
    Point last = from;
    view.mouseMove(mouse.at(from, from));
    view.mouseDown(mouse.at(from, from));
    for (const auto& p : to) {
      view.mouseDrag(mouse.at(p, from));
      last = p;
    }
    view.mouseUp(mouse.at(last, from));
    view.refreshParts();
  };
  const auto same_balls = [&](const bounce::plugin::LiveSetup& a,
                              const bounce::plugin::LiveSetup& b) {
    bool same = a.line_count == b.line_count && a.balls.size() == b.balls.size();
    for (std::size_t i = 0; same && i < a.balls.size(); ++i) {
      const auto& x = a.balls[i];
      const auto& y = b.balls[i];
      same = x.single == y.single && bits(x.init.x0, y.init.x0) && bits(x.init.y0, y.init.y0) &&
             bits(x.init.vx, y.init.vx) && bits(x.init.vy, y.init.vy) &&
             bits(x.motion.line_t, y.motion.line_t);
    }
    return same;
  };

  // 1. The five of the ball line each show one, clear of the ball; a click changes nothing.
  const auto s0 = proc.getSetup();
  bool all = true;
  for (int i = 0; i < 5; ++i) {
    all = all && view.throwAnchorShown(i) &&
          view.throwHead(i).getDistanceFrom(view.ballCentre(i)) > 20.0f;
  }
  check(s0.line_count == 5 && all, "every ball of the ball line shows an anchor");
  view.mouseMove(mouse.at(view.throwHead(1), view.throwHead(1)));
  check(view.hoverBall() == 1 && view.hoverThrow() && view.statusText().contains("pull this ring"),
        "the mouse on an anchor: lit, and the status line says to pull it");
  drag(view.throwHead(1), {});
  check(same_balls(s0, proc.getSetup()) && view.selectedBall() == 1,
        "a click on an anchor only chooses the ball");

  // 2. Pulled and brought back onto the ball: at rest, the line bit for bit as it was.
  {
    const auto c = view.ballCentre(1);
    drag(view.throwHead(1), {c + Point(50.0f, -50.0f), c + Point(2.0f, -3.0f)});
    check(same_balls(s0, proc.getSetup()) && view.selectedBall() == 1,
          "an anchor pulled and let go back on the ball: the ball line as it was");
  }

  // 3. Pulled out: thrown from where it is, single; the arrow's head under the hand.
  const auto aim = view.ballCentre(1) + Point(84.0f, -30.0f);
  drag(view.throwHead(1), {aim});
  const auto s1 = proc.getSetup();
  const int b = static_cast<int>(s1.balls.size()) - 1;
  const auto thrown = s1.balls.back();
  bool stayed = s1.balls.size() == 5 && s1.line_count == 4;
  for (int i : {0, 2, 3, 4}) {
    const auto& was = s0.balls[static_cast<std::size_t>(i)].init;
    const auto& now = s1.balls[static_cast<std::size_t>(i < 1 ? i : i - 1)].init;
    stayed = stayed && bits(was.x0, now.x0) && bits(was.y0, now.y0);
  }
  std::printf("editor_check: line ball 2's anchor pulled: vx %.4g, vy %.4g at (%.4g, %.4g), "
              "single %d, the head %.2f px from the hand; status \"%s\"\n", thrown.init.vx,
              thrown.init.vy, thrown.init.x0, thrown.init.y0, thrown.single ? 1 : 0,
              view.throwHead(b).getDistanceFrom(aim), view.statusText().toRawUTF8());
  check(thrown.single && thrown.init.vx > 0.0 && thrown.init.vy > 0.0 &&
            bits(thrown.init.x0, s0.balls[1].init.x0) && bits(thrown.init.y0, s0.balls[1].init.y0) &&
            view.throwHead(b).getDistanceFrom(aim) < 1.5f,
        "a line ball's anchor pulled throws it from where it is, the head under the hand");
  check(stayed && proc.ballCount() == 5, "the line's others stay, Balls the same");
  check(view.selectedBall() == b && view.selectedThrow() && view.pathShown().has_value(),
        "its throw is chosen, and its path shown");

  // 4. A single ball at rest: the same.
  check(view.throwBall(b, 0.0, 0.0) && view.throwAnchorShown(b), "at rest again: its anchor back");
  drag(view.throwHead(b), {view.ballCentre(b) + Point(-60.0f, -30.0f)});
  check(proc.getSetup().balls[static_cast<std::size_t>(b)].init.vx < 0.0 &&
            single_count(proc.getSetup()) == 1,
        "a single ball's anchor pulled throws it");

  // 4b. Thrown up past the paper: the head stays on its edge; grabbed there, the throw goes on
  //     from what it was (it does not drop to the arrow drawn).
  float left = 0.0f, top = 0.0f;
  view.worldToScreen(0.0, 8.0, left, top);
  drag(view.throwHead(b), {view.ballCentre(b) + Point(60.0f, -150.0f)});
  const auto up = proc.getSetup().balls[static_cast<std::size_t>(b)].init;
  const auto edge = view.throwHead(b);
  drag(edge, {edge + Point(20.0f, 0.0f)});
  const auto on = proc.getSetup().balls[static_cast<std::size_t>(b)].init;
  std::printf("editor_check: thrown past the paper: vy %.4g, the head at y %.1f (the paper's top "
              "%.1f); grabbed there and moved 20 px across: vx %.4g -> %.4g, vy %.4g\n", up.vy,
              edge.y, top, up.vx, on.vx, on.vy);
  check(up.vy > 8.0 && edge.y > top && edge.getDistanceFrom(view.ballCentre(b)) > 20.0f,
        "a throw past the paper keeps its head on the paper's edge");
  check(on.vx > up.vx && std::abs(on.vy - up.vy) < 0.5,
        "grabbed there, it moves from where it really lies");

  // 5. A ball at the paper's top: its anchor is on the paper all the same, and pulls.
  check(view.takeBallOff(0, 1.0, 7.9), "a ball placed at the paper's top");
  const int high = view.selectedBall();
  const auto at_top = view.throwHead(high);
  std::printf("editor_check: at the top: ball y %.1f, anchor y %.1f, the paper's top %.1f\n",
              view.ballCentre(high).y, at_top.y, top);
  check(at_top.y > top + 4.0f, "a ball at the paper's top has its anchor on the paper");
  drag(at_top, {at_top + Point(40.0f, 30.0f)});
  check(proc.getSetup().balls[static_cast<std::size_t>(high)].init.vx > 0.0, "and it pulls");

  // 6. A hundred on the line: only the anchor of the ball under the mouse, all the way up to it.
  proc.setBallCount(100);
  view.refreshParts();
  view.selectBall(-1);
  view.mouseExit(mouse.at({}, {}));
  const auto crowd = proc.getSetup();
  int shown = 0;
  for (int i = 0; i < crowd.line_count; ++i) {
    shown += view.throwAnchorShown(i) ? 1 : 0;
  }
  const int k = crowd.line_count / 2;
  const auto from = view.ballCentre(k);
  const auto to = view.throwHead(k);
  bool kept = true;
  for (int i = 0; i <= 24; ++i) {
    const auto p = from + (to - from) * (static_cast<float>(i) / 24.0f);
    view.mouseMove(mouse.at(p, p));
    kept = kept && view.hoverBall() == k && view.throwAnchorShown(k);
  }
  int shown_now = 0;
  for (int i = 0; i < crowd.line_count; ++i) {
    shown_now += view.throwAnchorShown(i) ? 1 : 0;
  }
  std::printf("editor_check: %d on the line: %d anchors shown, %d with the mouse on ball %d; kept "
              "on the way to it: %s\n", crowd.line_count, shown, shown_now, k + 1,
              kept ? "yes" : "no");
  check(crowd.line_count > 90 && shown == 0 && shown_now == 1 && kept && view.hoverThrow(),
        "crowded balls show only the anchor of the one under the mouse, and it can be reached");
  drag(to, {to + Point(40.0f, -20.0f)});
  const auto pulled = proc.getSetup();
  check(pulled.line_count == crowd.line_count - 1 &&
            bits(pulled.balls.back().init.x0, crowd.balls[static_cast<std::size_t>(k)].init.x0) &&
            pulled.balls.back().init.vx > 0.0,
        "that ball, and no other, is thrown");
}

// B7.9: single balls and throws. Real presses through the window (TopWindow): a ball of the
// ball line dragged off, its throw's head dragged, double-clicked (at rest), the ball dropped
// back on the ball line; the keyboard ("The balls": +, the arrows, Enter, Delete); Alt and a
// double-click on a head; the host's state; then Mirrored run rebuilt by hand with the values
// (B7.7) and compared with its preset: the same setup and the same MIDI.
void curve_snaps() {
  std::printf("-- a ball put on the drawn line: it rolls\n");
  namespace curve = bounce::core::curve;
  BounceAudioProcessor proc;
  proc.setBallCount(5);
  auto ed = open_editor(proc);
  auto& view = ed->view();
  view.refreshParts();
  TopWindow win(*ed);
  if (!win.shows(view.ballCentre(2))) {
    std::printf("editor_check: skip the window never came on screen (screen locked?): the line's "
                "snap was not tried\n");
    return;
  }
  // The hand moves the ball by its own motion: from its point to `to` (world), `dy` px off.
  const auto drag_ball = [&](int ball, curve::Vec2 to, float dy) {
    const auto at = proc.getSetup().balls[static_cast<std::size_t>(ball)].init;
    float px = 0.0f, py = 0.0f, tx = 0.0f, ty = 0.0f;
    view.worldToScreen(at.x0, at.y0, px, py);
    view.worldToScreen(to.x, to.y, tx, ty);
    const auto from = view.ballCentre(ball);
    win.drag(from, from + juce::Point<float>(tx - px, ty - py + dy));
  };
  // 1. Ball 2 of the line dragged to 4 px above the line at x −3: single, on the line.
  const auto line = proc.getSetup().curve;
  const auto spot = bounce::plugin::curve_point_at_x(line, -3.0, 10.0);
  drag_ball(2, spot.at, -4.0f);
  auto s = proc.getSetup();
  const int b = static_cast<int>(s.balls.size()) - 1;
  const auto& on = s.balls.back();
  const double off_line =
      bounce::plugin::nearest_curve_point(s.curve, {on.init.x0, on.init.y0}).distance;
  std::printf("editor_check: dragged 4 px above the line at x -3: single %d, on the line %d, "
              "at (%.4g, %.4g), %.2g off it; status \"%s\"\n", on.single ? 1 : 0,
              on.on_curve ? 1 : 0, on.init.x0, on.init.y0, off_line,
              view.statusText().toRawUTF8());
  check(on.single && on.on_curve && off_line < 1e-9 && view.statusText().contains("rolls"),
        "a ball dragged near the drawn line goes on it, and the status line says it rolls");
  // 2. Its throw's head dragged downhill, a little off the line: the throw lies along it.
  const auto head0 = view.throwHead(b);
  const auto down = bounce::plugin::nearest_curve_point(s.curve, {on.init.x0, on.init.y0}).tangent;
  const float sign = down.x > 0.0 ? 1.0f : -1.0f; // towards +x: downhill on the bowl's left
  win.drag(head0, view.ballCentre(b) + juce::Point<float>(60.0f * sign * static_cast<float>(down.x),
                                                          -60.0f * sign * static_cast<float>(down.y) - 6.0f));
  s = proc.getSetup();
  const auto& thrown = s.balls[static_cast<std::size_t>(b)];
  const auto t = bounce::plugin::nearest_curve_point(s.curve, {thrown.init.x0, thrown.init.y0});
  const double across = thrown.init.vx * t.tangent.y - thrown.init.vy * t.tangent.x;
  std::printf("editor_check: its head dragged: vx %.4g, vy %.4g, across the line %.2g\n",
              thrown.init.vx, thrown.init.vy, across);
  check(thrown.on_curve && thrown.init.vx > 0.0 && std::abs(across) < 1e-9,
        "a ball on the line is thrown along it");
  // 3. Over the centre, 3 px above the bowl's bottom: on the line at x 0 exactly.
  const auto bottom = bounce::plugin::curve_point_at_x(s.curve, 0.0, 10.0);
  drag_ball(b, {0.004, bottom.at.y}, -3.0f);
  s = proc.getSetup();
  const auto& centred = s.balls[static_cast<std::size_t>(b)];
  std::printf("editor_check: dragged over the bowl's bottom: on the line %d at x %.17g\n",
              centred.on_curve ? 1 : 0, centred.init.x0);
  check(centred.on_curve && centred.init.x0 == 0.0,
        "a ball put on the line straight over the centre sits at x 0 exactly");
  // 4. Dragged 60 px above the line: off it again.
  drag_ball(b, {-3.0, spot.at.y}, -60.0f);
  s = proc.getSetup();
  check(!s.balls[static_cast<std::size_t>(b)].on_curve && s.balls[static_cast<std::size_t>(b)].single,
        "a ball dragged away from the line flies again");
}

void single_balls() {
  std::printf("-- single balls and throws (B7.9)\n");
  namespace curve = bounce::core::curve;
  using bounce::plugin::HandleRef;
  using bounce::plugin::is_single;
  using bounce::plugin::single_count;
  const auto bits = [](double a, double b) {
    return std::bit_cast<std::uint64_t>(a) == std::bit_cast<std::uint64_t>(b);
  };
  {
    BounceAudioProcessor proc;
    proc.setBallCount(5);
    auto ed = open_editor(proc);
    auto& view = ed->view();
    view.refreshParts();
    TopWindow win(*ed);
    if (!win.shows(view.ballCentre(2))) {
      std::printf("editor_check: skip the window never came on screen (screen locked?): B7.9's "
                  "gestures were not sent\n");
      return;
    }
    // 1. Ball 2 of the line dragged off to (-2.5, 5): single there, the line's four stay put.
    const auto s0 = proc.getSetup();
    const curve::Vec2 target{-2.5, 5.0};
    const auto place = s0.balls[2].init;
    float px = 0.0f, py = 0.0f, tx = 0.0f, ty = 0.0f;
    view.worldToScreen(place.x0, place.y0, px, py);
    view.worldToScreen(target.x, target.y, tx, ty);
    const auto from = view.ballCentre(2);
    win.drag(from, from + juce::Point<float>(tx - px, ty - py));
    const auto s1 = proc.getSetup();
    const int b = static_cast<int>(s1.balls.size()) - 1;
    const auto& got = s1.balls.back().init;
    bool stayed = s1.balls.size() == 5;
    for (int i : {0, 1, 3, 4}) {
      const auto& was = s0.balls[static_cast<std::size_t>(i)].init;
      const auto& now = s1.balls[static_cast<std::size_t>(i < 2 ? i : i - 1)].init;
      stayed = stayed && bits(now.x0, was.x0) && bits(now.y0, was.y0);
    }
    const bool placed = s1.line_count == 4 && single_count(s1) == 1 && s1.balls.size() == 5 &&
                        std::abs(got.x0 - target.x) < 0.05 && std::abs(got.y0 - target.y) < 0.05 &&
                        stayed;
    std::printf("editor_check: line ball 3 of 5 dragged off to (%.4g, %.4g): on the line %d, "
                "single %d, Balls %d, chosen %d, status \"%s\"\n", got.x0, got.y0, s1.line_count,
                single_count(s1), proc.ballCount(), view.selectedBall(),
                view.statusText().toRawUTF8());
    check(placed && proc.ballCount() == 5 && view.selectedBall() == b,
          "a ball dragged off the ball line is single where dropped; the line's others stay where "
          "they were; Balls the same");
    // 2. Its throw's head (above it, at rest) dragged up and right: thrown; the head where let go.
    const auto head0 = view.throwHead(b);
    const auto aim = view.ballCentre(b) + juce::Point<float>(84.0f, -42.0f);
    win.drag(head0, aim);
    const auto s2 = proc.getSetup();
    const auto& thrown = s2.balls[static_cast<std::size_t>(b)].init;
    const float off = view.throwHead(b).getDistanceFrom(aim);
    std::printf("editor_check: its head dragged from (%.1f, %.1f) to (%.1f, %.1f): vx %.4g, vy "
                "%.4g a second, the head %.2f px from where let go; place kept: %s\n",
                head0.x, head0.y, aim.x, aim.y, thrown.vx, thrown.vy, off,
                bits(thrown.x0, got.x0) && bits(thrown.y0, got.y0) ? "yes" : "no");
    check(thrown.vx > 0.0 && thrown.vy > 0.0 && off < 1.5f && bits(thrown.x0, got.x0),
          "the head dragged aims the throw: its tip under the hand, the ball where it was");
    // 3. The head double-clicked: at rest.
    win.clicks(view.throwHead(b), 2);
    const auto rest = proc.getSetup().balls[static_cast<std::size_t>(b)].init;
    check(rest.vx == 0.0 && rest.vy == 0.0, "a double-click on the head stops the throw (at rest)");
    // 4. Dragged onto the dashed ball line near where it came from (x 0): it snaps into its
    //    slot, five on the line again, as at first.
    float lx = 0.0f, ly = 0.0f;
    view.worldToScreen(0.1, s0.line_p0.y, lx, ly);
    view.worldToScreen(got.x0, got.y0, px, py);
    const auto c = view.ballCentre(b);
    win.drag(c, c + juce::Point<float>(lx - px, ly - py));
    const auto s4 = proc.getSetup();
    bool same_line = s4.balls.size() == s0.balls.size();
    for (std::size_t i = 0; same_line && i < s0.balls.size(); ++i) {
      same_line = bits(s4.balls[i].init.x0, s0.balls[i].init.x0) &&
                  bits(s4.balls[i].init.y0, s0.balls[i].init.y0) && !s4.balls[i].single;
    }
    std::printf("editor_check: dropped on the ball line: on the line %d, single %d, the five as "
                "at first bit for bit: %s\n", s4.line_count, single_count(s4),
                same_line ? "yes" : "no");
    check(same_line, "a single ball dropped on the ball line near its slot goes back into it");
    // 4b. Line ball 3 (x 2.5) slid along the line to x 1.25: it stays there, the others too.
    view.worldToScreen(1.25, s0.line_p0.y, lx, ly);
    view.worldToScreen(s0.balls[3].init.x0, s0.balls[3].init.y0, px, py);
    const auto c3 = view.ballCentre(3);
    win.drag(c3, c3 + juce::Point<float>(lx - px, ly - py));
    const auto s4b = proc.getSetup();
    bool others = s4b.balls.size() == 5 && s4b.line_count == 5;
    for (int i : {0, 1, 2, 4}) {
      others = others && bits(s4b.balls[static_cast<std::size_t>(i)].init.x0, s0.balls[static_cast<std::size_t>(i)].init.x0);
    }
    const auto& slid = s4b.balls[3].init;
    std::printf("editor_check: line ball 4 slid along the line to (%.4g, %.4g): on the line %d, "
                "the others where they were: %s\n", slid.x0, slid.y0, s4b.line_count,
                others ? "yes" : "no");
    check(others && std::abs(slid.x0 - 1.25) < 0.05 && bits(slid.y0, s0.line_p0.y),
          "a line ball slid along its line stays where let go; the others do not move");
    // 4c. Slid back near its slot (x 2.4): in it again, the line as at first.
    view.worldToScreen(2.4, s0.line_p0.y, lx, ly);
    view.worldToScreen(slid.x0, slid.y0, px, py);
    const auto c3b = view.ballCentre(3);
    win.drag(c3b, c3b + juce::Point<float>(lx - px, ly - py));
    const auto s4c = proc.getSetup();
    bool home = s4c.balls.size() == s0.balls.size();
    for (std::size_t i = 0; home && i < s0.balls.size(); ++i) {
      home = bits(s4c.balls[i].init.x0, s0.balls[i].init.x0) && s4c.balls[i].motion.line_t < 0.0;
    }
    check(home, "a line ball brought back near its slot snaps into it: the line arranged again");
    // 5. The keyboard: + takes the line's last ball off; Shift+Right its throw; Enter, vx 2.8,
    //    vy 0; Delete stops the throw; Shift+Left the ball; Delete removes it.
    auto* keys = view.ballKeys();
    keys->keyPressed(juce::KeyPress('+', juce::ModifierKeys(), '+'));
    const auto s5 = proc.getSetup();
    const int k = static_cast<int>(s5.balls.size()) - 1;
    check(s5.line_count == 4 && single_count(s5) == 1 && view.selectedBall() == k &&
              bits(s5.balls[static_cast<std::size_t>(k)].init.x0, s0.balls[4].init.x0),
          "+ on \"The balls\" takes the line's last ball off, single where it lay");
    keys->keyPressed(juce::KeyPress(juce::KeyPress::rightKey, juce::ModifierKeys::shiftModifier, 0));
    keys->keyPressed(juce::KeyPress(juce::KeyPress::returnKey));
    const bool box = view.valuesOpen() && view.selectedThrow();
    view.valuesField(0)->setText("2.8", juce::sendNotification);
    view.valuesField(1)->setText("0", juce::sendNotification);
    view.closeValues(true);
    const auto typed = proc.getSetup().balls[static_cast<std::size_t>(k)].init;
    std::printf("editor_check: keyboard: Shift+Right -> its throw: %s; Enter -> the box: %s; "
                "typed vx 2.8, vy 0 -> (%.17g, %.17g); screen reader \"%s\"\n",
                view.selectedThrow() ? "yes" : "no", box ? "yes" : "no", typed.vx, typed.vy,
                keys->getHelpText().toRawUTF8());
    check(box && bits(typed.vx, 2.8) && bits(typed.vy, 0.0),
          "Enter on a throw types its vx and vy exactly");
    keys->keyPressed(juce::KeyPress(juce::KeyPress::deleteKey));
    check(proc.getSetup().balls[static_cast<std::size_t>(k)].init.vx == 0.0,
          "Delete on a throw: at rest");
    keys->keyPressed(juce::KeyPress(juce::KeyPress::leftKey, juce::ModifierKeys::shiftModifier, 0));
    keys->keyPressed(juce::KeyPress(juce::KeyPress::deleteKey));
    const auto s6 = proc.getSetup();
    check(s6.balls.size() == 4 && s6.line_count == 4 && proc.ballCount() == 4,
          "Delete on a single ball removes it: Balls one fewer");
    // 6. Alt + double-click on a head: its vx and vy in the box.
    keys->keyPressed(juce::KeyPress('+', juce::ModifierKeys(), '+'));
    const int m = static_cast<int>(proc.getSetup().balls.size()) - 1;
    win.clicks(view.throwHead(m), 2, juce::ModifierKeys::altModifier);
    const bool alt_box = view.valuesOpen() && view.selectedBall() == m && view.selectedThrow();
    view.closeValues(false);
    check(alt_box, "Alt + double-click on a throw's head opens its vx and vy");
    // 7. The host's state: placed and thrown balls, and single balls out of play, saved and
    //    restored.
    view.throwBall(m, -1.25, 3.5);
    proc.setBallCount(5);
    view.refreshParts();
    keys->keyPressed(juce::KeyPress('+', juce::ModifierKeys(), '+'));
    proc.setBallCount(1); // the line empty, one single ball in play, one out
    view.refreshParts();
    const auto before = proc.getSetup();
    BounceAudioProcessor back;
    const auto state = saved(proc);
    back.setStateInformation(state.getData(), static_cast<int>(state.getSize()));
    const auto after = back.getSetup();
    bool same = after.balls.size() == before.balls.size() &&
                after.spare_singles.size() == before.spare_singles.size() &&
                after.line_count == before.line_count && back.ballCount() == proc.ballCount();
    for (std::size_t i = 0; same && i < before.balls.size(); ++i) {
      const auto& x = before.balls[i];
      const auto& y = after.balls[i];
      same = x.single == y.single && bits(x.init.x0, y.init.x0) && bits(x.init.y0, y.init.y0) &&
             bits(x.init.vx, y.init.vx) && bits(x.init.vy, y.init.vy);
    }
    proc.setBallCount(5);
    back.setBallCount(5);
    const auto again = proc.getSetup();
    const auto again_back = back.getSetup();
    same = same && again.balls.size() == again_back.balls.size() &&
           single_count(again) == 2 && single_count(again_back) == 2 &&
           bits(again.balls.back().init.vx, again_back.balls.back().init.vx);
    std::printf("editor_check: host state: %zu in play (%d single), %zu out of play: restored the "
                "same: %s; Balls back to 5: %d single again\n", before.balls.size(),
                single_count(before), before.spare_singles.size(), same ? "yes" : "no",
                single_count(again_back));
    check(same, "placed and thrown balls (and those out of play) survive the host's state");
  }

  // 8. Mirrored run rebuilt by hand: the rack as the preset has it, the line's points, the
  //    ball line's ends and the two balls' places and throws typed (B7.7's values), each piece
  //    straightened, the zones' grip dragged onto the line's reach. Then the same setup and the
  //    same MIDI as the preset loaded.
  bounce::plugin::LiveSetup preset;
  for (const auto& e : bounce::plugin::factory_presets()) {
    if (e.name == "Mirrored run") {
      bounce::plugin::SetupLoadReport report;
      bounce::plugin::load_preset(e, preset, report);
    }
  }
  BounceAudioProcessor from_preset;
  from_preset.loadPreset(preset);
  BounceAudioProcessor by_hand;
  for (auto* p : from_preset.getParameters()) { // the rack's settings, as its parts set them
    if (auto* ranged = dynamic_cast<juce::RangedAudioParameter*>(p)) {
      auto* mine = by_hand.parameters().getParameter(ranged->getParameterID());
      if (mine != nullptr && ranged->getParameterID() != bounce::plugin::param_id::kRun) {
        mine->setValueNotifyingHost(ranged->getValue());
      }
    }
  }
  auto ed = open_editor(by_hand);
  auto& view = ed->view();
  view.refreshParts();
  auto type = [&](HandleRef h, double x, double y) {
    view.openValues(h);
    view.valuesField(0)->setText(juce::String(x, 17).trimCharactersAtEnd("0"),
                                 juce::sendNotification);
    view.valuesField(1)->setText(juce::String(y, 17).trimCharactersAtEnd("0"),
                                 juce::sendNotification);
    view.closeValues(true);
  };
  const auto ref = [&](int segment, int control) {
    HandleRef h;
    h.segment = segment;
    h.control = control;
    return h;
  };
  // The default line has two pieces: a point added in the middle of the second (+), then the
  // four points typed, each piece straightened (Delete on its handle).
  view.selectPoint(1);
  view.linePoints()->keyPressed(juce::KeyPress('+', juce::ModifierKeys(), '+'));
  type(ref(0, 0), -5.6, 9.5);
  type(ref(0, 2), -5.6, 0.5);
  type(ref(1, 2), 5.6, 0.5);
  type(ref(2, 2), 5.6, 9.5);
  for (int i = 0; i < 3; ++i) {
    view.straightenPiece(i);
  }
  HandleRef end0;
  end0.ball_line = true;
  end0.index = 0;
  HandleRef end1 = end0;
  end1.index = 1;
  type(end0, -5.145, 7.5);
  type(end1, 5.145, 7.5);
  // Both balls (Balls 2, from the rack) taken off the line, then typed: places and throws.
  auto* keys = view.ballKeys();
  keys->keyPressed(juce::KeyPress('+', juce::ModifierKeys(), '+'));
  keys->keyPressed(juce::KeyPress('+', juce::ModifierKeys(), '+'));
  for (int i = 0; i < 2; ++i) {
    HandleRef h;
    h.ball = i;
    type(h, i == 0 ? -5.145 : 5.145, 7.5);
    h.throw_v = true;
    type(h, i == 0 ? 2.8 : -5.6, 0.0);
  }
  // The zones' width: the right grip dragged near the line's reach, where it snaps.
  float gx = 0.0f, gy = 0.0f;
  view.worldToScreen(5.6, 0.0, gx, gy);
  view.dragZoneEdge(gx + 2.0f);
  const auto hand = by_hand.getSetup();
  const auto want = from_preset.getSetup();
  bool same_line = hand.curve.segments.size() == want.curve.segments.size();
  for (std::size_t i = 0; same_line && i < want.curve.segments.size(); ++i) {
    for (std::size_t c = 0; c < 3; ++c) {
      same_line = same_line &&
                  bits(hand.curve.segments[i].control[c].x, want.curve.segments[i].control[c].x) &&
                  bits(hand.curve.segments[i].control[c].y, want.curve.segments[i].control[c].y);
    }
  }
  bool same_balls = hand.balls.size() == want.balls.size() && hand.line_count == want.line_count;
  for (std::size_t i = 0; same_balls && i < want.balls.size(); ++i) {
    const auto& x = hand.balls[i];
    const auto& y = want.balls[i];
    same_balls = x.single == y.single && x.ball_id == y.ball_id && bits(x.init.x0, y.init.x0) &&
                 bits(x.init.y0, y.init.y0) && bits(x.init.vx, y.init.vx) &&
                 bits(x.init.vy, y.init.vy);
  }
  const bool same_ends = bits(hand.line_p0.x, want.line_p0.x) && bits(hand.line_p1.x, want.line_p1.x) &&
                         bits(hand.line_p0.y, want.line_p0.y) && bits(hand.line_p1.y, want.line_p1.y);
  const bool same_w = bits(hand.pitch.field_half_width, want.pitch.field_half_width);
  ed.reset();
  const auto a = play_hash(by_hand, 30.0);
  const auto b = play_hash(from_preset, 30.0);
  std::printf("editor_check: Mirrored run by hand: the line bit for bit %s, ball line %s, balls "
              "(places, throws) %s, zones' width %.17g %s; 30 s: %ld note-ons, hash %016llx; the "
              "preset: %ld note-ons, hash %016llx\n",
              same_line ? "yes" : "no", same_ends ? "yes" : "no", same_balls ? "yes" : "no",
              hand.pitch.field_half_width, same_w ? "yes" : "no", a.note_on,
              static_cast<unsigned long long>(a.hash), b.note_on,
              static_cast<unsigned long long>(b.hash));
  check(same_line && same_ends && same_balls && same_w && a.note_on > 100 && a.hash == b.hash,
        "Mirrored run rebuilt by hand with the values gives its preset's setup and MIDI");
}

void ball_information() {
  using namespace bounce::plugin;
  BounceAudioProcessor proc;
  proc.setBallCount(2);
  set_value(proc, param_id::kTempoLock, 1.0f);
  auto editor = open_editor(proc);
  auto& view = editor->view();
  view.applyShape(LineShape::Box, 0);
  view.refreshParts();
  auto* panel = find_titled<juce::Component>(view, "Ball information");
  check(panel && !panel->isVisible(), "the ball panel starts hidden");
  if (!panel) return;
  const Mouse mouse{view};
  const auto pos = view.ballCentre(1);
  view.mouseDown(mouse.at(pos, pos));
  view.mouseUp(mouse.at(pos, pos));
  check(!panel->isVisible() && view.selectedBall() == 1, "clicking a line ball only chooses it");
  {
    // Its menu: Set… alone for a ball of the line.
    const auto menu = view.ballMenu(1);
    juce::PopupMenu::MenuItemIterator it(menu);
    juce::StringArray items;
    while (it.next()) {
      if (!it.getItem().isSeparator) items.add(it.getItem().text);
    }
    check(items == juce::StringArray{juce::String::fromUTF8("Set…")}, "a line ball's menu offers Set…");
  }
  check(view.chooseFromBallMenu(1, 1) && panel->isVisible() && view.selectedBall() == 1,
        "Set… opens the ball's panel");
  {
    // Beside the ball: off it, its nearest edge within reach, on the paper.
    const auto r = panel->getBounds();
    const auto c = pos.toInt();
    const int gap = std::max({r.getX() - c.x, c.x - r.getRight(), r.getY() - c.y, c.y - r.getBottom()});
    std::printf("editor_check: ball panel at %d,%d %dx%d, ball at %d,%d, %d px from it\n",
                r.getX(), r.getY(), r.getWidth(), r.getHeight(), c.x, c.y, gap);
    check(!r.expanded(10).contains(c) && gap <= 40 && view.getLocalBounds().contains(r),
          "the ball panel opens next to the ball clicked, on the paper");
    const auto pos0 = view.ballCentre(0);
    view.mouseDown(mouse.at(pos0, pos0));
    view.mouseUp(mouse.at(pos0, pos0));
    check(view.selectedBall() == 0 && !panel->isVisible(),
          "choosing another ball closes the panel");
    view.chooseFromBallMenu(0, 1);
    const auto r0 = panel->getBounds();
    check(view.selectedBall() == 0 && panel->isVisible() && !r0.expanded(10).contains(pos0.toInt()) &&
              r0.getCentre().getDistanceFrom(pos0.toInt()) < r.getCentre().getDistanceFrom(pos0.toInt()),
          "Set… on another ball brings the panel next to it");
    auto* vel = find_titled<juce::Label>(*panel, "Max velocity");
    check(vel != nullptr && vel->getText() == "127", "the panel shows the ball's max velocity, 127");
    if (vel != nullptr) {
      vel->setText("45", juce::sendNotificationSync);
      vel->setText("300", juce::sendNotificationSync);
      const auto v = proc.getSetup();
      check(v.balls[0].motion.velocity_max == 45 && v.balls[1].motion.velocity_max == 127 &&
                !v.balls[0].single && vel->getText() == "45",
            "typing a max velocity sets the chosen ball's only, keeps it on its line; 300 refused");
      vel->setText("127", juce::sendNotificationSync);
    }
    view.mouseDown(mouse.at(pos, pos));
    view.mouseUp(mouse.at(pos, pos));
    view.chooseFromBallMenu(1, 1);
  }
  auto* shift = find_titled<juce::Label>(*panel, "Time shift");
  auto* half = find_titled<juce::TextButton>(*panel, "Half cycle");
  auto* gravity = find_titled<juce::Label>(*panel, "Ball gravity");
  auto* speed = find_titled<juce::Label>(*panel, "Speed X");
  auto* y = find_titled<juce::Label>(*panel, "Position Y");
  auto* units = find_titled<juce::ComboBox>(*panel, "Speed units");
  check(shift && half && gravity && speed && y && units, "ball motion controls are present");
  if (!(shift && half && gravity && speed && y && units)) return;
  half->onClick();
  const auto s = proc.getSetup();
  check(s.line_count == 2 && s.balls[0].motion.shift_beats == 0 &&
            std::abs(s.balls[1].motion.shift_beats - 2) < 1e-10 && shift->getText() == "+2",
        "Half cycle offsets the chosen ball only, preserving both line positions");
  shift->setText("-0.375", juce::sendNotificationSync);
  gravity->setText("9.25", juce::sendNotificationSync);
  shift->setText("nan", juce::sendNotificationSync);
  check(shift->getText() == "-0.375", "invalid shift leaves the previous value intact");
  const auto state = saved(proc);
  BounceAudioProcessor back;
  back.setStateInformation(state.getData(), static_cast<int>(state.getSize()));
  check(back.getSetup().balls[1].motion == BallMotion{-0.375, 9.25},
        "ball gravity and shift survive the host state");
  speed->setText("2", juce::sendNotificationSync);
  const auto thrown = proc.getSetup();
  const auto vx = thrown.balls[1].init.vx;
  check(thrown.balls[1].single && thrown.balls[1].motion == BallMotion{-0.375, 9.25} &&
            std::abs(vx - 4.0 * thrown.pitch.field_half_width / zone_count(thrown.pitch)) < 1e-10,
        "typing notes per beat frees the ball and preserves its timing");
  units->setSelectedId(2, juce::sendNotificationSync);
  check(proc.getSetup().balls[1].init.vx == vx && speed->getText() != "2",
        "changing units leaves the throw unchanged");
  speed->setText("0.1", juce::sendNotificationSync);
  y->setText("5.125", juce::sendNotificationSync);
  check(proc.getSetup().balls[1].init.vx == 1.5 && proc.getSetup().balls[1].init.y0 == 5.125,
        "normalised speed uses the canvas width and position is in world units");
  proc.play();
  juce::AudioBuffer<float> audio(0, 512);
  juce::MidiBuffer midi;
  proc.processBlock(audio, midi);
  view.refreshParts();
  check(panel->isVisible() && !shift->isEditableOnSingleClick() && y->getText() != "5.125",
        "the panel shows live motion and locks edits during playback");
  view.keyPressed(juce::KeyPress(juce::KeyPress::escapeKey));
  check(!panel->isVisible() && view.selectedBall() == 1,
        "Escape closes the ball panel, the ball still chosen");
  view.keyPressed(juce::KeyPress(juce::KeyPress::escapeKey));
  check(view.selectedBall() == -1, "Escape again: no ball chosen");
}

void ball_lines() {
  std::printf("-- multiple ball lines and Motion reset\n");
  BounceAudioProcessor proc;
  proc.setBallCount(1);
  auto ed = open_editor(proc);
  auto& view = ed->view();
  view.refreshParts();
  using Point = juce::Point<float>;
  auto source = juce::Desktop::getInstance().getMainMouseSource();
  const auto ev = [&](Point p, Point down) {
    return juce::MouseEvent(source, p, {}, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, &view, &view,
                            juce::Time::getCurrentTime(), down, juce::Time::getCurrentTime(), 1,
                            p != down);
  };
  const auto screen = [&](double x, double y) {
    Point p;
    view.worldToScreen(x, y, p.x, p.y);
    return p;
  };
  const auto drag = [&](Point from, Point to) {
    view.mouseDown(ev(from, from));
    view.mouseDrag(ev(to, from));
    view.mouseUp(ev(to, from));
  };
  const auto a = screen(-5, 5).translated(2, 0);
  const auto b = screen(5, 5).translated(-2, 2);
  drag(a, a.translated(3, 0));
  check(proc.getSetup().lineCount() == 1, "a click wobble leaves the canvas alone");
  view.mouseDown(ev(a, a));
  view.mouseDrag(ev(b, a));
  check(view.snapLabels().contains("1:1") && proc.ballCount() == 1,
        "drawing previews a mirrored line without changing the total");
  view.modifierKeysChanged(juce::ModifierKeys(juce::ModifierKeys::commandModifier));
  check(view.snapLabels().isEmpty(), "free drawing releases the mirror snap");
  view.modifierKeysChanged({});
  view.mouseUp(ev(b, a));
  const auto s = proc.getSetup();
  check(s.lineCount() == 2 && s.ballLine(1).p0.x == -5 && s.ballLine(1).p1.x == 5 &&
            s.ballLine(1).p0.y == s.ballLine(1).p1.y && proc.ballCount() == 2,
        "both new ends align with the existing line and the new ball rests in the middle");
  const auto right = screen(5, 5);
  auto* count = find_titled<bounce::plugin::DragNumber>(view, "Line balls");
  check(count != nullptr && !count->isVisible(), "line count hidden away from a line");
  if (count == nullptr) {
    return;
  }
  view.mouseMove(ev(right, right));
  check(count->isVisible() && count->text() == "1 ball", "hover shows just the nearby line count");
  const auto pos = count->getBounds().getCentre().toFloat();
  const auto change = [&](float y) {
    count->mouseDown(ev(pos, pos));
    count->mouseDrag(ev(pos.translated(0, y), pos));
    count->mouseUp(ev(pos.translated(0, y), pos));
  };
  count->mouseDown(ev(pos, pos));
  count->mouseDrag(ev(pos.translated(0, 8), pos));
  check(proc.ballCount() == 1 && proc.getSetup().lineCount() == 2,
        "zero keeps the line until release");
  count->mouseDrag(ev(pos.translated(0, -12), pos));
  count->mouseUp(ev(pos.translated(0, -12), pos));
  check(proc.ballCount() == 5 && count->text() == "4 balls" && proc.getSetup().ballLine(1).count == 4,
        "vertical dragging changes only this line at the Motion rate");
  count->mouseDoubleClick(ev(pos, pos));
  auto* input = dynamic_cast<juce::TextEditor*>(count->getChildComponent(0));
  check(input != nullptr, "double-click opens a numeric field");
  if (input != nullptr) {
    input->setText("1");
    input->keyPressed(juce::KeyPress(juce::KeyPress::returnKey));
    run_messages(40);
  }
  check(proc.ballCount() == 2 && proc.getSetup().ballLine(0).count == 1,
        "typing a count leaves the first line alone");
  view.mouseMove(ev(screen(1, 3), right));
  check(!count->isVisible(), "the count disappears away from the line");
  drag(view.ballCentre(0), view.ballCentre(1));
  check(proc.getSetup().ballLine(0).count == 0 && proc.getSetup().ballLine(1).count == 2,
        "a ball can be dragged from the original line to the new one");
  view.mouseMove(ev(right, right));
  change(4);
  drag(right, screen(3, 4));
  const auto moved = proc.getSetup();
  check(moved.line_p1.x == 5 && std::abs(moved.ballLine(1).p1.x - 3) < 0.001 &&
            std::abs(moved.balls[0].init.x0 + 1) < 0.001, "editing a new line moves only its balls");
  bounce::plugin::HandleRef end{true, 1};
  end.line = 1;
  if (view.openValues(end)) {
    view.valuesField(0)->setText("2.5");
    view.closeValues(true);
  }
  check(proc.getSetup().ballLine(1).p1.x == 2.5, "extra line ends accept exact values");
  auto* reset = find_titled<juce::TextButton>(view, "Reset balls");
  check(reset != nullptr && reset->isVisible(), "Motion shows Reset balls");
  if (reset != nullptr) {
    view.takeBallOff(0, 3, 4);
    view.throwBall(0, 5, 6);
    reset->onClick();
    const auto after = proc.getSetup();
    check(after.lineCount() == 1 && after.line_count == 1 && proc.ballCount() == 1 &&
              after.balls[0].init.x0 == 0 && after.balls[0].init.vx == 0 &&
              after.balls[0].init.vy == 0, "Motion resets even a lone thrown ball");
  }
  TopWindow window(*ed);
  if (window.onScreen()) {
    const auto end = screen(5, 7);
    window.clicks(end, 1);
    view.mouseMove(ev(end, end));
    const auto label = count->getBounds().getCentre().toFloat();
    window.drag(label, label.translated(0, -12));
    check(proc.ballCount() == 4 && proc.getSetup().lineCount() == 1,
          "the hover number receives a real drag without drawing another line");
  }
}

// A ball line chosen by a click on one of its ends and removed with Backspace, its balls with
// it (the single balls stay; the only line stays); a double-click on empty paper adds a single
// ball, on a ball line a ball of that line. Through a real window: the focus may sit on another
// control (the line's points) when the line is chosen.
void line_removal_and_new_balls() {
  std::printf("-- a ball line removed with its balls; a double-click adds a ball\n");
  using bounce::plugin::BallEditResult;
  BounceAudioProcessor proc;
  auto s = proc.getSetup();
  int single = -1;
  const bool made =
      bounce::plugin::add_ball_line(s, {-3, 4}, {3, 4}) == BallEditResult::Done &&
      bounce::plugin::change_line_balls(s, 1, 2) == BallEditResult::Done &&
      bounce::plugin::add_single(s, {2, 5.5}, single) == BallEditResult::Done;
  check(made && s.balls.size() == 5 && s.ballLine(1).count == 3,
        "the setup: the first line's ball, 3 on a second line, a single ball");
  proc.setSetup(s);
  auto ed = open_editor(proc);
  auto& view = ed->view();
  view.refreshParts();
  TopWindow win(*ed);
  if (!win.onScreen()) {
    std::printf("editor_check: the window is not on screen: line removal checked without it\n");
    view.selectLine(1);
    check(view.keyPressed(juce::KeyPress(juce::KeyPress::backspaceKey)) &&
              proc.getSetup().lineCount() == 1 && proc.getSetup().balls.size() == 2,
          "a chosen line, Backspace: removed with its balls");
    check(view.addBallAt(view.getWidth() * 0.3f, view.getHeight() * 0.3f) ||
              proc.getSetup().balls.size() == 3,
          "a ball added where asked");
    return;
  }
  // The focus on the line's points first: a click on one of them.
  win.clicks(win.at(bounce::plugin::line_point(proc.getSetup().curve, 0)), 1);
  const bool points_focused = view.linePoints()->hasKeyboardFocus(false);
  win.clicks(win.at({3, 4}), 1);
  const bool chosen = view.selectedLine() == 1 && view.selectedPoint() < 0;
  const auto status = view.statusText();
  std::printf("editor_check: a click on the second line's end: chosen %s; status \"%s\"\n",
              chosen ? "yes" : "no", status.toRawUTF8());
  check(points_focused && chosen, "a click on a ball line's end chooses the line, not a point");
  check(status.contains("Delete removes it and its 3 balls (single balls stay)"),
        "the diagnostic text says what Delete does to it");
  win.key(juce::KeyPress(juce::KeyPress::backspaceKey));
  const auto after = proc.getSetup();
  check(after.lineCount() == 1 && after.balls.size() == 2 && after.ballLine(0).count == 1 &&
            after.balls[1].single && after.balls[1].init.x0 == 2.0 &&
            after.balls[1].init.y0 == 5.5 && after.balls[0].init.x0 == 0.0 &&
            proc.ballCount() == 2 && view.selectedLine() < 0,
        "Backspace: the line gone with its 3 balls; the first line's ball and the single ball "
        "stay where they were; Balls 2");
  check(view.statusText().contains("ball line removed with its 3 balls"),
        "the diagnostic text says the line went with its balls");

  run_messages(4100); // the removal's notice gone: the hint shows
  win.clicks(win.at({5, 7}), 1);
  std::printf("editor_check: the only line's end clicked: chosen line %d; status \"%s\"\n",
              view.selectedLine(), view.statusText().toRawUTF8());
  check(view.selectedLine() == 0 && view.statusText().contains("it stays, as the only one"),
        "the only line chosen: the diagnostic text says it stays");
  win.key(juce::KeyPress(juce::KeyPress::deleteKey));
  check(proc.getSetup().lineCount() == 1 && proc.getSetup().balls.size() == 2 &&
            view.statusText().contains("the only ball line stays"),
        "Delete on the only line: nothing removed, and said why");
  win.key(juce::KeyPress(juce::KeyPress::escapeKey));
  check(view.selectedLine() < 0, "Escape chooses no line");

  // A double-click on empty paper: a single ball, at rest, where the mouse is.
  const auto empty = win.at({-2, 5.5});
  win.clicks(empty, 2);
  const auto added = proc.getSetup();
  const bool one_more = added.balls.size() == 3 && proc.ballCount() == 3;
  const auto& fresh = added.balls.back();
  const double wx = fresh.init.x0;
  std::printf("editor_check: a double-click at (-2, 5.5): ball at (%.4f, %.4f), lines %d\n",
              fresh.init.x0, fresh.init.y0, added.lineCount());
  check(one_more && fresh.single && std::abs(fresh.init.x0 + 2.0) < 0.05 &&
            std::abs(fresh.init.y0 - 5.5) < 0.05 &&
            fresh.init.vx == 0.0 && fresh.init.vy == 0.0 && added.lineCount() == 1 &&
            added.curve.segments.size() == 2 && view.selectedBall() == 2,
        "a double-click on empty paper: a single ball at rest there, chosen; no line, no point");
  // On the ball line: a ball of the line, at that spot.
  win.clicks(win.at({-3, 7}), 2);
  const auto on_line = proc.getSetup();
  check(on_line.balls.size() == 4 && on_line.ballLine(0).count == 2 &&
            std::abs(on_line.balls[0].init.x0 + 3.0) < 0.05 && on_line.balls[1].init.x0 == 0.0 &&
            on_line.balls[1].init.y0 == 7.0 && on_line.balls[3].init.x0 == wx,
        "a double-click on the ball line: a ball of the line there; the others stay");
  // On the drawn line: a point, as before (no ball).
  win.clicks(win.at({-3, 1.875}), 2); // the left piece's middle (not a joint)
  check(proc.getSetup().balls.size() == 4 && proc.getSetup().curve.segments.size() == 3,
        "a double-click on the drawn line still adds a point, not a ball");
}

// When the path ahead is shown: for a ball or its throw, never for an end of a ball line.
void path_shown() {
  std::printf("-- the path ahead, shown for balls only\n");
  BounceAudioProcessor proc;
  proc.setBallCount(3);
  auto ed = open_editor(proc);
  auto& view = ed->view();
  view.refreshParts();
  const Mouse mouse{view};
  using Point = juce::Point<float>;
  const auto screen = [&](double x, double y) {
    Point p;
    view.worldToScreen(x, y, p.x, p.y);
    return p;
  };
  // A press, a drag of 30 px and a release; what was shown at each step.
  struct Seen {
    bool pressed, dragged, let_go;
  };
  const auto drag = [&](Point from, Point by) {
    Seen seen{};
    view.mouseDown(mouse.at(from, from));
    seen.pressed = view.pathShown().has_value();
    view.mouseDrag(mouse.at(from + by * 0.5f, from));
    view.mouseDrag(mouse.at(from + by, from));
    seen.dragged = view.pathShown().has_value();
    view.mouseUp(mouse.at(from + by, from));
    seen.let_go = view.pathShown().has_value();
    std::printf("editor_check: path shown: pressed %d, dragged %d, let go %d\n", seen.pressed,
                seen.dragged, seen.let_go);
    return seen;
  };
  const auto end = [&](int e) {
    const auto s = proc.getSetup();
    const auto p = e == 0 ? s.line_p0 : s.line_p1;
    return screen(p.x, p.y);
  };
  const auto none = [](const Seen& s) { return !s.pressed && !s.dragged && !s.let_go; };
  // 1. Nothing shown before: either end.
  const auto before = proc.getSetup();
  check(!view.pathShown() && none(drag(end(0), {20.0f, -30.0f})) &&
            none(drag(end(1), {-20.0f, -20.0f})),
        "an end of a ball line dragged and let go shows no path");
  const auto after = proc.getSetup();
  check(after.line_p0.y > before.line_p0.y && after.line_p1.y > before.line_p1.y,
        "both ends did move");
  // 2. A ball of the line dragged off it: its path, kept.
  const auto ball = drag(view.ballCentre(1), {15.0f, -40.0f});
  check(ball.pressed && ball.dragged && ball.let_go && view.pathBall() == view.selectedBall(),
        "a ball of the ball line dragged shows its path, and keeps it when let go");
  const int b = view.selectedBall();
  // 3. Its throw.
  const auto thrown = drag(view.throwHead(b), {30.0f, -10.0f});
  check(thrown.dragged && thrown.let_go && view.selectedThrow(), "so does its throw dragged");
  // 4. A handle of the drawn line: the path stays, and follows the line.
  const auto foot = proc.getSetup().curve.segments.front().control.front();
  const auto curve = drag(screen(foot.x, foot.y), {10.0f, -20.0f});
  const auto moved = proc.getSetup().curve.segments.front().control.front();
  check(curve.pressed && curve.dragged && curve.let_go && view.pathBall() == b && moved.y > foot.y,
        "a handle of the drawn line dragged keeps the ball's path");
  // 5. An end of the ball line again, the path showing before.
  check(none(drag(end(0), {10.0f, 20.0f})) && view.pathBall() == -1,
        "an end of a ball line dragged takes away the path that was showing, for good");
}

// A ball dragged straight over or under another: its height over the line under them drawn to
// a simple share of the other's (find_height_share()), through the view's own mouse events.
void height_shares() {
  std::printf("-- a ball's height a share of the one over or under it\n");
  BounceAudioProcessor proc;
  proc.setBallCount(3);
  auto ed = open_editor(proc);
  auto& view = ed->view();
  view.refreshParts();
  const Mouse mouse{view};
  using Point = juce::Point<float>;
  const auto screen = [&](double x, double y) {
    Point p;
    view.worldToScreen(x, y, p.x, p.y);
    return p;
  };
  // The other ball at (2, 5); the one dragged starts at (-3, 2).
  check(view.takeBallOff(0, 2.0, 5.0), "a ball taken off at (2, 5)");
  check(view.takeBallOff(0, -3.0, 2.0), "another taken off at (-3, 2)");
  int b = -1; // the balls renumber as they leave the line: found by place
  for (std::size_t i = 0; i < proc.getSetup().balls.size(); ++i) {
    if (proc.getSetup().balls[i].init.x0 == -3.0) {
      b = static_cast<int>(i);
    }
  }
  check(b >= 0, "the ball to drag is found");
  const double floor = bounce::plugin::line_height_below(proc.getSetup(), 2.0, 5.0);
  check(std::isfinite(floor) && floor < 4.0, "a line lies under the other ball");
  // Dragged by the hand's motion from where it was grabbed, to `y` at x 2 (asked 1/2 px off x,
  // so the same-x snap holds it); `free`: with ⌘.
  struct Seen {
    double y = 0.0;
    juce::StringArray says;
    bool share = false;
  };
  const auto drag_to = [&](double y, bool free) {
    const auto init = proc.getSetup().balls[static_cast<std::size_t>(b)].init;
    const auto from = view.ballCentre(b);
    const auto by = screen(2.0, y) - screen(init.x0, init.y0) + Point(0.5f, 0.0f);
    Seen seen;
    auto ev = mouse.at(from, from);
    view.mouseDown(ev);
    const auto mods = free ? juce::ModifierKeys(juce::ModifierKeys::commandModifier)
                           : juce::ModifierKeys();
    const auto move = [&](Point to) {
      auto e = mouse.at(to, from).withNewPosition(to);
      view.mouseDrag(juce::MouseEvent(e.source, e.position, mods, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f,
                                      &view, &view, e.eventTime, from, e.mouseDownTime, 1, true));
    };
    move(from + by * 0.5f);
    move(from + by);
    seen.says = view.snapLabels();
    seen.share = view.proportions().y.found() &&
                 view.proportions().y.kind == bounce::plugin::ProportionKind::Height;
    view.mouseUp(mouse.at(from + by, from));
    run_messages(10);
    seen.y = proc.getSetup().balls[static_cast<std::size_t>(b)].init.y0;
    std::printf("editor_check: height share: asked %.4f, landed %.17g (x %.17g), says \"%s\"\n", y,
                seen.y, proc.getSetup().balls[static_cast<std::size_t>(b)].init.x0,
                seen.says.joinIntoString(" / ").toRawUTF8());
    return seen;
  };
  float y0 = 0.0f, y1 = 0.0f, x_unused = 0.0f;
  view.worldToScreen(0.0, 0.0, x_unused, y0);
  view.worldToScreen(0.0, 1.0, x_unused, y1);
  const double off = 2.0 / std::abs(static_cast<double>(y1 - y0)); // 2 px, in world units
  const double h = 5.0 - floor;
  struct Want {
    double share;
    const char* says;
  };
  for (const auto& w : {Want{0.5, "1/2 as high as the ball above"},
                        Want{1.0 / 3.0, "1/3 as high as the ball above"},
                        Want{0.75, "3/4 as high as the ball above"}}) {
    const double target = floor + h * w.share;
    const auto seen = drag_to(target + off, false);
    check(seen.share && std::abs(seen.y - target) <= 1e-12 && seen.says.contains(w.says),
          (juce::String("a ball under another lands at ") + w.says).toRawUTF8());
    check(proc.getSetup().balls[static_cast<std::size_t>(b)].init.x0 == 2.0,
          "and stays straight under it");
  }
  // Over it: twice as high (the other then half as high as this one).
  const double twice = floor + 2.0 * h;
  if (twice < 11.0) {
    const auto seen = drag_to(twice - off, false);
    check(seen.share && std::abs(seen.y - twice) <= 1e-12 &&
              seen.says.contains("twice as high as the ball below"),
          "a ball over another lands twice as high");
  }
  // With ⌘: where the hand puts it.
  {
    const double target = floor + 0.5 * h;
    const auto seen = drag_to(target + off, true);
    check(!seen.share && seen.y != target, "with ⌘ held, no share catches the ball");
  }
  // Away from the other's x: no share.
  {
    const auto init = proc.getSetup().balls[static_cast<std::size_t>(b)].init;
    const auto from = view.ballCentre(b);
    const auto by = screen(-1.0, floor + 0.5 * h) - screen(init.x0, init.y0);
    view.mouseDown(mouse.at(from, from));
    view.mouseDrag(mouse.at(from + by * 0.5f, from));
    view.mouseDrag(mouse.at(from + by, from));
    check(!view.proportions().y.found(), "a ball not under another is offered no share");
    view.mouseUp(mouse.at(from + by, from));
  }
}

// A ball's menu (right-click): Set… opens the panel (a click only chooses); a single ball's
// At rest, Back on the ball line and Remove.
void ball_menu() {
  std::printf("-- a ball's menu\n");
  BounceAudioProcessor proc;
  proc.setBallCount(3);
  auto ed = open_editor(proc);
  auto& view = ed->view();
  view.refreshParts();
  auto* panel = find_titled<juce::Component>(view, "Ball information");
  check(panel != nullptr, "the ball panel is there");
  if (panel == nullptr) return;
  const auto single_at = [&](double x) {
    const auto s = proc.getSetup();
    for (std::size_t i = 0; i < s.balls.size(); ++i) {
      if (s.balls[i].single && s.balls[i].init.x0 == x) return static_cast<int>(i);
    }
    return -1;
  };
  view.takeBallOff(0, 2.0, 4.0);
  int b = single_at(2.0);
  view.throwBall(b, 1.0, 2.0);
  view.selectBall(-1);
  const Mouse mouse{view};
  const auto c = view.ballCentre(b);
  view.mouseDown(mouse.at(c, c));
  view.mouseUp(mouse.at(c, c));
  check(view.selectedBall() == b && !panel->isVisible(), "a click on a single ball only chooses it");
  {
    const auto menu = view.ballMenu(b);
    juce::PopupMenu::MenuItemIterator it(menu);
    juce::StringArray items;
    while (it.next()) {
      if (!it.getItem().isSeparator && it.getItem().isEnabled) items.add(it.getItem().text);
    }
    std::printf("editor_check: the menu: %s\n", items.joinIntoString(", ").toRawUTF8());
    check(items == juce::StringArray{juce::String::fromUTF8("Set…"), "At rest", "Back on the ball line", "Remove"},
          "a thrown single ball's menu: Set…, At rest, Back on the ball line, Remove");
  }
  check(view.chooseFromBallMenu(b, 1) && panel->isVisible(), "Set… opens its panel");
  check(view.chooseFromBallMenu(b, 2), "At rest");
  b = single_at(2.0);
  const auto rest = proc.getSetup().balls[static_cast<std::size_t>(b)].init;
  check(rest.vx == 0.0 && rest.vy == 0.0, "the ball is at rest");
  const int line_before = proc.getSetup().line_count;
  check(view.chooseFromBallMenu(b, 3) && proc.getSetup().line_count == line_before + 1 &&
            single_at(2.0) < 0,
        "Back on the ball line: the line has it again");
  view.takeBallOff(0, -2.0, 4.0);
  b = single_at(-2.0);
  const auto count = proc.getSetup().balls.size();
  check(view.chooseFromBallMenu(b, 4) && proc.getSetup().balls.size() == count - 1 &&
            single_at(-2.0) < 0,
        "Remove: the ball is gone");
  // A right-press drags nothing: the ball stays where it is.
  view.takeBallOff(0, 1.0, 4.0);
  b = single_at(1.0);
  const auto at = view.ballCentre(b);
  const auto right = juce::ModifierKeys(juce::ModifierKeys::rightButtonModifier);
  const auto press = [&](juce::Point<float> p) {
    return juce::MouseEvent(mouse.source, p, right, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, &view, &view,
                            juce::Time::getCurrentTime(), at, juce::Time::getCurrentTime(), 1,
                            p != at);
  };
  view.mouseDown(press(at));
  view.mouseDrag(press(at.translated(30.0f, -30.0f)));
  view.mouseUp(press(at.translated(30.0f, -30.0f)));
  juce::PopupMenu::dismissAllActiveMenus();
  run_messages(10);
  const auto still = proc.getSetup().balls[static_cast<std::size_t>(b)].init;
  check(still.x0 == 1.0 && still.y0 == 4.0 && view.selectedBall() == b && !panel->isVisible(),
        "a right-click chooses the ball and moves nothing");
}

// The loop snap (loop_snap.hpp), through the view's own mouse events on Sunflower.
void loop_snaps() {
  std::printf("-- the loop snap\n");
  bounce::plugin::LiveSetup preset;
  for (const auto& e : bounce::plugin::factory_presets()) {
    if (e.name == "Sunflower") {
      bounce::plugin::SetupLoadReport report;
      bounce::plugin::load_preset(e, preset, report);
    }
  }
  BounceAudioProcessor proc;
  proc.loadPreset(preset);
  auto ed = open_editor(proc);
  auto& view = ed->view();
  view.refreshParts();
  const int b = 5;
  const auto want = preset.balls[static_cast<std::size_t>(b)].init;
  auto source = juce::Desktop::getInstance().getMainMouseSource();
  const auto ev = [&](juce::Point<float> p, juce::Point<float> down, bool cmd = false) {
    const juce::ModifierKeys mods(juce::ModifierKeys::leftButtonModifier |
                                  (cmd ? juce::ModifierKeys::commandModifier : 0));
    return juce::MouseEvent(source, p, mods, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, &view, &view,
                            juce::Time::getCurrentTime(), down, juce::Time::getCurrentTime(), 1,
                            p != down);
  };
  const auto bits = [](double x, double y) {
    return std::bit_cast<std::uint64_t>(x) == std::bit_cast<std::uint64_t>(y);
  };
  const auto ball = [&] {
    view.handOverSetup();
    return proc.getSetup().balls[static_cast<std::size_t>(b)].init;
  };
  // The throw thrown off its arch, then its head dragged back to within a few pixels of
  // where the arch's head stands (the arrow: 0.25 s of the throw).
  view.throwBall(b, want.vx - 1.0, 0.8);
  float x0 = 0.0f, y0 = 0.0f, x1 = 0.0f, y1 = 0.0f;
  view.worldToScreen(0.0, 0.0, x0, y0);
  view.worldToScreen(1.0, 0.0, x1, y1);
  const float px = (x1 - x0) * static_cast<float>(bounce::plugin::kThrowArrowSeconds);
  const auto arch = view.ballCentre(b) + juce::Point<float>(static_cast<float>(want.vx) * px, 0.0f);
  const auto down = view.throwHead(b);
  view.mouseDown(ev(down, down));
  // 1. Both values free (5 px off level, past the level snap): 5.8 px from the arch.
  view.mouseDrag(ev(arch + juce::Point<float>(-3.0f, 5.0f), down));
  auto got = ball();
  const auto snap = view.loopSnap();
  std::printf("editor_check: the head 5.8 px off the arch: vx %.12g (the preset's %.12g), vy %.3g; "
              "snap found %d, %d hits, %.2f px; the paper says \"%s\"; status \"%s\"\n",
              got.vx, want.vx, got.vy, snap.found, snap.loop_hits, snap.distance_px,
              view.loopLabel().toRawUTF8(), view.statusText().toRawUTF8());
  check(snap.found && snap.loop_hits == 2 && std::abs(got.vx - want.vx) < 1e-9 &&
            bits(got.vy, 0.0),
        "a throw dragged a few pixels off its arch snaps onto it: level, the arch's speed");
  check(view.loopLabel() == "a loop of 2 hits, every 8 beats" &&
            view.statusText().contains("caught by the loop") && view.pathShown() &&
            view.pathShown()->closed(),
        "the path closes: the paper names the loop, the status line says it is caught");
  // 2. The hand moves on, 7 px past the arch: still held.
  view.mouseDrag(ev(arch + juce::Point<float>(7.0f, 2.0f), down));
  const auto held = ball();
  check(view.loopSnap().found && view.loopSnap().held && bits(held.vx, got.vx) &&
            bits(held.vy, 0.0),
        "held as the hand moves on (7 px past it): the same throw bit for bit");
  // 3. The same hand with the command key: where the hand is, no loop.
  view.mouseDrag(ev(arch + juce::Point<float>(7.0f, 2.0f), down, true));
  const auto freed = ball();
  std::printf("editor_check: with the command key: vx %.6g, vy %.6g; snap found %d; the paper "
              "says \"%s\"\n", freed.vx, freed.vy, view.loopSnap().found,
              view.loopLabel().toRawUTF8());
  check(!view.loopSnap().found && std::abs(freed.vx - (want.vx + 7.0 / px)) < 0.02 &&
            freed.vy < -0.05 && view.loopLabel().isEmpty(),
        "with the command key the throw goes where the hand is: no snap, an open path");
  // 4. Let go on the arch again (level by the level snap, the speed by the loop).
  view.mouseDrag(ev(arch + juce::Point<float>(4.0f, 1.0f), down));
  view.mouseUp(ev(arch + juce::Point<float>(4.0f, 1.0f), down));
  const auto let_go = proc.getSetup().balls[static_cast<std::size_t>(b)].init;
  check(std::abs(let_go.vx - want.vx) < 1e-9 && bits(let_go.vy, 0.0) && !view.loopSnap().found,
        "let go on the arch: the setup holds the arch's throw; the snap ends with the drag");
  // 5. The ball dragged by its place, 5 px up from where its arch closes (on the centre, by
  //    its peers): back on the height.
  const auto c = view.ballCentre(b);
  view.mouseDown(ev(c, c));
  view.mouseDrag(ev(c + juce::Point<float>(0.0f, -30.0f), c));
  const auto away = ball();
  view.mouseDrag(ev(c + juce::Point<float>(1.0f, -5.0f), c));
  const auto back = ball();
  std::printf("editor_check: its place 30 px up: y %.6g (the arch's %.6g); 5 px up: y %.12g, "
              "status \"%s\"\n", away.y0, want.y0, back.y0, view.statusText().toRawUTF8());
  check(view.loopSnap().found && std::abs(back.y0 - want.y0) < 1e-9 && bits(back.x0, want.x0) &&
            view.statusText().contains("caught by a loop of 2 hits"),
        "a thrown ball dragged by its place lands where its arch closes, and the status says so");
  view.mouseUp(ev(c, c));
}

// The loop snap of a ball at rest (loop_snap.hpp), through the view's own mouse events on
// Rain: a ball taken off the ball line and dragged by its place.
void resting_loop_snaps() {
  std::printf("-- the loop snap, a ball at rest\n");
  bounce::plugin::LiveSetup preset;
  for (const auto& e : bounce::plugin::factory_presets()) {
    if (e.name == "Rain") {
      bounce::plugin::SetupLoadReport report;
      bounce::plugin::load_preset(e, preset, report);
    }
  }
  // One ball off the line, at rest, a unit from a line of places it loops from in 3 hits
  // (through (-0.4519, 5.5002): tests/plugin/test_loop_snap.cpp).
  int b = -1;
  check(bounce::plugin::take_off_line(preset, 0, {-1.5, 5.3}, b) ==
            bounce::plugin::BallEditResult::Done,
        "a ball taken off Rain's ball line");
  BounceAudioProcessor proc;
  proc.loadPreset(preset);
  auto ed = open_editor(proc);
  auto& view = ed->view();
  view.refreshParts();
  auto source = juce::Desktop::getInstance().getMainMouseSource();
  const auto ev = [&](juce::Point<float> p, juce::Point<float> down, bool cmd = false) {
    const juce::ModifierKeys mods(juce::ModifierKeys::leftButtonModifier |
                                  (cmd ? juce::ModifierKeys::commandModifier : 0));
    return juce::MouseEvent(source, p, mods, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, &view, &view,
                            juce::Time::getCurrentTime(), down, juce::Time::getCurrentTime(), 1,
                            p != down);
  };
  const auto ball = [&] {
    view.handOverSetup();
    return proc.getSetup().balls[static_cast<std::size_t>(b)].init;
  };
  float x0 = 0.0f, y0 = 0.0f, x1 = 0.0f, y1 = 0.0f;
  view.worldToScreen(0.0, 0.0, x0, y0);
  view.worldToScreen(1.0, 1.0, x1, y1);
  // The hand brought to `px` pixels (across, down) from world place (wx, wy): the ball moves
  // by the hand's motion from where it was grabbed.
  const auto c = view.ballCentre(b);
  const auto hand_at = [&](double wx, double wy, juce::Point<float> px) {
    float sx = 0.0f, sy = 0.0f, bx = 0.0f, by = 0.0f;
    view.worldToScreen(wx, wy, sx, sy);
    view.worldToScreen(-1.5, 5.3, bx, by);
    return c + juce::Point<float>(sx - bx, sy - by) + px;
  };
  view.mouseDown(ev(c, c));
  // 1. 4 px beside the line: on it.
  view.mouseDrag(ev(hand_at(-0.4519, 5.5002, {4.0f, 0.0f}), c));
  const auto got = ball();
  const auto snap = view.loopSnap();
  auto there = proc.getSetup();
  int hits = 0;
  const bool holds = bounce::plugin::loop_holds(there, b, view.playGravity(), 32,
                                                bounce::plugin::kMaxLoopHits, &hits);
  std::printf("editor_check: a ball at rest 4 px beside a line of places: (%.9f, %.9f), at rest "
              "%d; snap found %d, %d hits, on a line %d, %.2f px; the loop holds %d (%d hits); "
              "the paper says \"%s\"; status \"%s\"\n",
              got.x0, got.y0, got.vx == 0.0 && got.vy == 0.0, snap.found, snap.loop_hits,
              snap.on_line, snap.distance_px, holds, hits, view.loopLabel().toRawUTF8(),
              view.statusText().toRawUTF8());
  check(snap.found && snap.loop_hits == 3 && snap.on_line && snap.distance_px > 1.0 &&
            snap.distance_px < 6.0 && got.vx == 0.0 && got.vy == 0.0,
        "a ball at rest dragged a few pixels beside a line of places that loop lands on it");
  check(holds && hits == 3, "from there the ball plays a loop of 3 hits that holds");
  check(view.loopLabel().startsWith("a loop of 3 hits, every ") &&
            view.statusText().contains("caught by a loop of 3 hits") &&
            view.pathShown() && view.pathShown()->closed(),
        "the path closes: the paper names the loop, the status line says it is caught");
  // 2. The hand moves on along the line, 2 px beside it: the ball slides along it.
  view.mouseDrag(ev(hand_at(got.x0, got.y0, {2.0f, -6.0f}), c));
  const auto slid = ball();
  check(view.loopSnap().found && view.loopSnap().held && view.loopSnap().loop_hits == 3 &&
            slid.y0 > got.y0 && view.pathShown() &&
            view.pathShown()->closed(),
        "held as the hand moves on along the line: the ball slides to the place nearest it");
  // 3. The same hand with the command key: where the hand is, no loop.
  view.mouseDrag(ev(hand_at(got.x0, got.y0, {2.0f, -6.0f}), c, true));
  const auto freed = ball();
  check(!view.loopSnap().found && view.loopLabel().isEmpty() &&
            std::abs(freed.x0 - (got.x0 + 2.0 / static_cast<double>(x1 - x0))) < 1e-3,
        "with the command key the ball goes where the hand is: no snap, an open path");
  // 4. Far from every line (the nearest are 60 px away): where the hand is.
  view.mouseDrag(ev(hand_at(-1.3, 5.5, {0.0f, 0.0f}), c));
  const auto far = ball();
  check(!view.loopSnap().found && std::abs(far.x0 + 1.3) < 1e-3 && std::abs(far.y0 - 5.5) < 1e-3,
        "far from every line of places nothing pulls the ball");
  // 5. Let go on the line again: the setup holds the place.
  view.mouseDrag(ev(hand_at(-0.4519, 5.5002, {-3.0f, 1.0f}), c));
  const auto on = ball();
  view.mouseUp(ev(hand_at(-0.4519, 5.5002, {-3.0f, 1.0f}), c));
  const auto let_go = proc.getSetup().balls[static_cast<std::size_t>(b)].init;
  check(std::bit_cast<std::uint64_t>(let_go.x0) == std::bit_cast<std::uint64_t>(on.x0) &&
            std::bit_cast<std::uint64_t>(let_go.y0) == std::bit_cast<std::uint64_t>(on.y0) &&
            bounce::plugin::loop_holds(proc.getSetup(), b, view.playGravity()) &&
            !view.loopSnap().found,
        "let go on the line: the setup holds a place that loops; the snap ends with the drag");
}

// The same on the Parabola shape: dropped at the right, the ball flies over in one arch to the
// left, rises straight up there and comes back the same way, 4 hits a loop. By its place on the
// paper, then by the ball panel's Position Y.
void over_and_up_loop_snaps() {
  std::printf("-- the loop snap, a ball at rest on the Parabola\n");
  using namespace bounce::plugin;
  auto preset = make_default_live_setup();
  int b = -1;
  check(apply_line_shape(preset, LineShape::Parabola, 0) == ShapeResult::Done &&
            take_off_line(preset, 0, {3.2, 5.6}, b) == BallEditResult::Done,
        "the Parabola shape, its ball taken off the line");
  BounceAudioProcessor proc;
  proc.loadPreset(preset);
  auto ed = open_editor(proc);
  auto& view = ed->view();
  view.refreshParts();
  auto source = juce::Desktop::getInstance().getMainMouseSource();
  const auto ev = [&](juce::Component& c, juce::Point<float> p, juce::Point<float> down) {
    return juce::MouseEvent(source, p, juce::ModifierKeys(juce::ModifierKeys::leftButtonModifier),
                            0.0f, 0.0f, 0.0f, 0.0f, 0.0f, &c, &c, juce::Time::getCurrentTime(), down,
                            juce::Time::getCurrentTime(), 1, p != down);
  };
  const auto ball = [&] {
    view.handOverSetup();
    return proc.getSetup().balls[static_cast<std::size_t>(b)].init;
  };
  // 1. The place at x = 2.4 (y = 4.3245: tests/plugin/test_loop_snap.cpp), the hand 4 px above.
  const auto c = view.ballCentre(b);
  const auto hand_at = [&](double wx, double wy, juce::Point<float> px) {
    float sx = 0.0f, sy = 0.0f, bx = 0.0f, by = 0.0f;
    view.worldToScreen(wx, wy, sx, sy);
    view.worldToScreen(3.2, 5.6, bx, by);
    return c + juce::Point<float>(sx - bx, sy - by) + px;
  };
  const double y = 4.3245;
  view.mouseDown(ev(view, c, c));
  view.mouseDrag(ev(view, hand_at(2.4, y, {0.0f, -4.0f}), c));
  const auto got = ball();
  const auto snap = view.loopSnap();
  int hits = 0;
  const bool holds = loop_holds(proc.getSetup(), b, view.playGravity(), 32, kMaxLoopHits, &hits);
  std::printf("editor_check: a ball at rest 4 px above the Parabola's line of places: (%.9f, %.9f); "
              "snap found %d, %d hits, on a line %d, %.2f px; the loop holds %d (%d hits); the paper "
              "says \"%s\"; status \"%s\"\n",
              got.x0, got.y0, snap.found, snap.loop_hits, snap.on_line, snap.distance_px, holds, hits,
              view.loopLabel().toRawUTF8(), view.statusText().toRawUTF8());
  check(snap.found && snap.loop_hits == 4 && snap.on_line && snap.distance_px < 6.0 &&
            got.vx == 0.0 && got.vy == 0.0 && holds && hits == 4,
        "dragged near the place it loops from, it lands there, and the loop of 4 hits holds");
  check(view.loopLabel().startsWith("a loop of 4 hits, every ") &&
            view.statusText().contains("caught by a loop of 4 hits") && view.pathShown() &&
            view.pathShown()->closed(),
        "the paper says a loop of 4 hits, and the status line that it is caught");
  // 2. The hand moves on, 40 px outward: the ball slides along the line.
  bool slid = true;
  double x = got.x0;
  for (int k = 1; k <= 40; ++k) {
    const auto now = ball();
    view.mouseDrag(ev(view, hand_at(now.x0, now.y0, {1.0f, -1.0f}), c));
    const auto next = ball();
    slid = slid && view.loopSnap().held && view.loopSnap().loop_hits == 4 && next.x0 > now.x0;
    x = next.x0;
  }
  std::printf("editor_check: slid along it from x %.4f to %.4f\n", got.x0, x);
  check(slid && x > got.x0 + 0.1, "held as the hand moves on: the ball slides along the line of places");
  view.mouseUp(ev(view, c, c));
  const auto placed = proc.getSetup();
  check(loop_holds(placed, b, view.playGravity(), 32, kMaxLoopHits, &hits) && hits == 4,
        "let go: the setup holds a place that loops in 4 hits");
  // 3. Its Position Y in the ball panel, dragged off it and back.
  view.openBallPanel(b);
  view.refreshParts();
  auto* panel = find_titled<juce::Component>(view, "Ball information");
  auto* field = panel != nullptr ? find_titled<juce::Label>(*panel, "Position Y") : nullptr;
  check(field != nullptr, "the panel's Position Y is there");
  if (field == nullptr) return;
  // (As a juce::Component's, where these are public.)
  juce::Component& number = *field;
  const double on = ball().y0;
  const juce::Point<float> press(30.0f, 11.0f);
  number.mouseDown(ev(number, press, press));
  number.mouseDrag(ev(number, press.translated(0.0f, -20.0f), press));
  const auto off = view.ballPanelStatus();
  number.mouseDrag(ev(number, press.translated(0.0f, -4.0f), press));
  const auto words = view.ballPanelStatus();
  std::printf("editor_check: Position Y dragged 20 px up then back to 4: the panel says \"%s\", then "
              "\"%s\"; y %.9f (it was %.9f)\n",
              off.toRawUTF8(), words.toRawUTF8(), ball().y0, on);
  check(off == "Single" && words == "loop of 4 hits" && std::abs(ball().y0 - on) < 1e-9 &&
            view.loopLabel().startsWith("a loop of 4 hits, every "),
        "the panel's Position Y catches it too, and the panel says loop of 4 hits");
  number.mouseUp(ev(number, press.translated(0.0f, -4.0f), press));
}

// The ball panel's fields dragged (field_snap.hpp), through each field's own mouse events, as
// JUCE sends them.
void field_drags() {
  std::printf("-- the ball panel's fields, dragged\n");
  using namespace bounce::plugin;
  const auto factory = [](const char* name) {
    LiveSetup s;
    for (const auto& e : factory_presets()) {
      if (e.name == name) {
        SetupLoadReport report;
        load_preset(e, s, report);
      }
    }
    return s;
  };
  auto source = juce::Desktop::getInstance().getMainMouseSource();
  const juce::Point<float> press(30.0f, 11.0f);
  const auto ev = [&](juce::Component& c, float up, bool cmd = false) {
    const juce::ModifierKeys mods(juce::ModifierKeys::leftButtonModifier |
                                  (cmd ? juce::ModifierKeys::commandModifier : 0));
    return juce::MouseEvent(source, press.translated(0.0f, -up), mods, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f,
                            &c, &c, juce::Time::getCurrentTime(), press, juce::Time::getCurrentTime(),
                            1, std::abs(up) >= 4.0f);
  };
  // (A juce::Component's, where these are public.)
  const auto mouseDown = [&](juce::Component& c, float up) { c.mouseDown(ev(c, up)); };
  const auto mouseDrag = [&](juce::Component& c, float up, bool cmd = false) { c.mouseDrag(ev(c, up, cmd)); };
  const auto mouseUp = [&](juce::Component& c, float up) { c.mouseUp(ev(c, up)); };
  const auto bits = [](double x, double y) {
    return std::bit_cast<std::uint64_t>(x) == std::bit_cast<std::uint64_t>(y);
  };
  {
    // Sunflower's ball 6, its speed typed off its arch, then Speed X alone dragged back.
    const auto preset = factory("Sunflower");
    const int b = 5;
    const double want = preset.balls[static_cast<std::size_t>(b)].init.vx;
    BounceAudioProcessor proc;
    proc.loadPreset(preset);
    auto ed = open_editor(proc);
    auto& view = ed->view();
    view.refreshParts();
    view.openBallPanel(b);
    auto* panel = find_titled<juce::Component>(view, "Ball information");
    auto* speed = find_titled<juce::Label>(*panel, "Speed X");
    auto* units = find_titled<juce::ComboBox>(*panel, "Speed units");
    auto* shift = find_titled<juce::Label>(*panel, "Time shift");
    auto* gravity = find_titled<juce::Label>(*panel, "Ball gravity");
    check(panel && speed && units && shift && gravity, "the panel's fields are there");
    if (!(panel && speed && units && shift && gravity)) return;
    const auto ball = [&] {
      view.handOverSetup();
      return proc.getSetup().balls[static_cast<std::size_t>(b)];
    };
    const double rate = field_rate(BallField::Vx);
    view.throwBall(b, want - 30.0 * rate, 0.0);
    const auto typed = ball().init.vx;
    mouseDown(*speed, 0.0f);
    mouseDrag(*speed, 3.0f);
    check(bits(ball().init.vx, typed), "a press that wobbles 3 px changes nothing");
    mouseDrag(*speed, 15.0f);
    const auto open = ball().init;
    check(!view.fieldSnap().found && std::abs(open.vx - (typed + 15.0 * rate)) < rate &&
              view.loopLabel().isEmpty() && view.ballPanelStatus() == "Single",
          "dragged 15 px up: the speed follows the hand, nothing is caught");
    mouseDrag(*speed, 27.0f);
    const auto got = ball().init;
    std::printf("editor_check: Speed X dragged to 3 px off the arch: vx %.12g (the preset's %.12g); "
                "the panel says \"%s\", the field \"%s\", the paper \"%s\"\n",
                got.vx, want, view.ballPanelStatus().toRawUTF8(), speed->getText().toRawUTF8(),
                view.loopLabel().toRawUTF8());
    check(view.fieldSnap().found && std::abs(got.vx - want) < 1e-9 && bits(got.vy, 0.0),
          "Speed X alone, dragged near Sunflower's throw, lands on it");
    check(view.ballPanelStatus() == "loop of 2 hits" &&
              view.loopLabel() == "a loop of 2 hits, every 8 beats" && view.pathShown() &&
              view.pathShown()->closed(),
          "the panel names the loop, and the paper's path closes");
    mouseDrag(*speed, 37.0f);
    check(view.fieldSnap().held && bits(ball().init.vx, got.vx), "held as the hand moves on, 7 px past it");
    mouseDrag(*speed, 37.0f, true);
    check(!view.fieldSnap().found && std::abs(ball().init.vx - (want + 7.0 * rate)) < rate &&
              view.loopLabel().isEmpty(),
          "with the command key the speed is the hand's: nothing caught, an open path");
    view.modifierKeysChanged(juce::ModifierKeys(juce::ModifierKeys::leftButtonModifier));
    mouseDrag(*speed, 32.0f);
    check(view.fieldSnap().found && std::abs(ball().init.vx - want) < 1e-9, "let go of the key: caught again");
    mouseUp(*speed, 32.0f);
    check(!view.setupPending() && std::abs(proc.getSetup().balls[static_cast<std::size_t>(b)].init.vx - want) < 1e-9 &&
              !view.fieldSnap().found && !speed->isBeingEdited(),
          "let go on it: the setup holds the throw, and no text editor opens");
    // Typing never snaps. (A click that types: through the window, below.)
    units->setSelectedId(2, juce::sendNotificationSync);
    const double near = std::round((want + 0.03) / 15.0 * 1000.0) / 1000.0;
    speed->setText(juce::String(near), juce::sendNotificationSync);
    check(std::abs(ball().init.vx - want) > 1e-3, "a typed speed beside the throw stays as typed");
    // The ball back on its arch, then its time shift: a third of its loop of 8 beats.
    view.throwBall(b, want, 0.0);
    const auto start = ball().motion.shift_beats;
    const auto up = static_cast<float>((8.0 / 3.0 - start) / field_rate(BallField::Shift));
    mouseDown(*shift, 0.0f);
    mouseDrag(*shift, 10.0f);
    mouseDrag(*shift, up + 3.0f);
    const double third = ball().motion.shift_beats;
    std::printf("editor_check: Time shift dragged from %.6g to %.15g; the panel says \"%s\"\n", start,
                third, view.ballPanelStatus().toRawUTF8());
    check(std::abs(third - 8.0 / 3.0) < 1e-9 && view.ballPanelStatus() == "1/3 loop later",
          "Time shift catches a third of the ball's loop, and says so");
    mouseUp(*shift, up + 3.0f);
    // Its gravity, off and back: the path closes where it was.
    mouseDown(*gravity, 0.0f);
    mouseDrag(*gravity, 25.0f);
    const auto heavy = ball().motion.gravity;
    check(heavy > view.playGravity() * 1.2 && view.loopLabel().isEmpty(), "Ball gravity alone opens a thrown loop");
    mouseDrag(*gravity, 4.0f);
    check(std::abs(ball().motion.gravity - view.playGravity()) < 1e-9 &&
              view.ballPanelStatus() == "loop of 2 hits",
          "and catches the gravity at which it closes");
    // Play while a field is held: the drag ends there.
    proc.play();
    view.refreshParts();
    const auto before = proc.getSetup().balls[static_cast<std::size_t>(b)].motion.gravity;
    mouseDrag(*gravity, 60.0f);
    check(bits(proc.getSetup().balls[static_cast<std::size_t>(b)].motion.gravity, before) &&
              !view.setupPending(),
          "Play ends a field's drag: nothing can be dragged in play");
    mouseUp(*gravity, 60.0f);
  }
  {
    // Pendulum's first ball hangs over the centre: 3 : 2 with the main pulse at 9/4 of its
    // gravity, still on its ball line; Position Y takes it off.
    BounceAudioProcessor proc;
    proc.loadPreset(factory("Pendulum"));
    auto ed = open_editor(proc);
    auto& view = ed->view();
    view.refreshParts();
    view.openBallPanel(0);
    auto* panel = find_titled<juce::Component>(view, "Ball information");
    auto* gravity = find_titled<juce::Label>(*panel, "Ball gravity");
    auto* y = find_titled<juce::Label>(*panel, "Position Y");
    const double g = view.playGravity();
    const auto up = static_cast<float>(std::log(2.25) / std::log(1.01));
    mouseDown(*gravity, 0.0f);
    mouseDrag(*gravity, 30.0f);
    const auto none = view.ballPanelStatus();
    mouseDrag(*gravity, up - 4.0f);
    const auto words = view.ballPanelStatus();
    mouseUp(*gravity, up - 4.0f);
    const auto s = proc.getSetup();
    std::printf("editor_check: Ball gravity dragged from %.6g to %.12g; the panel says \"%s\", then \"%s\"; "
                "the paper \"%s\"\n", g, s.balls[0].motion.gravity, none.toRawUTF8(), words.toRawUTF8(),
                view.loopLabel().toRawUTF8());
    check(none == "On line" && words == "3 : 2 with the main pulse" && !s.balls[0].single &&
              std::abs(s.balls[0].motion.gravity / (2.25 * g) - 1.0) < 1e-12,
          "Ball gravity catches 3 : 2 with the main pulse; the ball stays on its line");
    const auto at = panel->getPosition();
    const int others = s.line_count;
    const double y0 = s.balls[0].init.y0;
    mouseDown(*y, 0.0f);
    mouseDrag(*y, 40.0f);
    const int b = view.selectedBall();
    view.handOverSetup();
    auto moved = proc.getSetup();
    check(b >= 0 && moved.balls[static_cast<std::size_t>(b)].single && moved.line_count == others - 1 &&
              std::abs(moved.balls[static_cast<std::size_t>(b)].init.y0 - (y0 + 0.5)) < 0.011,
          "Position Y dragged takes the ball off its line, and moves it");
    mouseDrag(*y, 80.0f);
    view.handOverSetup();
    moved = proc.getSetup();
    check(view.selectedBall() == b && panel->getPosition() == at && moved.line_count == others - 1 &&
              std::abs(moved.balls[static_cast<std::size_t>(b)].init.y0 - (y0 + 1.0)) < 0.011,
          "the same drag goes on with the freed ball, the panel still under the hand");
    mouseUp(*y, 80.0f);
  }
  {
    // The same through the window, as the mouse's events come from macOS: Speed X dragged onto
    // Sunflower's throw and let go, then clicked: typed.
    const auto preset = factory("Sunflower");
    const int b = 5;
    const double want = preset.balls[static_cast<std::size_t>(b)].init.vx;
    BounceAudioProcessor proc;
    proc.loadPreset(preset);
    auto ed = open_editor(proc);
    auto& view = ed->view();
    TopWindow window(*ed);
    if (!window.onScreen()) {
      std::printf("editor_check: the window is not on screen: no field dragged through it\n");
      return;
    }
    view.refreshParts();
    view.throwBall(b, want - 30.0 * field_rate(BallField::Vx), 0.0);
    view.openBallPanel(b);
    view.refreshParts();
    auto* panel = find_titled<juce::Component>(view, "Ball information");
    auto* speed = find_titled<juce::Label>(*panel, "Speed X");
    const auto at = view.getLocalPoint(speed, juce::Point<float>(30.5f, 11.5f));
    window.drag(at, at.translated(0.0f, -32.0f));
    const double vx = proc.getSetup().balls[static_cast<std::size_t>(b)].init.vx;
    std::printf("editor_check: through the window, Speed X dragged 32 px up: vx %.12g; the panel says \"%s\"\n",
                vx, view.ballPanelStatus().toRawUTF8());
    check(std::abs(vx - want) < 1e-9 && !speed->isBeingEdited() && panel->isVisible(),
          "through the window: Speed X dragged lands on Sunflower's throw");
    window.clicks(at, 1);
    check(speed->isBeingEdited(), "through the window: a click on the field types");
    speed->hideEditor(true);
  }
}

// The editor as its window keeps it: one image, painted again only where the editor asks (every
// repaint of it or of anything in it, as its window's peer would get them), on a screen of
// `display` device px per px. stale() compares it with the same moment painted whole.
class KeptWindow {
public:
  KeptWindow(BounceAudioProcessorEditor& ed, double display) : ed_(ed), display_(display) {
    ed_.inkCanvas().setFixedDensity(
        bounce::plugin::InkCanvas::densityFor(display_ * ed_.viewScale()));
    kept_ = blank();
    fresh_ = blank();
    ed_.setVisible(true); // a component not visible asks for nothing
    ed_.setCachedComponentImage(new Asked(asked_)); // the editor owns it
    asked_.add(ed_.getLocalBounds());
  }
  ~KeptWindow() { ed_.setCachedComponentImage(nullptr); }

  void paintAsked() {
    juce::RectangleList<int> px; // whole device pixels, rounded outward, as a window does
    for (const auto& r : asked_) {
      px.add((r.toDouble() * display_).getSmallestIntegerContainer().getIntersection(kept_.getBounds()));
    }
    asked_.clear();
    if (!px.isEmpty()) {
      paint(kept_, &px);
    }
  }
  // Pixels of the paper (and what is drawn over it) where the window kept something else than
  // a full redraw shows now; `where`, their bounds in the view's px. The same moment drawn
  // through another clip rounds differently: by up to 2 of 255 a channel; by up to 30 seen on a
  // few pixels where macOS shrinks the ink's image (a window under 1x on a 1x display); and on
  // the paper's very edge, which may cut a device pixel in two (left out).
  int stale(juce::Rectangle<int>& where) {
    paint(fresh_, nullptr);
    const auto paper = (ed_.getLocalArea(&ed_.view(), ed_.inkCanvas().getBounds()).toDouble() * display_)
                           .getSmallestIntegerContainer()
                           .getIntersection(kept_.getBounds())
                           .reduced(2);
    const int rounding = display_ * ed_.viewScale() < 1.0 ? 48 : 2;
    const juce::Image::BitmapData a(kept_, juce::Image::BitmapData::readOnly);
    const juce::Image::BitmapData b(fresh_, juce::Image::BitmapData::readOnly);
    int n = 0;
    juce::Rectangle<int> box;
    for (int y = paper.getY(); y < paper.getBottom(); ++y) {
      const auto* p = a.getPixelPointer(paper.getX(), y);
      const auto* q = b.getPixelPointer(paper.getX(), y);
      for (int x = paper.getX(); x < paper.getRight(); ++x, p += a.pixelStride, q += b.pixelStride) {
        int off = 0;
        for (int c = 0; c < a.pixelStride; ++c) {
          off = std::max(off, std::abs(static_cast<int>(p[c]) - static_cast<int>(q[c])));
        }
        if (off > rounding) {
          box = n == 0 ? juce::Rectangle<int>(x, y, 1, 1) : box.getUnion({x, y, 1, 1});
          ++n;
        }
      }
    }
    where = ed_.view().getLocalArea(&ed_, (box.toDouble() / display_).getSmallestIntegerContainer());
    return n;
  }

private:
  struct Asked final : juce::CachedComponentImage {
    explicit Asked(juce::RectangleList<int>& list) : list_(list) {}
    void paint(juce::Graphics&) override {}
    bool invalidateAll() override {
      list_.add({0, 0, 1 << 14, 1 << 14}); // cut to the window when painted
      return true;
    }
    bool invalidate(const juce::Rectangle<int>& r) override {
      list_.add(r);
      return true;
    }
    void releaseResources() override {}
    juce::RectangleList<int>& list_;
  };
  juce::Image blank() const {
    return {juce::Image::ARGB, static_cast<int>(std::lround(ed_.getWidth() * display_)),
            static_cast<int>(std::lround(ed_.getHeight() * display_)), true, juce::NativeImageType()};
  }
  void paint(juce::Image& into, const juce::RectangleList<int>* only) {
    juce::Graphics g(into);
    if (only != nullptr) {
      g.reduceClipRegion(*only);
    }
    g.addTransform(juce::AffineTransform::scale(static_cast<float>(display_)));
    ed_.paintEntireComponent(g, true);
  }

  BounceAudioProcessorEditor& ed_;
  double display_;
  juce::RectangleList<int> asked_;
  juce::Image kept_, fresh_;
};

// Playing, a frame repaints only where something moved: nothing of an earlier frame may stay on
// the paper. Each setup plays in a KeptWindow: the display's frames at 60 Hz, the editor's timer
// (which also reads the balls' places) every other one, the audio moving on between a frame and
// the timer; what is kept is compared with a full redraw of the same moment.
void nothing_left_behind() {
  std::printf("-- playing with partial repaints: nothing of an earlier frame stays\n");
  using namespace bounce::plugin;
  struct Case {
    const char* name;
    double x = 2.4, y = 5.6, vx = 0.0, vy = 0.0; // the single ball
    double scale = 1.0, display = 1.0;
    bool selected = true;
    bool dark = false;
    bool focused = false;
    int line_balls = 0;
    bool acts = false; // another ball chosen, the host's position moved, Stop, Play, none chosen
  };
  const Case cases[] = {
      {.name = "at rest, dropped: up and down"},
      {.name = "the same, not chosen", .selected = false},
      {.name = "the same, the keyboard on the balls", .focused = true},
      {.name = "window 0.75x", .scale = 0.75},
      {.name = "window 1.25x", .scale = 1.25},
      {.name = "window 1.5x", .scale = 1.5},
      {.name = "window 2x", .scale = 2.0},
      {.name = "display 1.25x", .display = 1.25},
      {.name = "display 1.5x", .display = 1.5},
      {.name = "display 2x", .display = 2.0},
      {.name = "display 2x, window 1.25x", .scale = 1.25, .display = 2.0},
      {.name = "display 2x, window dragged to 1.137x", .scale = 1.137, .display = 2.0},
      {.name = "dark paper", .dark = true},
      {.name = "thrown level: arches", .x = -2.0, .y = 5.0, .vx = 2.5},
      {.name = "fast: thrown up and across", .x = -4.0, .y = 3.0, .vx = 9.0, .vy = 14.0},
      {.name = "over the top edge and back", .x = 2.4, .y = 7.5, .vy = 5.0},
      {.name = "out over the left edge", .x = -6.0, .y = 5.0, .vx = -5.0, .vy = 3.0},
      {.name = "out over the right edge", .x = 6.0, .y = 5.0, .vx = 5.0, .vy = 3.0},
      {.name = "99 others playing", .line_balls = 99},
      {.name = "another chosen, seeking, Stop, Play, none chosen", .line_balls = 4, .acts = true},
  };
  constexpr int kBlock = 160; // 48 kHz: 5 a frame
  constexpr double kRate = 48000.0;
  int worst_case = 0;
  for (const auto& c : cases) {
    BounceAudioProcessor proc;
    FakePlayHead head;
    ViewPrefs prefs = proc.viewPrefs();
    prefs.scale = c.scale;
    proc.setViewPrefs(prefs);
    LiveSetup s = proc.getSetup();
    s.line_count = c.line_balls;
    s.balls.assign(static_cast<std::size_t>(c.line_balls), {}); // placed by setSetup()
    LiveBallSpec ball;
    ball.single = true;
    ball.init.x0 = c.x;
    ball.init.y0 = c.y;
    ball.init.vx = c.vx;
    ball.init.vy = c.vy;
    s.balls.push_back(ball);
    proc.setSetup(s);
    if (c.acts) {
      head.info.setBpm(120.0);
      head.info.setPpqPosition(0.0);
      head.info.setTimeSignature(juce::AudioPlayHead::TimeSignature{4, 4});
      head.info.setIsPlaying(true);
      proc.setPlayHead(&head);
    }
    proc.prepareToPlay(kRate, kBlock);
    auto ed = open_editor(proc);
    auto& view = ed->view();
    if (c.dark) {
      ed->inkCanvas().setPaper(ink::Paper::Dark);
    }
    std::unique_ptr<TopWindow> top;
    if (c.focused) {
      top = std::make_unique<TopWindow>(*ed);
    }
    KeptWindow window(*ed, c.display);
    juce::AudioBuffer<float> audio(2, kBlock);
    juce::MidiBuffer midi;
    const auto run = [&](int blocks) {
      for (int i = 0; i < blocks; ++i) {
        audio.clear();
        midi.clear();
        proc.processBlock(audio, midi);
        head.info.setPpqPosition(head.info.getPpqPosition().orFallback(0.0) + kBlock / kRate * 2.0);
      }
    };
    const int b = static_cast<int>(proc.getSetup().balls.size()) - 1;
    view.refreshParts();
    view.selectBall(c.selected ? b : -1);
    if (c.focused) {
      view.ballKeys()->grabKeyboardFocus();
    }
    const bool focus = view.ballKeys()->hasKeyboardFocus(false);
    if (!c.acts) {
      proc.play();
    }
    int bad_frames = 0, compared = 0, worst = 0, played = 0;
    double low = 1.0e9, high = -1.0e9; // how far the ball went, world units
    juce::Rectangle<int> where;
    bool settled = false; // the timer has run since the last act (it shows or hides the handles)
    const int frames = c.acts ? 300 : 120;
    for (int f = 0; f < frames; ++f) {
      if (c.acts && f % 50 == 49) {
        settled = false;
        switch (f / 50) {
        case 0: view.selectBall(1); break;
        case 1: head.info.setPpqPosition(0.5); break; // back, to another moment
        case 2: head.info.setIsPlaying(false); break;
        case 3: head.info.setIsPlaying(true); head.info.setPpqPosition(0.0); break;
        case 4: view.selectBall(-1); break;
        default: break;
        }
      }
      run(4);
      ed->inkFrame(clock_s());
      run(1);
      if (f % 2 == 0) {
        view.refreshParts();
        settled = true;
      }
      if (proc.isPlaying()) {
        ++played;
        const double y = proc.display().poses[static_cast<std::size_t>(b)].pos.y;
        low = std::min(low, y);
        high = std::max(high, y);
      }
      window.paintAsked();
      if (!settled) {
        continue;
      }
      ++compared;
      juce::Rectangle<int> box;
      const int n = window.stale(box);
      bad_frames += n > 0 ? 1 : 0;
      if (n > worst) {
        worst = n;
        where = box;
      }
    }
    std::printf("editor_check: %s%s: %d of %d frames with something stale (%d playing, the ball "
                "from y %.2f to %.2f); worst %d px, within %s\n",
                c.name, c.focused && !focus ? " (NOT focused: no window on screen)" : "", bad_frames,
                compared, played, low, high, worst, where.toString().toRawUTF8());
    check(played > frames / 2 && high - low > 1.0, "it plays, and the ball moves");
    worst_case = std::max(worst_case, worst);
    proc.setPlayHead(nullptr);
  }
  check(worst_case == 0, "what the window keeps is what a full redraw shows, at every frame");
}

int main() {
  juce::ScopedJuceInitialiser_GUI juce_init;
  ball_information();
  ball_lines();
  sizes();
  controls();
  view_state();
  soft_bank_drag(false);
  soft_bank_drag(true);
  controls_tab();
  part_hits();
  drag_handover();
  paint_caches();
  presets();
  editor_diagnostics();
  custom_notes();
  note_guide();
  zone_width();
  zone_notes();
  line_points();
  line_shapes();
  paper_room();
  exact_values();
  proportions();
  real_double_clicks();
  deletable_rings();
  single_balls();
  throw_anchors();
  curve_snaps();
  path_shown();
  height_shares();
  line_removal_and_new_balls();
  ball_menu();
  loop_snaps();
  resting_loop_snaps();
  over_and_up_loop_snaps();
  field_drags();
  nothing_left_behind();
  std::printf("editor_check: %s (%d failed)\n", failures == 0 ? "OK" : "FAILED", failures);
  return failures == 0 ? 0 : 1;
}
