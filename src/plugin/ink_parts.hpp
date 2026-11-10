// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// B5.9: the editor's parts, as mock B (D45; tools/ui-mocks/mocks.js, `mockB` and the parts it
// uses). They replace B2.7's sliders and lists: words for every list, numbers dragged up and
// down for exact values, and drawings that are also controls and show what the balls do (the
// hits the editor already gets, display only: nothing of the MIDI depends on them).
//
// Every part stays on its host parameter: a change is a gesture (begin, values, end), so a
// host records and undoes it as before. The parts read their parameters again at the view's
// timer (30 Hz) and repaint only when what they show changed, or while a hit's mark fades.
//
// Keyboard: words and numbers take the focus (Tab); words move with the arrows, numbers with
// the arrows (Shift: ten steps), Page Up / Down and the wheel; a double-click on a number, or
// Return, lets one type its value. The drawings are the mouse's shortcuts to the same
// parameters and are not on the Tab path.

#include "ink_look.hpp"
#include "note_shape.hpp"
#include "pitch_map.hpp"
#include "tempo.hpp"

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_gui_basics/juce_gui_basics.h>

#include <array>
#include <functional>
#include <memory>
#include <vector>

namespace bounce::plugin {

// The type sizes of the rack (JUCE heights; the mock's CSS sizes × ≈ 1.17).
namespace part_type {
inline constexpr float kBody = 15.0f;   // words, numbers, captions (13 px in the mock)
inline constexpr float kSmall = 13.0f;  // asides, the status line (11 px)
inline constexpr float kTiny = 11.0f;   // a drawing's own labels (9–9.5 px)
inline constexpr float kTitle = 12.0f;  // a panel's title, spaced capitals (10.5 px)
inline constexpr float kBig = 23.0f;    // the fall drawing's value (20 px)
} // namespace part_type

// One hit as the parts show it.
struct PartHit {
  double wall = 0.0;     // seconds on the editor's clock, when the editor got it
  int note = 60;         // the note it played (the mapping in use)
  int velocity = 64;     // its velocity (the note shape in use)
  float strength = 0.0f; // its impact on the velocity rule's scale, 0 … 1 (8 × speed / 127)
  int ball = 0;
  double beat = 0.0;     // beats from the program's start (display only: no host offset)
};

// The latest hits, oldest first. Fixed size; the oldest is dropped.
class HitFeed {
public:
  static constexpr int kCapacity = 512;
  void push(const PartHit& h) noexcept;
  void clear() noexcept { count_ = 0; }
  int size() const noexcept { return count_; }
  const PartHit& operator[](int i) const noexcept; // 0: the oldest kept
  double newestWall() const noexcept;               // −1e300 when empty

private:
  std::array<PartHit, kCapacity> ring_{};
  int head_ = 0; // the next write
  int count_ = 0;
};

// What every part may show besides its own parameters: the view fills it at its timer.
struct PartContext {
  HitFeed hits;
  double now = 0.0; // seconds, the editor's clock
  bool calm = false; // reduced motion: nothing moves on its own
  bool playing = false;
  double bpm = kDefaultTempoBpm; // in use: the host's, else the Tempo parameter
  bool bpm_from_host = false;
  bool lock_active = false;     // Tempo lock on and its reference fall measured
  double gravity = 11.0;        // in use (the locked one while active)
  LockReference fall{};         // the reference fall in the setup (ball line → line at x = 0)
  PitchMap pitch{};             // the mapping in use, sanitized
  int ball_count = 1;           // the balls on the paper
};

// A host parameter, as a part changes it.
class ParamLink {
public:
  explicit ParamLink(juce::RangedAudioParameter& p) : p_(&p) {}
  juce::RangedAudioParameter& param() const noexcept { return *p_; }
  float get() const; // in the parameter's own units (an index for a choice)
  void begin();      // a gesture starts (mouse down)
  void set(float v); // within a gesture: clamped and snapped to the parameter's steps
  void end();        // the gesture ends
  void setOnce(float v); // a whole gesture (a click, a key)
  float min() const { return p_->getNormalisableRange().start; }
  float max() const { return p_->getNormalisableRange().end; }

private:
  juce::RangedAudioParameter* p_;
  bool active_ = false;
};

// The parts' base: the paper's ink and the context. A drawing paints in two layers: what
// stays between ticks (paintStill: drawn once into an image at the screen's density, again
// only after stillChanged(), a new size or density, or enabling) and what moves or lights up
// over it (paintMoving, at every repaint). Words, numbers and captions paint as they are.
class InkPart : public juce::Component {
public:
  InkPart(const InkLookAndFeel& look, const PartContext& ctx);
  // The view's timer: read again what is shown; repaint if it changed.
  virtual void refresh() {}
  void paint(juce::Graphics& g) override;
  void enablementChanged() override { stillChanged(); }

protected:
  virtual void paintStill(juce::Graphics&) {}
  virtual void paintMoving(juce::Graphics&) {}
  void stillChanged() { still_ = juce::Image(); }
  // The ink at `alpha`, paler when the part does not apply now (disabled).
  juce::Colour ink(float alpha = 1.0f) const;
  juce::Colour paper() const { return look_.paperColour(); }
  juce::Colour accent() const { return look_.accentColour(); }
  static juce::Font font(float height, bool bold = false);
  // The site's focus ring around `r`.
  void focusRing(juce::Graphics& g, juce::Rectangle<float> r) const;

  const InkLookAndFeel& look_;
  const PartContext& ctx_;

private:
  juce::Image still_;
  float still_scale_ = 0.0f;
};

// Words in a row: the chosen one in ink and underlined, the others faint. A list's control.
class WordChoice : public InkPart, public juce::TooltipClient {
public:
  WordChoice(const InkLookAndFeel& look, const PartContext& ctx, const juce::String& title,
             juce::StringArray words, std::function<int()> get, std::function<void(int)> pick,
             float height = part_type::kBody);
  // On one choice parameter (word i = choice i).
  static std::unique_ptr<WordChoice> onChoice(const InkLookAndFeel& look, const PartContext& ctx,
                                              const juce::String& title, ParamLink& link,
                                              juce::StringArray words,
                                              float height = part_type::kBody);
  void setTips(juce::StringArray tips) { tips_ = std::move(tips); }
  int idealWidth() const;
  int selected() const { return shown_; }

  void refresh() override;
  void paint(juce::Graphics&) override;
  void mouseDown(const juce::MouseEvent&) override;
  void mouseMove(const juce::MouseEvent&) override { repaint(); }
  void mouseExit(const juce::MouseEvent&) override { repaint(); }
  bool keyPressed(const juce::KeyPress&) override;
  void focusGained(FocusChangeType) override { repaint(); }
  void focusLost(FocusChangeType) override { repaint(); }
  juce::String getTooltip() override;
  std::unique_ptr<juce::AccessibilityHandler> createAccessibilityHandler() override;

private:
  int wordAt(float x) const;
  float wordX(int i) const; // left edge of word i
  float wordW(int i) const;
  void choose(int i);

  juce::StringArray words_;
  std::vector<float> edges_; // each word's left edge, then the right end (measured once)
  juce::StringArray tips_;
  std::function<int()> get_;
  std::function<void(int)> pick_;
  float height_;
  int shown_ = -1;
};

// A number dragged up and down (or arrows, Page Up / Down, the wheel; Shift: ten steps; a
// double-click or Return to type it). An exact value's control.
class DragNumber : public InkPart, public juce::TooltipClient, private juce::TextEditor::Listener {
public:
  struct Spec {
    float step = 1.0f;      // one arrow press
    float px_per_step = 5.0f;
    bool log = false;       // a step multiplies by 1.06 (Length)
    std::function<juce::String(float)> format; // the shown text; default: the parameter's
    float height = part_type::kBody;
  };
  DragNumber(const InkLookAndFeel& look, const PartContext& ctx, const juce::String& title,
             ParamLink& link, Spec spec);
  void setTip(juce::String tip) { tip_ = std::move(tip); }
  int idealWidth() const;

  void refresh() override;
  void paint(juce::Graphics&) override;
  void mouseDown(const juce::MouseEvent&) override;
  void mouseDrag(const juce::MouseEvent&) override;
  void mouseUp(const juce::MouseEvent&) override;
  void mouseDoubleClick(const juce::MouseEvent&) override;
  void mouseWheelMove(const juce::MouseEvent&, const juce::MouseWheelDetails&) override;
  void mouseEnter(const juce::MouseEvent&) override { repaint(); }
  void mouseExit(const juce::MouseEvent&) override { repaint(); }
  bool keyPressed(const juce::KeyPress&) override;
  void focusGained(FocusChangeType) override { repaint(); }
  void focusLost(FocusChangeType) override { repaint(); }
  juce::String getTooltip() override { return tip_; }
  std::unique_ptr<juce::AccessibilityHandler> createAccessibilityHandler() override;
  juce::String text() const;

private:
  float stepped(float from, int steps) const;
  void bump(int steps);
  void startTyping();
  // `refocus`: the number takes the keyboard back (Return, Escape; not a click elsewhere).
  void finishTyping(bool commit, bool refocus);
  void textEditorReturnKeyPressed(juce::TextEditor&) override { finishTyping(true, true); }
  void textEditorEscapeKeyPressed(juce::TextEditor&) override { finishTyping(false, true); }
  void textEditorFocusLost(juce::TextEditor&) override { finishTyping(true, false); }

  ParamLink& link_;
  Spec spec_;
  juce::String tip_;
  float shown_ = 0.0f;
  bool shown_enabled_ = true;
  bool dragging_ = false;
  float drag_v0_ = 0.0f;
  std::unique_ptr<juce::TextEditor> editor_;
};

// A faint word or sentence beside the controls (not a control).
class Caption : public InkPart {
public:
  Caption(const InkLookAndFeel& look, const PartContext& ctx, juce::String text,
          float height = part_type::kBody, float alpha = 0.6f);
  void setText(const juce::String& t);
  void setJustification(juce::Justification j) { just_ = j; }
  int idealWidth() const;
  void paint(juce::Graphics&) override;

private:
  juce::String text_;
  float height_;
  float alpha_;
  juce::Justification just_ = juce::Justification::centredLeft;
};

// Play / pause as one glyph, the reset arrow, and the trace switch: drawn in ink.
class GlyphButton : public juce::Button {
public:
  enum class Kind { PlayPause, Reset, Trace };
  GlyphButton(const InkLookAndFeel& look, Kind kind);
  // PlayPause: whether the balls run (the glyph then shows pause).
  void setPlaying(bool playing);
  void paintButton(juce::Graphics&, bool highlighted, bool down) override;

private:
  const InkLookAndFeel& look_;
  Kind kind_;
  bool playing_ = false;
};

// ---- the drawings -------------------------------------------------------------------------

// Balls: a hundred rings, the first N inked; drag across them to set N. A ring flashes when
// its ball hits.
class BallRings : public InkPart {
public:
  BallRings(const InkLookAndFeel& look, const PartContext& ctx, ParamLink& balls);
  void refresh() override;
  void paintStill(juce::Graphics&) override;
  void paintMoving(juce::Graphics&) override;
  void mouseDown(const juce::MouseEvent&) override;
  void mouseDrag(const juce::MouseEvent&) override;
  void mouseUp(const juce::MouseEvent&) override { link_.end(); }

private:
  int countAt(juce::Point<float> p) const;
  ParamLink& link_;
  int shown_ = -1;
  bool lit_ = false;
};

// Fall: the drop from the ball line to the line, its time ticks bunched at the top as the
// ball speeds up, a ball dropping along it in real time. Free: drag for gravity (ticks every
// 0.1 s). Tempo: the fall in beats (ticks every ¼ beat), the gravity it sets shown.
class FallDrawing : public InkPart {
public:
  FallDrawing(const InkLookAndFeel& look, const PartContext& ctx, ParamLink& gravity,
              ParamLink& lock, ParamLink& fall);
  void refresh() override;
  void paintStill(juce::Graphics&) override;
  void paintMoving(juce::Graphics&) override;
  void mouseDown(const juce::MouseEvent&) override;
  void mouseDrag(const juce::MouseEvent&) override;
  void mouseUp(const juce::MouseEvent&) override;
  // The fall's duration in real seconds now (0: not measured).
  double fallSeconds() const;

private:
  ParamLink& gravity_;
  ParamLink& lock_;
  ParamLink& fall_;
  float drag_y_ = 0.0f;
  float drag_v0_ = 0.0f;
  juce::String key_;
};

// Pitch: a keyboard strip of five octaves. The bracket over it is the played range: drag
// along the keys to move the Root, drag its ring to set the octaves. Dots mark the notes the
// zones play; each hit lights its key.
class KeysDrawing : public InkPart {
public:
  KeysDrawing(const InkLookAndFeel& look, const PartContext& ctx, ParamLink& root,
              ParamLink& range);
  void refresh() override;
  void paintStill(juce::Graphics&) override;
  void paintMoving(juce::Graphics&) override;
  void mouseDown(const juce::MouseEvent&) override;
  void mouseDrag(const juce::MouseEvent&) override;
  void mouseUp(const juce::MouseEvent&) override;

private:
  struct Geometry {
    int start = 36;  // the lowest key shown
    int lo = 48;     // the played range
    int hi = 72;
    float white_w = 1.0f;
    std::array<float, 61> x{}; // each key's left edge
    bool classic = false;
  };
  Geometry geometry() const;
  int keyAt(float x, float y, const Geometry& g) const;
  static bool isBlack(int note);
  void dragTo(juce::Point<float> p);

  ParamLink& root_;
  ParamLink& range_;
  enum class Grab { None, Root, Range } grab_ = Grab::None;
  Geometry grab_geo_{};
  juce::String key_;
  bool lit_ = false;
};

// Note length: one ball's hits over two seconds and the notes they make, a playhead running
// over them; a slash where the next hit cuts a note. Drag the ring to set the length.
class LengthDrawing : public InkPart {
public:
  LengthDrawing(const InkLookAndFeel& look, const PartContext& ctx, ParamLink& mode,
                ParamLink& length_ms, ParamLink& air);
  void refresh() override;
  void paintStill(juce::Graphics&) override;
  void paintMoving(juce::Graphics&) override;
  void mouseDown(const juce::MouseEvent&) override;
  void mouseDrag(const juce::MouseEvent&) override;
  void mouseUp(const juce::MouseEvent&) override;

private:
  void dragTo(float x);
  ParamLink& mode_;
  ParamLink& length_ms_;
  ParamLink& air_;
  juce::String key_;
};

// Velocity: the curve from a soft hit to a hard one. Drag its ends for min and max, its
// middle to bend it; every hit lands on it as a dot (and ticks the left axis).
class VelocityDrawing : public InkPart {
public:
  VelocityDrawing(const InkLookAndFeel& look, const PartContext& ctx, ParamLink& vmin,
                  ParamLink& vmax, ParamLink& curve);
  void refresh() override;
  void paintStill(juce::Graphics&) override;
  void paintMoving(juce::Graphics&) override;
  void mouseDown(const juce::MouseEvent&) override;
  void mouseDrag(const juce::MouseEvent&) override;
  void mouseUp(const juce::MouseEvent&) override;

private:
  juce::Rectangle<float> plot() const;
  ParamLink& vmin_;
  ParamLink& vmax_;
  ParamLink& curve_;
  enum class Grab { None, Min, Max, Curve } grab_ = Grab::None;
  float drag_y_ = 0.0f;
  float drag_v0_ = 0.0f;
  juce::String key_;
  bool lit_ = false;
};

// Quantize: one bar of the grid; each hit drops from where it fell to the grid line it waits
// for (delay only). Drag sideways to swing every second line.
class GridDrawing : public InkPart {
public:
  GridDrawing(const InkLookAndFeel& look, const PartContext& ctx, ParamLink& quantize,
              ParamLink& swing);
  void refresh() override;
  void paintStill(juce::Graphics&) override;
  void paintMoving(juce::Graphics&) override;
  void mouseDown(const juce::MouseEvent&) override;
  void mouseDrag(const juce::MouseEvent&) override;
  void mouseUp(const juce::MouseEvent&) override { swing_.end(); }

private:
  ParamLink& quantize_;
  ParamLink& swing_;
  float drag_x_ = 0.0f;
  float drag_v0_ = 0.0f;
  juce::String key_;
  bool lit_ = false;
};

} // namespace bounce::plugin
