// SPDX-License-Identifier: GPL-3.0-only
#include "PluginEditor.hpp"

#include "curve_roll.hpp"

#include "reduced_motion.hpp"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <limits>
#include <utility>

namespace bounce::plugin {

namespace {
constexpr float kHitPx = 12.0f;
constexpr float kMinDrawPx = 12.0f;
constexpr float kCenterSnapPx = 6.0f; // screen pixels → world X via viewport
constexpr float kZoneSnapPx = 4.0f;   // B7.4: a line point onto a note zone's edge (tighter)

// B5.2: the house accent (study.css), for the ball line and the snap guides.
juce::Colour accent_for(ink::Paper p) {
  return p == ink::Paper::Dark ? juce::Colour(0xff9cba86) : juce::Colour(0xff4c6b3c);
}

juce::Colour paper_colour(ink::Paper p) {
  const auto& c = ink::paper_style(p).paper;
  return juce::Colour(c.r, c.g, c.b);
}

// Logical pixels at 1×.
constexpr int kHeaderHeight = 50;
constexpr int kPaperX = 12;
constexpr int kPaperW = BounceView::kBaseWidth - 2 * kPaperX;
constexpr int kRackH = 196;
constexpr int kRackTop = BounceView::kBaseHeight - 8 - kRackH;
constexpr int kTabW = 34;
constexpr int kTabH = 22;
constexpr int kSlide = BounceView::kBaseHeight - kRackTop;
constexpr int kPaperH = kRackTop - 6 - kHeaderHeight;
constexpr int kTitleInset = 8;
constexpr int kPanelPad = 16;
constexpr int kRowH = 24;
constexpr int kNoteNameH = 16; // the note names' band along the paper's foot
// B7.2: how long a struck key stays lit, and
// the guide's ink: its plain lines, octave lines, and a lit line at full.
constexpr double kKeyLitSeconds = 0.5;
constexpr float kRuleAlpha = 0.12f;
constexpr float kOctaveRuleAlpha = 0.26f;
constexpr float kLitLineAlpha = 0.55f;
constexpr int kLitLevels = 16; // B7.2: the steps a lit key's fade is drawn in
// The playing ball's ring: its radius (4 px past the ball's outer edge) and its stroke.
constexpr float kRingR = static_cast<float>(ink::kPebbleRadius) + 4.0f;
constexpr float kRingW = 1.4f;
// B7.6: a point closer to the paper's edge than this (px) is pinned; pinned, it is drawn this
// far in from the sides, from the top and over the keyboard at the foot,
// its mark between it and the edge; and it moves once dragged this far, by the mouse's motion.
constexpr float kPinVisiblePx = 6.0f;
constexpr float kPinSidePx = 16.0f;
constexpr float kPinTopPx = 30.0f;
constexpr float kPinOverKeysPx = 14.0f;
constexpr float kPinDragPx = 4.0f; // every handle: a press moved less is a click (JUCE's 4 px)

// The panels' columns: four equal ones across the paper's width.
juce::Rectangle<int> panel(int i) {
  const int w = kPaperW / 4;
  return {kPaperX + i * w + kPanelPad, kRackTop + kTitleInset, w - 2 * kPanelPad, kRackH - kTitleInset};
}

// Places children left to right in a row, each at its width.
struct Row {
  int x;
  int y;
  int h = kRowH;
  int right = 1 << 20;
  void add(juce::Component& c, int w, int gap = 8) {
    c.setBounds(x, y, std::min(w, std::max(0, right - x)), h);
    x += w + gap;
  }
  // From the right end, leftwards.
  void addRight(juce::Component& c, int w, int gap = 8) {
    right -= w;
    c.setBounds(right, y, w, h);
    right -= gap;
  }
};

const char* const kFallWords[] = {"\xc2\xbc", "\xc2\xbd", "1", "2", "4"}; // ¼ ½ 1 2 4

// Quantize as words and a triplets switch (one parameter, kGridChoices: Off, 1/4, 1/8,
// 1/16, 1/32, 1/4 T, 1/8 T, 1/16 T).
constexpr int kGridStraight = 5; // the words
int grid_word(int index) { return index < kGridStraight ? index : index - 4; }
bool grid_triplet(int index) { return index >= kGridStraight; }
bool grid_has_triplet(int word) { return word >= 1 && word <= 3; }
int grid_index(int word, bool triplet) {
  return triplet && grid_has_triplet(word) ? word + 4 : word;
}

int choice_index(juce::RangedAudioParameter& p) {
  return static_cast<int>(std::lround(p.convertFrom0to1(p.getValue())));
}

} // namespace

ParamLink& BounceView::link(const char* id) {
  auto* p = proc_.parameters().getParameter(id);
  jassert(p != nullptr);
  links_.push_back(std::make_unique<ParamLink>(*p));
  return *links_.back();
}

template <typename T>
T& BounceView::keep(std::unique_ptr<T> part) {
  T& ref = *part;
  addAndMakeVisible(ref);
  if constexpr (std::is_base_of_v<InkPart, T>) {
    parts_.push_back(&ref);
  }
  owned_.push_back(std::move(part));
  return ref;
}

Caption& BounceView::caption(const juce::String& text, float height, float alpha) {
  return keep(std::make_unique<Caption>(look_, ctx_, text, height, alpha));
}

// ---- B7.11: the grips on the keyboard's ends -----------------------------------------------

// A narrow mark on one end of the paper's keyboard: dragged sideways it sets the zones'
// width W (both ends move, mirrored); with the focus, Left / Right (Up / Down) widen or
// narrow it by 0.1 world units, Shift by 1. Drawn faint, darker under the pointer, while
// dragged and with the focus (a box round it then, as the parts' focus).
class BounceView::ZoneGrip : public juce::Component, public juce::SettableTooltipClient {
public:
  static constexpr int kWidth = 12;

  ZoneGrip(BounceView& view, int side) : view_(view), side_(side) {
    setTitle(side > 0 ? "Note zones' end" : "Note zones' end, left");
    setDescription("Drag sideways to set how far the note zones reach; Left and Right with "
                   "the focus, Shift for bigger steps");
    setTooltip("Drag to scale the notes. Snap to the line or press Home to follow its width.");
    setMouseCursor(juce::MouseCursor::LeftRightResizeCursor);
    setWantsKeyboardFocus(side > 0); // one grip on the Tab path; both take the mouse
    setRepaintsOnMouseActivity(true);
  }

  void paint(juce::Graphics& g) override {
    const auto& look = view_.look_;
    const auto r = getLocalBounds().toFloat();
    const bool lit = isMouseOverOrDragging() || hasKeyboardFocus(false);
    const float cx = r.getCentreX();
    // Two short strokes either side of the keyboard's end: a grip, not a key.
    g.setColour(look.inkColour(lit ? 0.85f : 0.4f));
    for (const float dx : {-2.5f, 2.5f}) {
      g.fillRect(juce::Rectangle<float>(cx + dx - 0.6f, r.getY() + 4.0f, 1.2f, r.getHeight() - 8.0f));
    }
    if (hasKeyboardFocus(false)) {
      g.setColour(look.inkColour(0.7f));
      g.drawRect(r.reduced(0.5f), 1.0f);
    }
  }

  void mouseDown(const juce::MouseEvent& e) override { view_.dragZoneEdge(viewX(e)); }
  void mouseDrag(const juce::MouseEvent& e) override { view_.dragZoneEdge(viewX(e)); }

  bool keyPressed(const juce::KeyPress& k) override {
    const int step = k.getModifiers().isShiftDown() ? 10 : 1;
    const int code = k.getKeyCode();
    if (code == juce::KeyPress::homeKey) {
      view_.setZoneWidth(view_.edit_setup_.pitch.field_half_width, true);
      return true;
    }
    int dir = 0;
    if (code == juce::KeyPress::rightKey || code == juce::KeyPress::upKey) {
      dir = side_ > 0 || code == juce::KeyPress::upKey ? 1 : -1;
    } else if (code == juce::KeyPress::leftKey || code == juce::KeyPress::downKey) {
      dir = side_ > 0 || code == juce::KeyPress::downKey ? -1 : 1;
    }
    if (dir == 0) {
      return false;
    }
    view_.nudgeZoneWidth(dir * step);
    return true;
  }
  void focusGained(FocusChangeType) override { repaint(); }
  void focusLost(FocusChangeType) override { repaint(); }

  std::unique_ptr<juce::AccessibilityHandler> createAccessibilityHandler() override {
    struct Value : juce::AccessibilityValueInterface {
      explicit Value(BounceView& v) : view(v) {}
      bool isReadOnly() const override { return true; }
      double getCurrentValue() const override { return view.edit_setup_.pitch.field_half_width; }
      void setValue(double) override {}
      juce::String getCurrentValueAsString() const override {
        const auto& pitch = view.edit_setup_.pitch;
        return pitch.field_fit ? juce::String("Line width")
                               : juce::String(pitch.field_half_width, 2) + " units from centre";
      }
      void setValueAsString(const juce::String&) override {}
      AccessibleValueRange getRange() const override { return {}; }
      BounceView& view;
    };
    return std::make_unique<juce::AccessibilityHandler>(
        *this, juce::AccessibilityRole::slider, juce::AccessibilityActions(),
        juce::AccessibilityHandler::Interfaces(std::make_unique<Value>(view_)));
  }

private:
  float viewX(const juce::MouseEvent& e) const {
    return e.getEventRelativeTo(&view_).position.x;
  }

  BounceView& view_;
  int side_;
};

juce::Component* BounceView::zoneGrip(int side) const { return grips_[side > 0 ? 1 : 0]; }

// ---- B7.4: the line's points on the keyboard -----------------------------------------------

// The line's points as one stop on the Tab path. It lies over the paper but takes no click
// (the view's mouse handling chooses, drags, adds and removes points); it draws nothing itself:
// the view marks the chosen point, with a box round it while this has the focus.
class BounceView::LinePoints : public juce::Component {
public:
  explicit LinePoints(BounceView& view) : view_(view) {
    setTitle("The line's points");
    setDescription("Left and Right choose a point of the line (Shift: the pieces' handles "
                   "too, between the points); Enter types its x and y; Delete removes a point "
                   "(its two pieces become one) or a handle (its piece goes straight); + adds "
                   "a point in the middle of the piece after it");
    setWantsKeyboardFocus(true);
    setInterceptsMouseClicks(false, false);
  }

  void paint(juce::Graphics&) override {}

  bool keyPressed(const juce::KeyPress& k) override {
    if (view_.lineKey(k)) {
      return true; // a ball line chosen since the focus came here
    }
    const int code = k.getKeyCode();
    const int p = view_.selected_point_;
    const int m = view_.selected_middle_;
    if (code == juce::KeyPress::leftKey || code == juce::KeyPress::rightKey) {
      const int dir = code == juce::KeyPress::rightKey ? 1 : -1;
      if (k.getModifiers().isShiftDown()) {
        // B7.7: every handle in order: point 0, middle 0, point 1, middle 1 … point n.
        const int n = line_point_count(view_.edit_setup_.curve);
        const int at = m >= 0 ? 2 * m + 1 : p >= 0 ? 2 * p : -dir;
        const int next = std::clamp(at + dir, 0, std::max(0, 2 * (n - 1)));
        if (next % 2 == 1) {
          view_.selectMiddle(next / 2);
        } else {
          view_.selectPoint(next / 2);
        }
        return true;
      }
      const int from = m >= 0 ? (dir > 0 ? m : m + 1) : p; // from a middle: its piece's ends
      view_.selectPoint(from < 0 ? 0 : std::max(0, from + dir));
      return true;
    }
    if (code == juce::KeyPress::returnKey) { // B7.7: type its x and y
      if (m >= 0) {
        view_.openValues({false, -1, m, 1});
      } else if (p >= 0) {
        view_.openValues(view_.pointRef(p));
      }
      return true;
    }
    if (code == juce::KeyPress::deleteKey || code == juce::KeyPress::backspaceKey) {
      if (m >= 0) {
        view_.straightenPiece(m); // B7.12 (D59): a handle deleted straightens its piece
      } else {
        view_.removePoint(p);
      }
      return true;
    }
    const auto ch = k.getTextCharacter();
    if (ch == '+' || ch == '=' || code == juce::KeyPress::insertKey) {
      view_.addPointAfter(m >= 0 ? m : std::max(0, p));
      return true;
    }
    return false;
  }

  void focusGained(FocusChangeType) override {
    // B7.8 (found on the way): a middle handle chosen by a click keeps its choice when the
    // click gives this the focus (B7.7 chose point 1 instead, in a real window only).
    if (view_.selected_point_ < 0 && view_.selected_middle_ < 0) {
      view_.selectPoint(line_point_count(view_.edit_setup_.curve) > 2 ? 1 : 0);
    }
    view_.repaint(view_.canvasBounds());
  }
  void focusLost(FocusChangeType) override { view_.repaint(view_.canvasBounds()); }

  // What a screen reader says of the chosen point.
  void describe() {
    const auto& line = view_.edit_setup_.curve;
    const int n = line_point_count(line);
    const int p = view_.selected_point_;
    juce::String what;
    bool straight = false;
    if (p >= 0 && p < n) {
      what << "point " << (p + 1) << " of " << n << " on the line: "
           << (p == 0 ? "the left end" : p == n - 1 ? "the right end" : "a joint");
    } else if (const int m = view_.selected_middle_; m >= 0 && m < n - 1) {
      // B7.12: a handle, not a point; a straight piece has none shown.
      straight = !view_.middleShown(m);
      what << (straight ? "the middle of piece " : "the handle bending piece ") << (m + 1)
           << " of " << (n - 1) << (straight ? ", straight: no handle" : "");
    }
    if (what.isNotEmpty()) {
      const auto at = view_.selected_middle_ >= 0
                          ? view_.edit_setup_.curve.segments[static_cast<std::size_t>(
                                                                 view_.selected_middle_)]
                                .control[1]
                          : line_point(line, p);
      if (!straight) {
        what << ", x " << format_coordinate(at.x) << ", y " << format_coordinate(at.y);
      }
    }
    setHelpText(what);
    if (auto* h = getAccessibilityHandler()) {
      h->notifyAccessibilityEvent(juce::AccessibilityEvent::valueChanged);
    }
  }

private:
  BounceView& view_;
};

juce::Component* BounceView::linePoints() const { return line_points_; }

// ---- B7.9: single balls and throws ---------------------------------------------------------

namespace {
juce::String speed_text(double v) { return juce::String(format_coordinate(v)); }
} // namespace

// Ball values are launch settings while stopped and live measurements in play.
// Changing the speed display never converts the stored throw. A value is typed (a click on
// it), or dragged up and down on its number: it then catches what field_snap.hpp says.
class BounceView::BallPanel final : public juce::Component {
public:
  explicit BallPanel(BounceView& view) : view_(view) {
    setTitle("Ball information");
    setOpaque(true);
    setFocusContainerType(FocusContainerType::keyboardFocusContainer);
    const juce::String drag_tip = "\nDrag up or down to change it, click to type it.";
    const char* names[] = {"Ball gravity", "Position X", "Position Y", "Speed X", "Speed Y",
                           "Time shift"};
    int order = 1;
    for (std::size_t i = 0; i < fields_.size(); ++i) {
      auto& f = fields_[i];
      addAndMakeVisible(f);
      f.setTitle(names[i]);
      f.setFont(InkLookAndFeel::type(14.5f));
      f.setJustificationType(juce::Justification::centredRight);
      f.setEditable(true);
      f.setExplicitFocusOrder(order++);
      f.onTextChange = [this, i] { commit(i); };
      f.onDrag = [this, i](float up, bool free) { fieldDragged(i, up, free); };
      f.onDrop = [this] { fieldDropped(); };
    }
    fields_[Gravity].setTooltip(juce::String("Gravity for this ball in world units per second squared. "
                                "Choose Use global to follow Motion again.") + drag_tip);
    fields_[X].setTooltip("Starting x, positive to the right. Editing a position or speed frees the ball from its ball line, or from the line it rolls on." + drag_tip);
    fields_[Y].setTooltip("Starting y, positive upwards. Editing a position or speed frees the ball from its ball line, or from the line it rolls on." + drag_tip);
    fields_[Shift].setTooltip("Quarter-note beats from -16 to +16. Negative plays earlier, positive later." + drag_tip);
    addAndMakeVisible(vel_);
    vel_.setTitle("Max velocity");
    vel_.setFont(InkLookAndFeel::type(14.5f));
    vel_.setJustificationType(juce::Justification::centredRight);
    vel_.setEditable(true);
    vel_.setExplicitFocusOrder(order++);
    vel_.setTooltip("The loudest this ball plays, 1 to 127. Its hits still grow louder with "
                    "their speed, from 1 up to this." + drag_tip);
    vel_.onTextChange = [this] { commitVelocity(); };
    vel_.onDrag = [this](float up, bool) { velocityDragged(up); };
    vel_.onDrop = [this] { velocityDropped(); };
    addAndMakeVisible(units_);
    units_.setTitle("Speed units");
    units_.addItem("Notes / beat", 1);
    units_.addItem("Normalised", 2);
    units_.setSelectedId(1, juce::dontSendNotification);
    units_.onChange = [this] { sync(); };
    addAndMakeVisible(global_);
    global_.setTitle("Use global gravity");
    global_.onClick = [this] {
      if (editable()) {
        ball().motion.gravity = 0.0;
        view_.ballsEdited();
      }
    };
    addAndMakeVisible(half_);
    half_.setTitle("Half cycle");
    half_.setTooltip("Shift by half the period of a vertical bounce on a flat surface.");
    half_.onClick = [this] {
      if (!editable()) return;
      const double beats = 0.5 * vertical_bounce_period(view_.edit_setup_, index_, view_.playGravity())
                           * beatsPerSecond();
      if (!(beats > 0.0)) {
        warn("Needs a flat bounce");
      } else if (beats > kMaxShiftBeats) {
        warn("Over 16 beats");
      } else {
        warning_.clear();
        ball().motion.shift_beats = beats;
        view_.ballsEdited();
      }
    };
    addAndMakeVisible(close_);
    close_.setTitle("Close ball information");
    close_.onClick = [this] { view_.closeBallPanel(); };
    setSize(290, 223);
  }

  void sync() {
    const auto& shown = view_.proc_.display();
    const int chosen = view_.selected_ball_;
    const bool playing = view_.proc_.isPlaying();
    const bool another = chosen != index_;
    if (another || playing != playing_) {
      given_up_ = given_up_ || dragged_ >= 0; // another ball, or Play: a field's drag ends there
      dragged_ = -1;
      caught_ = {};
      vel_drag_ = false;
      for (auto* f : allNumbers()) {
        f->hideEditor(true);
        f->setEditable(!playing);
        f->setMouseCursor(playing ? juce::MouseCursor::NormalCursor : juce::MouseCursor::UpDownResizeCursor);
      }
      index_ = chosen;
      playing_ = playing;
      warning_.clear();
      repaint();
    }
    const bool valid = view_.ball_panel_open_ && index_ >= 0 &&
                       index_ < static_cast<int>(view_.edit_setup_.balls.size());
    const bool was_shown = isVisible();
    setVisible(valid);
    if (!valid) return;

    const auto i = static_cast<std::size_t>(index_);
    const bool live = playing && view_.proc_.displayIsCurrent() && index_ < shown.ball_count;
    const auto& b = ball();
    const auto& start = b.init;
    const auto& v = shown.motion[i];
    const auto& p = shown.poses[i].pos;
    // Beside the ball: it follows the ball while stopped (moved by hand), stays put while
    // playing, and stays under the hand while one of its fields is dragged.
    if (dragged_ < 0 && (!playing || another || !was_shown)) place();
    const bool musical = units_.getSelectedId() == 1;
    const double bpm = view_.ctx_.bpm;
    const auto& pitch = view_.ctx_.pitch;
    const double step = pitch.field_half_width / zone_count(pitch) * beatsPerSecond();
    const double rate = locked() ? lock_time_scale(bpm) : 1.0;
    const double sx = musical ? step : (vp_.x_max - vp_.x_min) / rate;
    const double sy = musical ? step : (vp_.y_max - vp_.y_min) / rate;
    const juce::String tip = musical ? "One note is one pitch zone of travel per quarter-note beat."
                                     : "One unit is one canvas width (X) or height (Y) per second.";
    units_.setTooltip(tip);
    for (const auto j : {Vx, Vy}) {
      fields_[j].setTooltip(tip + "\nDrag up or down to change it, click to type it.");
    }
    const std::array<double, 6> values{live ? v.gravity : b.motion.gravity_for(view_.playGravity()),
                                       live ? p.x : start.x0, live ? p.y : start.y0,
                                       (live ? v.vx : start.vx) / sx, (live ? v.vy : start.vy) / sy,
                                       b.motion.shift_beats};
    for (std::size_t j = 0; j < fields_.size(); ++j) {
      auto& field = fields_[j];
      if (field.isBeingEdited()) continue;
      if (j == Vx || j == Vy) scale_[j - Vx] = j == Vx ? sx : sy;
      auto text = juce::String(format_coordinate(values[j]));
      if (j == Shift && values[j] > 0) text = "+" + text;
      field.setText(text, juce::dontSendNotification);
    }
    if (!vel_.isBeingEdited()) {
      vel_.setText(juce::String(b.motion.velocity_max), juce::dontSendNotification);
    }
    global_.setVisible(b.motion.gravity != 0.0 && !playing);
    half_.setEnabled(!playing);
    if (juce::Time::getMillisecondCounterHiRes() >= warning_until_) warning_.clear();
    const juce::String status = warning_.isNotEmpty() ? warning_ : caught_.found ? juce::String(caught_.words) :
        playing ? (live && v.waiting ? "Waiting" : "Live") : b.single ? "Single" : "On line";
    if (status_ != status || globalGravity_ != (b.motion.gravity == 0.0)) {
      status_ = status;
      globalGravity_ = b.motion.gravity == 0.0;
      repaint();
    }
  }

  // A field's drag under way: the same hand again, with snapping off or on (the command key
  // pressed or let go), and the search going on where it was cut short (a still hand).
  bool dragging() const noexcept { return dragged_ >= 0; }
  void dragAgain(bool free) {
    if (dragging()) fieldDragged(static_cast<std::size_t>(dragged_), drag_up_, free);
  }
  bool searching() const noexcept { return dragging() && caught_.more; }
  const FieldSnap& caught() const noexcept { return caught_; }
  const juce::String& status() const noexcept { return status_; }

  void resized() override {
    close_.setBounds(225, 5, 54, 22);
    fields_[Gravity].setBounds(96, 36, 76, 22);
    global_.setBounds(183, 36, 94, 22);
    fields_[X].setBounds(96, 65, 76, 22);
    fields_[Y].setBounds(199, 65, 76, 22);
    units_.setBounds(91, 93, 184, 23);
    fields_[Vx].setBounds(96, 119, 76, 22);
    fields_[Vy].setBounds(199, 119, 76, 22);
    fields_[Shift].setBounds(82, 159, 68, 23);
    half_.setBounds(200, 159, 80, 23);
    vel_.setBounds(110, 190, 52, 23);
  }

  void paint(juce::Graphics& g) override {
    const auto& look = view_.look_;
    g.fillAll(look.paperColour());
    g.setColour(look.inkColour(0.24f));
    g.drawRect(getLocalBounds());
    g.setColour(look.inkColour(0.15f));
    for (int y : {30, 151}) g.fillRect(14, y, getWidth() - 28, 1);
    g.fillRect(14, 185, getWidth() - 28, 1);
    if (!playing_) {
      for (const auto* f : allNumbers()) {
        g.setColour(look.inkColour(0.055f));
        g.fillRect(f->getBounds());
        g.setColour(look.inkColour(0.28f));
        g.fillRect(f->getX(), f->getBottom() - 1, f->getWidth(), 1);
      }
    }
    auto title = InkLookAndFeel::type(12.5f, juce::Font::bold);
    title.setExtraKerningFactor(0.1f);
    g.setFont(title);
    g.setColour(look.accentColour());
    g.drawText("BALL " + juce::String(index_ + 1), 14, 5, 78, 22, juce::Justification::centredLeft);
    g.setFont(InkLookAndFeel::type(13.5f));
    const auto label = [&](const juce::String& text, int x, int y, int w = 70) {
      g.drawText(text, x, y, w, 22, juce::Justification::centredLeft);
    };
    g.setColour(look.inkColour(0.65f));
    label(status_, 90, 5, 135);
    if (globalGravity_ || playing_) label(globalGravity_ ? "From Motion" : "Custom", 192, 36, 88);
    label("beats", 157, 159);
    label("of 127", 168, 190);
    for (int y : {65, 119}) {
      label("X", 80, y, 14);
      label("Y", 183, y, 14);
    }
    g.setColour(look.inkColour());
    label("Gravity", 14, 36);
    label("Position", 14, 65);
    label("Speed", 14, 93);
    label("Time shift", 14, 159);
    label("Max velocity", 14, 190, 92);
  }

private:
  enum Field : std::size_t { Gravity, X, Y, Vx, Vy, Shift }; // as BallField

  // A value that is typed (a click, or Tab onto it: juce::Label's own ways) or dragged.
  class Number final : public juce::Label {
  public:
    std::function<void(float up, bool free)> onDrag; // pixels up from the press
    std::function<void()> onDrop;
    void mouseDown(const juce::MouseEvent& e) override {
      dragging_ = false;
      juce::Label::mouseDown(e);
    }
    void mouseDrag(const juce::MouseEvent& e) override {
      const float up = e.mouseDownPosition.y - e.position.y;
      if (!isEditable() || isBeingEdited() || e.mods.isPopupMenu() ||
          (!dragging_ && std::abs(up) < kPinDragPx)) {
        return; // under 4 px it is still a click
      }
      dragging_ = true;
      onDrag(up, e.mods.isCommandDown());
    }
    void mouseUp(const juce::MouseEvent& e) override {
      if (std::exchange(dragging_, false)) {
        onDrop();
      } else {
        juce::Label::mouseUp(e);
      }
    }

  private:
    bool dragging_ = false;
  };

  // Field `i` dragged `up` pixels from where it was pressed. `free`: nothing is caught.
  void fieldDragged(std::size_t i, float up, bool free) {
    const bool speed = i == Vx || i == Vy;
    const bool placed = speed || i == X || i == Y;
    if (dragged_ != static_cast<int>(i)) {
      if (given_up_ || !editable()) {
        given_up_ = true; // (until the button is let go)
        return;
      }
      warning_.clear();
      const auto& b = ball();
      drag_from_ = i == Gravity ? b.motion.gravity_for(view_.playGravity()) :
                   i == Shift ? b.motion.shift_beats : i == X ? b.init.x0 : i == Y ? b.init.y0 :
                   i == Vx ? b.init.vx : b.init.vy;
      if (placed && !b.single) {
        const auto init = b.init;
        int out = -1;
        if (take_off_line(view_.edit_setup_, index_, {init.x0, init.y0}, out) != BallEditResult::Done) {
          given_up_ = true;
          return;
        }
        index_ = out; // the same ball: the drag goes on
        view_.selectBall(out, speed);
        repaint();
      }
      dragged_ = static_cast<int>(i);
      snapper_.reset();
    }
    if (!editable()) return;
    drag_up_ = up;
    const auto kind = static_cast<BallField>(i);
    const auto room = drag_room(vp_);
    const double low = i == X ? room.x_min : i == Y ? room.y_min : -kMaxThrowSpeed;
    const double high = i == X ? room.x_max : i == Y ? room.y_max : kMaxThrowSpeed;
    double v = field_value(kind, drag_from_, up, speed ? scale_[i - Vx] : 1.0);
    if (placed) v = std::clamp(v, low, high);
    caught_ = {};
    if (!free) {
      caught_ = snapper_.snap(view_.edit_setup_, index_, kind, v, view_.playGravity(), beatsPerSecond());
      if (placed && (caught_.value < low || caught_.value > high)) caught_.found = false;
      if (caught_.found) v = caught_.value;
    }
    auto& b = ball();
    if (placed) b.on_curve = false; // a place or speed set as a number: the ball flies
    switch (i) {
    case Gravity: b.motion.gravity = v; break;
    case Shift: b.motion.shift_beats = v; break;
    case X: b.init.x0 = v; break;
    case Y: b.init.y0 = v; break;
    case Vx: b.init.vx = v; break;
    default: b.init.vy = v; break;
    }
    // As a drag on the paper: drawn now, handed over at most once a frame.
    view_.setup_pending_ = true;
    view_.refreshPath();
    view_.repaint(view_.canvasBounds());
    sync();
  }

  void fieldDropped() {
    given_up_ = false;
    if (dragged_ < 0) return;
    dragged_ = -1;
    const auto words = caught_.found ? juce::String(caught_.words) : juce::String();
    caught_ = {};
    if (words.isNotEmpty()) warn(words); // what it was let go on, a little longer
    view_.ballsEdited();
  }

  std::array<Number*, 7> allNumbers() {
    return {&fields_[0], &fields_[1], &fields_[2], &fields_[3], &fields_[4], &fields_[5], &vel_};
  }
  std::array<const Number*, 7> allNumbers() const {
    return {&fields_[0], &fields_[1], &fields_[2], &fields_[3], &fields_[4], &fields_[5], &vel_};
  }

  // Max velocity: typed, or dragged (4 px a step; nothing to catch). Not physics: the ball
  // stays on its line.
  void commitVelocity() {
    if (!editable()) return;
    warning_.clear();
    double v = 0.0;
    if (!parse_coordinate(vel_.getText().toStdString(), v) || !std::isfinite(v)) {
      warn("Enter a number");
      return;
    }
    const int cap = static_cast<int>(std::lround(v));
    if (cap < kMinVelocityParam || cap > 127) {
      warn("Use 1 to 127");
      return;
    }
    ball().motion.velocity_max = cap;
    view_.ballsEdited();
  }
  void velocityDragged(float up) {
    if (!vel_drag_) {
      if (given_up_ || !editable()) {
        given_up_ = true;
        return;
      }
      warning_.clear();
      vel_drag_ = true;
      vel_from_ = ball().motion.velocity_max;
    }
    if (!editable()) return;
    const int cap = std::clamp(vel_from_ + static_cast<int>(std::lround(up / 4.0f)), kMinVelocityParam, 127);
    if (ball().motion.velocity_max != cap) {
      ball().motion.velocity_max = cap;
      view_.setup_pending_ = true;
      sync();
    }
  }
  void velocityDropped() {
    given_up_ = false;
    if (std::exchange(vel_drag_, false)) view_.ballsEdited();
  }

  void warn(const juce::String& text) {
    warning_ = text;
    warning_until_ = juce::Time::getMillisecondCounterHiRes() + 3500;
    sync();
  }

  // Next to the chosen ball, at its launch place: on the side away from its throw (so the
  // throw's head and the path ahead stay in view), else the other side, below or above; kept
  // on the paper, and off the ball, its throw's head and as many other balls as it can.
  void place() {
    const auto area = view_.canvasBounds().reduced(8);
    const auto c = view_.ballCentre(index_).toInt();
    const auto& b = ball();
    const bool thrown = b.single && (b.init.vx != 0.0 || b.init.vy != 0.0);
    const auto head = thrown ? view_.throwHead(index_).toInt() : c;
    const int w = getWidth(), h = getHeight();
    constexpr int gap = 22; // from the ball's centre to the panel
    const bool left_first = thrown ? head.x > c.x : c.x > area.getCentreX();
    const juce::Rectangle<int> right{c.x + gap, c.y - h / 2, w, h};
    const juce::Rectangle<int> left{c.x - gap - w, c.y - h / 2, w, h};
    const juce::Rectangle<int> below{c.x - w / 2, c.y + gap, w, h};
    const juce::Rectangle<int> above{c.x - w / 2, c.y - gap - h, w, h};
    const std::array<juce::Rectangle<int>, 4> tries{left_first ? left : right,
                                                    left_first ? right : left, below, above};
    juce::Rectangle<int> best;
    int least = std::numeric_limits<int>::max();
    for (const auto& t : tries) {
      const auto r = t.constrainedWithin(area);
      int cost = r.getPosition().getDistanceFrom(t.getPosition()); // pushed back on the paper
      const auto near = [&](juce::Point<int> p, int margin) { return r.expanded(margin).contains(p); };
      if (near(c, 12)) cost += 100000;
      if (thrown && near(head, 10)) cost += 10000;
      for (int j = 0; j < static_cast<int>(view_.edit_setup_.balls.size()); ++j) {
        if (j != index_ && near(view_.ballCentre(j).toInt(), 6)) cost += 40;
      }
      if (cost < least) {
        least = cost;
        best = r;
      }
      if (least == 0) break;
    }
    setTopLeftPosition(best.getPosition());
  }

  LiveBallSpec& ball() { return view_.edit_setup_.balls[static_cast<std::size_t>(index_)]; }
  bool editable() const {
    return !view_.proc_.isPlaying() && index_ >= 0 && index_ == view_.selected_ball_ &&
           index_ < static_cast<int>(view_.edit_setup_.balls.size()) &&
           view_.proc_.setupSerial() == view_.seen_setup_serial_;
  }
  bool locked() const {
    return playing_ ? view_.proc_.display().lock_active :
        view_.ctx_.fall.ok() && view_.proc_.parameters().getParameter(param_id::kTempoLock)->getValue() > 0.5f;
  }
  double beatsPerSecond() const { return beats_per_physics_second(locked(), view_.ctx_.bpm); }

  void commit(std::size_t field) {
    if (!editable()) return;
    warning_.clear();
    double v = 0.0;
    if (!parse_coordinate(fields_[field].getText().toStdString(), v)) {
      warn("Enter a number");
      return;
    }
    if (field == Shift) {
      if (std::abs(v) > kMaxShiftBeats) {
        warn("Use -16 to +16 beats");
        return;
      }
      ball().motion.shift_beats = v;
    } else if (field == Gravity) {
      if (v < kMinBallGravity || v > kMaxBallGravity) {
        warn("Use 0.01 to 10000");
        return;
      }
      ball().motion.gravity = v;
    } else {
      const bool speed = field == Vx || field == Vy;
      if (speed) v *= scale_[field - Vx];
      if (!std::isfinite(v)) {
        warn("Speed out of range");
        return;
      }
      const auto init = ball().init;
      double x = speed ? init.vx : init.x0;
      double y = speed ? init.vy : init.y0;
      double& axis = field == X || field == Vx ? x : y;
      if (axis == v) {
        sync();
        return;
      }
      axis = v;
      HandleRef h;
      h.ball = index_;
      h.throw_v = speed;
      if (!ball().single) {
        // Position and velocity belong to a free ball. Timing and gravity alone
        // leave line spacing (and the identity of every other ball) unchanged.
        if (take_off_line(view_.edit_setup_, index_, {init.x0, init.y0}, h.ball) != BallEditResult::Done) return;
        view_.selectBall(h.ball, speed);
      }
      const auto room = drag_room(vp_);
      if (set_handle(view_.edit_setup_, h, x, y, room.x_min, room.x_max, room.y_min, room.y_max)
          == ValuesResult::Clamped) {
        warn("Value limited");
      }
    }
    view_.ballsEdited();
  }

  BounceView& view_;
  int index_ = -1;
  bool playing_ = false, globalGravity_ = true;
  juce::String status_, warning_;
  double warning_until_ = 0.0;
  std::array<Number, 6> fields_;
  Number vel_;             // Max velocity (BallMotion::velocity_max)
  bool vel_drag_ = false;  // it is dragged now
  int vel_from_ = 127;     // its value at the press
  int dragged_ = -1;       // the field dragged now (-1: none)
  bool given_up_ = false;  // this press drags nothing
  double drag_from_ = 0.0; // its value at the press
  float drag_up_ = 0.0f;   // the last move
  FieldSnapper snapper_;
  FieldSnap caught_{};
  std::array<double, 2> scale_{1.0, 1.0};
  juce::ComboBox units_;
  juce::TextButton global_{"Use global"}, half_{"Half cycle"}, close_{"Close"};
};

// The balls as one stop on the Tab path, after the line's points. Like LinePoints it lies
// over the paper, takes no click and draws nothing itself (the view marks the chosen ball).
class BounceView::BallKeys : public juce::Component {
public:
  explicit BallKeys(BounceView& view) : view_(view) {
    setTitle("The balls");
    setDescription(juce::String::fromUTF8(
        "Left and Right choose a ball (Shift includes throws). Enter types its x and y, or "
        "its throw's vx and vy; Delete removes the ball or stops its throw; + takes a ball "
        "off the ball line; Shift+F10 opens its menu (Set… shows all its values)"));
    setWantsKeyboardFocus(true);
    setInterceptsMouseClicks(false, false);
  }

  void paint(juce::Graphics&) override {}

  bool keyPressed(const juce::KeyPress& k) override {
    if (view_.lineKey(k)) {
      return true; // a ball line chosen since the focus came here
    }
    const auto& s = view_.edit_setup_;
    const int first = s.line_count;
    const int count = static_cast<int>(s.balls.size());
    const int code = k.getKeyCode();
    const int b = view_.selected_ball_;
    const bool t = view_.selected_throw_;
    if (code == juce::KeyPress::leftKey || code == juce::KeyPress::rightKey) {
      if (count == 0) return true;
      const int dir = code == juce::KeyPress::rightKey ? 1 : -1;
      if (k.getModifiers().isShiftDown()) {
        // Each line ball, then each single ball and its throw.
        const int at = b < first ? b : first + 2 * (b - first) + (t ? 1 : 0);
        const int next = std::clamp(at + dir, 0, 2 * count - first - 1);
        view_.selectBall(next < first ? next : first + (next - first) / 2,
                         next >= first && (next - first) % 2 == 1);
      } else {
        view_.selectBall(std::clamp(b + dir, 0, count - 1));
      }
      return true;
    }
    if (code == juce::KeyPress::F10Key && k.getModifiers().isShiftDown()) {
      if (b >= 0) {
        const auto c = view_.ballCentre(b);
        view_.showBallMenu(b, view_.localPointToGlobal(c).toInt());
      }
      return true;
    }
    if (code == juce::KeyPress::returnKey) {
      if (is_single(s, b)) {
        HandleRef h;
        h.ball = b;
        h.throw_v = t;
        view_.openValues(h);
      }
      return true;
    }
    if (code == juce::KeyPress::deleteKey || code == juce::KeyPress::backspaceKey) {
      if (is_single(s, b)) {
        if (t) {
          view_.throwBall(b, 0.0, 0.0);
        } else {
          view_.removeBall(b);
        }
      }
      return true;
    }
    const auto ch = k.getTextCharacter();
    if (ch == '+' || ch == '=' || code == juce::KeyPress::insertKey) {
      if (s.line_count == 0) {
        view_.say("no ball on the ball line to take off: raise Balls");
        return true;
      }
      // The line's last ball, single where it lies.
      const auto& last = s.balls[static_cast<std::size_t>(s.line_count - 1)].init;
      view_.takeBallOff(s.line_count - 1, last.x0, last.y0);
      return true;
    }
    return false;
  }

  void focusGained(FocusChangeType) override {
    if (view_.selected_ball_ < 0 && !view_.edit_setup_.balls.empty()) {
      view_.selectBall(single_count(view_.edit_setup_) ? view_.edit_setup_.line_count : 0);
    } else {
      describe();
    }
    view_.repaint(view_.canvasBounds());
  }
  void focusLost(FocusChangeType) override { view_.repaint(view_.canvasBounds()); }

  // What a screen reader says of the chosen ball.
  void describe() {
    const auto& s = view_.edit_setup_;
    const int b = view_.selected_ball_;
    juce::String what;
    if (is_single(s, b)) {
      const auto& init = s.balls[static_cast<std::size_t>(b)].init;
      const bool thrown = init.vx != 0.0 || init.vy != 0.0;
      if (view_.selected_throw_) {
        what << "the throw of single ball " << (b - s.line_count + 1) << ": "
             << (thrown ? "vx " + speed_text(init.vx) + ", vy " + speed_text(init.vy) +
                              " a second"
                        : juce::String("at rest"));
      } else {
        what << "single ball " << (b - s.line_count + 1) << " of " << single_count(s) << ", x "
             << format_coordinate(init.x0) << ", y " << format_coordinate(init.y0)
             << (thrown ? ", thrown" : ", at rest");
      }
    } else {
      what << (is_line_ball(s, b) ? "Line ball " + juce::String(b + 1) : juce::String("No ball selected"));
    }
    setHelpText(what);
    if (auto* h = getAccessibilityHandler()) {
      h->notifyAccessibilityEvent(juce::AccessibilityEvent::valueChanged);
    }
  }

private:
  BounceView& view_;
};

juce::Component* BounceView::ballKeys() const { return ball_keys_; }

void BounceView::selectBall(int ball, bool throw_head) {
  const int b = ball >= 0 && ball < static_cast<int>(edit_setup_.balls.size()) ? ball : -1;
  const bool t = is_single(edit_setup_, b) && throw_head;
  path_ball_ = b; // its path ahead, or none
  refreshPath();
  if (b != selected_ball_ || t != selected_throw_) {
    if (b != selected_ball_) {
      ball_panel_open_ = false; // the panel is the ball's it was opened for
    }
    selected_ball_ = b;
    selected_throw_ = t;
    ball_panel_->sync();
    repaint(canvasBounds());
  }
  if (b >= 0 && selected_line_ >= 0) {
    selectLine(-1); // one thing chosen at a time
  }
  if (b >= 0 && (selected_point_ >= 0 || selected_middle_ >= 0)) {
    selected_point_ = -1; // one thing chosen at a time
    selected_middle_ = -1;
    repaint(canvasBounds());
    if (line_points_ != nullptr) {
      line_points_->describe();
    }
  }
  if (ball_keys_ != nullptr) {
    ball_keys_->describe();
  }
}

juce::Point<float> BounceView::pebbleCentre(double wx, double wy) const {
  const auto at = onPaper(wx, wy); // B7.6: pinned on the paper's edge when off it
  return {static_cast<float>(at.x), static_cast<float>(at.y - ink::kPebbleRadius)};
}

juce::Point<float> BounceView::ballCentre(int ball) const {
  if (ball < 0 || ball >= static_cast<int>(edit_setup_.balls.size())) {
    return {};
  }
  const auto& init = edit_setup_.balls[static_cast<std::size_t>(ball)].init;
  return pebbleCentre(init.x0, init.y0);
}

namespace {
constexpr float kRestHeadPx = 24.0f; // a ball at rest: its throw's anchor this far above it
constexpr float kHeadHitPx = 12.0f;  // clear of the ball's own reach (its radius + 3)
constexpr float kAnchorR = 3.5f;     // the anchor's ring
constexpr float kAnchorHotR = 5.0f;  // under the mouse
constexpr float kHeadEdgePx = 5.0f;  // a head past the paper is drawn this far inside its edge
constexpr float kAnchorClearPx = 14.0f; // another ball this near a ball or its anchor: crowded
constexpr float kRestSnapPx = 10.0f; // a head brought within this of the ball: at rest
constexpr float kDropOnLinePx = 8.0f; // a single ball this near the ball line goes back on it
constexpr float kOnCurvePx = 8.0f;    // a single ball this near the drawn line goes on it: it rolls
constexpr float kSlotSnapPx = 8.0f;   // a ball on a ball line this near its arranged slot: in it
constexpr double kSplitPx = 8.0;      // a double-click this near the drawn line adds a point to it

bool at_rest(const LiveBallSpec& b) { return b.init.vx == 0.0 && b.init.vy == 0.0; }
} // namespace

juce::Point<float> BounceView::throwHead(int ball) const {
  const auto head = throwHeadUnpinned(ball);
  const auto area = canvasBounds().toFloat().reduced(kHeadEdgePx);
  if (ball < 0 || ball >= static_cast<int>(edit_setup_.balls.size()) || area.contains(head)) {
    return head;
  }
  // Back along the arrow to the paper's edge, but never onto the ball.
  const auto c = ballCentre(ball);
  const auto by = head - c;
  float share = 1.0f;
  const auto within = [&share](float from, float step, float lo, float hi) {
    if (from + step > hi && step > 0.0f) {
      share = std::min(share, (hi - from) / step);
    } else if (from + step < lo && step < 0.0f) {
      share = std::min(share, (lo - from) / step);
    }
  };
  within(c.x, by.x, area.getX(), area.getRight());
  within(c.y, by.y, area.getY(), area.getBottom());
  const float len = by.getDistanceFromOrigin();
  return len > kRestHeadPx ? c + by * std::max(share, kRestHeadPx / len) : head;
}

juce::Point<float> BounceView::throwHeadUnpinned(int ball) const {
  if (ball < 0 || ball >= static_cast<int>(edit_setup_.balls.size())) {
    return {};
  }
  const auto& b = edit_setup_.balls[static_cast<std::size_t>(ball)];
  const auto c = ballCentre(ball);
  // At rest: above the ball, or below it where the paper ends.
  const bool room = c.y - kRestHeadPx - 2.0f * kAnchorHotR >= static_cast<float>(canvasBounds().getY());
  const auto rest = c.translated(0.0f, room ? -kRestHeadPx : kRestHeadPx);
  if (at_rest(b)) {
    return rest;
  }
  // The tip, drawn from the ball's centre as the ball is (the pebble above its point).
  float tx = 0.0f, ty = 0.0f;
  const auto tip = throw_tip(b);
  worldToScreen(tip.x, tip.y, tx, ty);
  float px = 0.0f, py = 0.0f;
  worldToScreen(b.init.x0, b.init.y0, px, py);
  juce::Point<float> head{c.x + (tx - px), c.y + (ty - py)};
  // A short throw: its head kept clear of the ball, along the throw.
  const float len = head.getDistanceFrom(c);
  if (len < kRestHeadPx && len > 0.0f) {
    head = c + (head - c) * (kRestHeadPx / len);
  } else if (len <= 0.0f) {
    head = rest;
  }
  return head;
}

bool BounceView::throwAnchorShown(int ball) const {
  const int count = static_cast<int>(edit_setup_.balls.size());
  if (ball < 0 || ball >= count) {
    return false;
  }
  if (!at_rest(edit_setup_.balls[static_cast<std::size_t>(ball)]) || ball == selected_ball_ ||
      ball == hover_ball_) {
    return true;
  }
  const auto c = ballCentre(ball);
  const auto a = throwHead(ball);
  for (int i = 0; i < count; ++i) {
    const auto o = ballCentre(i);
    if (i != ball && (o.getDistanceFrom(c) < kAnchorClearPx || o.getDistanceFrom(a) < kAnchorClearPx)) {
      return false;
    }
  }
  return true;
}

void BounceView::updateHover(std::optional<juce::Point<float>> at) {
  int ball = -1;
  bool on_throw = false;
  if (at && !proc_.isPlaying() && !drag_.valid() && !drawing_line_) {
    const auto h = hitTestHandle(at->x, at->y);
    if (h.ball >= 0) {
      ball = h.ball;
      on_throw = h.throw_head;
    } else if (hover_ball_ >= 0 && hover_ball_ < static_cast<int>(edit_setup_.balls.size())) {
      // On the way from a ball to its anchor (shown for it alone where balls are crowded).
      juce::Point<float> near;
      const juce::Line<float> stem(ballCentre(hover_ball_), throwHead(hover_ball_));
      if (stem.getDistanceFromPoint(*at, near) <= kHeadHitPx) {
        ball = hover_ball_;
      }
    }
  }
  setMouseCursor(on_throw ? juce::MouseCursor::DraggingHandCursor : juce::MouseCursor::NormalCursor);
  if (ball != hover_ball_ || on_throw != hover_throw_) {
    hover_ball_ = ball;
    hover_throw_ = on_throw;
    repaint(canvasBounds());
  }
}

double BounceView::playGravity() const {
  auto* lock = proc_.parameters().getParameter(param_id::kTempoLock);
  auto* fall = proc_.parameters().getParameter(param_id::kFall);
  if (lock != nullptr && fall != nullptr && lock->convertFrom0to1(lock->getValue()) > 0.5f) {
    const auto ref = tempo_lock_reference(edit_setup_);
    const double beats = fall_beats_from_index(
        static_cast<int>(std::lround(fall->convertFrom0to1(fall->getValue()))));
    if (ref.problem == LockProblem::None && beats > 0.0) {
      return lock_gravity(ref.height, beats); // as the audio thread will (RtEngine::gravity_for)
    }
  }
  return edit_setup_.gravity;
}

void BounceView::showFlight(int ball) {
  path_ball_ = ball >= 0 && ball < static_cast<int>(edit_setup_.balls.size()) ? ball : -1;
  refreshPath();
  repaint(canvasBounds());
}

FirstFlight BounceView::flightShown() const {
  FirstFlight f;
  if (path_ && !path_->hits.empty()) {
    const auto& h = path_->hits.front();
    f.hit = true;
    f.t = h.t;
    f.at = h.at;
  }
  return f;
}

double BounceView::beatsPerPhysicsSecond() const {
  auto* lock = proc_.parameters().getParameter(param_id::kTempoLock);
  const bool locked = ctx_.fall.ok() && lock != nullptr && lock->getValue() > 0.5f;
  return beats_per_physics_second(locked, ctx_.bpm);
}

// Pixels within which two hits of a path count as nearly the same (the gap drawn).
constexpr float kPathGapPx = 24.0f;

void BounceView::refreshPath() {
  int want = -1; // the ball whose path to draw
  if (proc_.isPlaying()) {
    path_ball_ = selected_ball_; // a path kept through a line edit does not come back
  } else if (path_ball_ < static_cast<int>(edit_setup_.balls.size())) {
    want = path_ball_;
  }
  if (want >= 0 && edit_setup_.balls[static_cast<std::size_t>(want)].on_curve) {
    want = -1; // it rolls along the line: no flight to draw
  }
  const double g = playGravity();
  const float width = static_cast<float>(canvasBounds().getWidth());
  PreviewOptions o;
  o.near = width > 0.0f ? snap_threshold_world_x(vp_.x_min, vp_.x_max, width, kPathGapPx) : 0.0;
  o.pitch = &ctx_.pitch;
  // Everything the path depends on, as numbers (none: no path).
  std::vector<double> key;
  if (want >= 0) {
    const auto& ball = edit_setup_.balls[static_cast<std::size_t>(want)];
    key = {g, o.near, static_cast<double>(want), static_cast<double>(ball.ball_id),
           ball.init.x0, ball.init.y0, ball.init.vx, ball.init.vy,
           ball.restitution, ball.motion.gravity};
    for (const auto& seg : edit_setup_.curve.segments) {
      key.push_back(static_cast<double>(seg.kind));
      for (const auto& c : seg.control) {
        key.push_back(c.x);
        key.push_back(c.y);
      }
    }
  }
  if (key == path_key_ && ctx_.pitch == path_pitch_) {
    return;
  }
  path_key_ = std::move(key);
  path_pitch_ = ctx_.pitch;
  path_.reset();
  if (want >= 0) {
    path_ = preview_path(edit_setup_, want, g, o);
  }
  repaint(canvasBounds());
}

juce::String BounceView::loopLabel() const {
  if (!path_ || !path_->closed()) {
    return {};
  }
  const auto& p = *path_;
  const int hits = p.loop_hits();
  const double beats = std::round(p.loop_seconds() * beatsPerPhysicsSecond() * 1000.0) / 1000.0;
  return "a loop of " + juce::String(hits) + (hits == 1 ? " hit" : " hits") + ", every " +
         juce::String(format_coordinate(beats)) + (beats == 1.0 ? " beat" : " beats");
}

// The path ahead: each flight dotted through the ball's centres, fading hit by hit; each hit
// ringed on the line (a right-angle sign instead where the ball leaves square on it) and
// named by its note; the gap, where the path nearly rejoins itself, in the accent; a closed
// path's loop as one solid line. A ball that meets no line again runs off the paper.
void BounceView::paintPath(juce::Graphics& g) const {
  if (!path_ || !path_->valid) {
    return;
  }
  const auto paper = ink_canvas_.paper();
  const auto accent = accent_for(paper);
  const float lift = static_cast<float>(ink::kPebbleRadius); // the pebble above its point
  const auto clip = canvasBounds().toFloat().expanded(8.0f);
  const auto font = InkLookAndFeel::type(10.0f);
  const auto screen = [&](double wx, double wy) {
    float sx = 0.0f, sy = 0.0f;
    worldToScreen(wx, wy, sx, sy);
    return juce::Point<float>{sx, sy};
  };
  const auto fade = [](int k) {
    return 0.6f * (1.0f - 0.7f * static_cast<float>(k) / static_cast<float>(kPreviewHits));
  };
  const auto& p = *path_;
  const int n = static_cast<int>(p.hits.size());
  const bool closed = p.closed();
  const int loop_from = closed ? p.gap.first : n;
  const int loop_to = closed ? p.gap.again : n;
  juce::Point<float> last{-1.0e9f, -1.0e9f};
  // One flight, `seconds` long: dots 6 px apart, or (a closed path's loop) a solid line.
  const auto flight = [&](const bounce::core::engine::BallisticInit& f, double seconds,
                          float alpha, bool solid) {
    constexpr int steps = 160;
    juce::Path line;
    g.setColour(overlayInk(alpha));
    for (int i = 0; i <= steps; ++i) {
      const auto w = bounce::core::engine::position_at_time(f, seconds * i / steps);
      if (w.y < vp_.y_min - 1.0) {
        break; // off the paper's foot
      }
      auto at = screen(w.x, w.y);
      at.y -= lift;
      if (solid) {
        if (i == 0) {
          line.startNewSubPath(at);
        } else {
          line.lineTo(at);
        }
      } else if (at.getDistanceFrom(last) >= 6.0f) {
        if (clip.contains(at)) {
          g.fillEllipse(at.x - 1.2f, at.y - 1.2f, 2.4f, 2.4f);
        }
        last = at;
      }
    }
    if (solid) {
      g.setColour(accent.withAlpha(0.9f));
      g.strokePath(line, juce::PathStrokeType(1.6f, juce::PathStrokeType::curved,
                                              juce::PathStrokeType::rounded));
    }
  };
  // Flight k ends at hit k. A closed path is drawn up to the hit that repeats.
  for (int k = 0; k < n && k <= loop_to; ++k) {
    const auto& hit = p.hits[static_cast<std::size_t>(k)];
    const auto& from = k == 0 ? p.start : p.hits[static_cast<std::size_t>(k - 1)].leave;
    const double t0 = k == 0 ? 0.0 : p.hits[static_cast<std::size_t>(k - 1)].t;
    flight(from, hit.t - t0, fade(k), closed && k > loop_from);
  }
  if (!closed && (p.end == PathEnd::Lost || p.end == PathEnd::Horizon)) {
    // What follows the last hit: a flight that meets no line (or not for a long time).
    flight(n > 0 ? p.hits.back().leave : p.start, 20.0, fade(n), false);
  }
  // The hits, earliest first; one mark for hits on the same spot.
  std::vector<juce::Point<float>> marked;
  g.setFont(font);
  for (int k = 0; k < n && k < loop_to; ++k) {
    const auto& hit = p.hits[static_cast<std::size_t>(k)];
    const auto at = screen(hit.at.x, hit.at.y);
    if (!clip.contains(at) ||
        std::any_of(marked.begin(), marked.end(),
                    [&](juce::Point<float> m) { return m.getDistanceFrom(at) < 3.0f; })) {
      continue;
    }
    const bool label = std::none_of(marked.begin(), marked.end(), [&](juce::Point<float> m) {
      return m.getDistanceFrom(at) < 14.0f;
    });
    marked.push_back(at);
    // The normal on screen (y runs down), and the line's direction there.
    auto ns = screen(hit.at.x + 0.01 * hit.normal.x, hit.at.y + 0.01 * hit.normal.y) - at;
    const float len = ns.getDistanceFromOrigin();
    ns = len > 0.0f ? ns / len : juce::Point<float>{0.0f, -1.0f};
    const juce::Point<float> ts{-ns.y, ns.x};
    g.setColour(k >= loop_from ? accent.withAlpha(0.9f) : overlayInk(fade(k) + 0.15f));
    if (hit.is_square()) {
      juce::Path sign;
      sign.startNewSubPath(at + ts * 8.0f);
      sign.lineTo(at + ts * 8.0f + ns * 8.0f);
      sign.lineTo(at + ns * 8.0f);
      g.strokePath(sign, juce::PathStrokeType(1.2f));
    } else {
      g.drawEllipse(at.x - 4.0f, at.y - 4.0f, 8.0f, 8.0f, 1.2f);
    }
    if (label && hit.note >= 0) {
      const juce::String name(note_name(hit.note).c_str());
      const float tw = juce::GlyphArrangement::getStringWidth(font, name) + 4.0f;
      const auto mid = at - ns * 14.0f; // under the line
      const juce::Rectangle<float> box(mid.x - 0.5f * tw, mid.y - 6.0f, tw, 12.0f);
      g.setColour(paper_colour(paper).withAlpha(0.8f));
      g.fillRect(box);
      g.setColour(overlayInk(0.8f));
      g.drawText(name, box, juce::Justification::centred, false);
    }
  }
  if (p.gap.found() && !closed) {
    // The gap: from the earlier hit to the later one that nearly repeats it.
    const auto& a = p.hits[static_cast<std::size_t>(p.gap.first)].at;
    const auto& b = p.hits[static_cast<std::size_t>(p.gap.again)].at;
    const auto sa = screen(a.x, a.y);
    const auto sb = screen(b.x, b.y);
    g.setColour(accent.withAlpha(0.95f));
    juce::Path gap;
    gap.startNewSubPath(sa);
    gap.lineTo(sb);
    g.strokePath(gap, juce::PathStrokeType(3.0f, juce::PathStrokeType::curved,
                                           juce::PathStrokeType::rounded));
    g.fillEllipse(sa.x - 2.0f, sa.y - 2.0f, 4.0f, 4.0f);
  }
  // A closed path: how long its loop is, beside the ball.
  if (const auto text = loopLabel(); text.isNotEmpty()) {
    const auto c = ballCentre(path_ball_);
    const auto words = InkLookAndFeel::type(12.0f, juce::Font::italic);
    g.setFont(words);
    const float tw = juce::GlyphArrangement::getStringWidth(words, text) + 2.0f;
    float tx = c.x + 14.0f;
    if (tx + tw > static_cast<float>(canvasBounds().getRight()) - 4.0f) {
      tx = c.x - 14.0f - tw;
    }
    const juce::Rectangle<float> box(tx, c.y - 34.0f, tw, 14.0f);
    g.setColour(paper_colour(paper).withAlpha(0.85f));
    g.fillRect(box.expanded(2.0f, 0.0f));
    g.setColour(accent);
    g.drawText(text, box, juce::Justification::centredLeft, false);
  }
}

void BounceView::ballNotice(BallEditResult why) {
  switch (why) {
  case BallEditResult::Done:
  case BallEditResult::Unchanged:
    return;
  case BallEditResult::NotSingle:
    say("only a single ball can be moved, thrown or removed: drag one off the ball line first");
    return;
  case BallEditResult::NotOnLine:
    say("that ball is not on the ball line");
    return;
  case BallEditResult::Full:
    say("up to 100 balls and 100 lines");
    return;
  case BallEditResult::LastBall:
    say("the last ball stays: Balls is at least 1");
    return;
  case BallEditResult::SparesWait:
    say("single balls are out of play (Balls lowered): raise Balls to bring them back first");
    return;
  case BallEditResult::LastLine:
    say("the only ball line stays: it sets the tempo");
    return;
  }
}

void BounceView::ballsEdited() {
  setup_pending_ = true;
  handOverSetup();
  if (selected_ball_ >= static_cast<int>(edit_setup_.balls.size())) {
    selectBall(-1);
  }
  if (ball_keys_ != nullptr) {
    ball_keys_->describe();
  }
  updateParts(); // the Balls number now
  repaint(canvasBounds());
}

bool BounceView::takeBallOff(int ball, double wx, double wy) {
  if (proc_.isPlaying()) {
    say("pause to place the balls");
    return false;
  }
  handOverSetup();
  int out = -1;
  const auto r = take_off_line(edit_setup_, ball, {wx, wy}, out);
  ballNotice(r);
  if (r != BallEditResult::Done) {
    return false;
  }
  selectBall(out);
  ballsEdited();
  say("a single ball: drag it to move it, pull its small ring to throw it");
  return true;
}

bool BounceView::addBallAt(float view_x, float view_y) {
  if (proc_.isPlaying()) {
    say("pause to place the balls");
    return false;
  }
  if (!canvasBounds().withBottom(noteNamesBand().getY()).toFloat().contains(view_x, view_y)) {
    return false; // the keyboard's band is not the paper
  }
  handOverSetup();
  double wx = 0.0, wy = 0.0;
  screenToWorld(view_x, view_y, wx, wy);
  const auto room = drag_room(vp_);
  wx = std::clamp(wx, room.x_min, room.x_max);
  wy = std::clamp(wy, room.y_min, room.y_max);
  // On a ball line (as a ball dropped there): the line's, at that spot or in its slot.
  int line = -1;
  float best = kDropOnLinePx;
  for (int i = 0; i < edit_setup_.lineCount() && edit_setup_.spare_singles.empty(); ++i) {
    juce::Point<float> near;
    const float d = screenLine(edit_setup_.ballLine(i)).getDistanceFromPoint({view_x, view_y}, near);
    if (d <= best) {
      best = d;
      line = i;
    }
  }
  auto next = edit_setup_;
  int out = -1;
  auto r = add_single(next, {wx, wy}, out);
  if (r == BallEditResult::Done && line >= 0) {
    const auto on = next.ballLine(line);
    double t = on.nearest_t({wx, wy});
    const double slot_t = return_arranged_spot(next, line, t);
    float sx = 0.0f, sy = 0.0f, ax = 0.0f, ay = 0.0f;
    worldToScreen(on.at(t).x, on.at(t).y, sx, sy);
    worldToScreen(on.at(slot_t).x, on.at(slot_t).y, ax, ay);
    if (juce::Point<float>(sx, sy).getDistanceFrom({ax, ay}) <= kSlotSnapPx) {
      t = slot_t;
    }
    r = return_to_line(next, out, line, t);
  }
  ballNotice(r);
  if (r != BallEditResult::Done) {
    return false;
  }
  edit_setup_ = std::move(next);
  if (line >= 0) {
    selectBall(-1);
    ballsEdited();
    say("a ball added on the ball line: " + juce::String(edit_setup_.ballLine(line).count) +
        " on it");
  } else {
    selectBall(out);
    ballsEdited();
    say("a ball added: drag it to move it, pull its small ring to throw it");
  }
  return true;
}

bool BounceView::returnBall(int ball, int line, double t) {
  if (proc_.isPlaying()) {
    say("pause to place the balls");
    return false;
  }
  handOverSetup();
  if (t < 0.0 && is_single(edit_setup_, ball) && line >= 0 && line < edit_setup_.lineCount()) {
    const auto& b = edit_setup_.balls[static_cast<std::size_t>(ball)].init;
    t = return_arranged_spot(edit_setup_, line, edit_setup_.ballLine(line).nearest_t({b.x0, b.y0}));
  }
  const auto r = return_to_line(edit_setup_, ball, line, t);
  ballNotice(r);
  if (r != BallEditResult::Done) {
    return false;
  }
  selectBall(-1);
  ballsEdited();
  say("back on the ball line: " + juce::String(edit_setup_.ballLine(line).count) + " on it");
  return true;
}

void BounceView::openBallPanel(int ball) {
  selectBall(ball, ball == selected_ball_ && selected_throw_);
  ball_panel_open_ = selected_ball_ >= 0;
  ball_panel_->sync();
  repaint(canvasBounds());
}

void BounceView::closeBallPanel() {
  ball_panel_open_ = false;
  ball_panel_->sync();
  repaint(canvasBounds());
}

namespace {
enum BallMenuItem { kBallSet = 1, kBallAtRest, kBallBackOnLine, kBallRemove };
} // namespace

juce::PopupMenu BounceView::ballMenu(int ball) const {
  juce::PopupMenu menu;
  if (ball < 0 || ball >= static_cast<int>(edit_setup_.balls.size())) {
    return menu;
  }
  const bool stopped = !proc_.isPlaying();
  const bool single = is_single(edit_setup_, ball);
  const auto& init = edit_setup_.balls[static_cast<std::size_t>(ball)].init;
  menu.addItem(juce::PopupMenu::Item(juce::String::fromUTF8("Set…")).setID(kBallSet));
  if (single) {
    menu.addSeparator();
    menu.addItem(juce::PopupMenu::Item("At rest")
                     .setID(kBallAtRest)
                     .setEnabled(stopped && (init.vx != 0.0 || init.vy != 0.0)));
    menu.addItem(juce::PopupMenu::Item("Back on the ball line")
                     .setID(kBallBackOnLine)
                     .setEnabled(stopped && edit_setup_.lineCount() > 0 &&
                                 edit_setup_.spare_singles.empty()));
    menu.addItem(juce::PopupMenu::Item("Remove").setID(kBallRemove).setEnabled(stopped));
  }
  return menu;
}

bool BounceView::chooseFromBallMenu(int ball, int id) {
  if (ball < 0 || ball >= static_cast<int>(edit_setup_.balls.size())) {
    return false;
  }
  switch (id) {
  case kBallSet:
    openBallPanel(ball);
    return true;
  case kBallAtRest:
    return throwBall(ball, 0.0, 0.0);
  case kBallBackOnLine: {
    // Onto the nearest ball line, in its arranged slot.
    const auto& init = edit_setup_.balls[static_cast<std::size_t>(ball)].init;
    const bounce::core::curve::Vec2 at{init.x0, init.y0};
    int best = 0;
    double least = std::numeric_limits<double>::infinity();
    for (int i = 0; i < edit_setup_.lineCount(); ++i) {
      const auto line = edit_setup_.ballLine(i);
      const auto q = line.at(line.nearest_t(at));
      const double d = std::hypot(q.x - at.x, q.y - at.y);
      if (d < least) {
        least = d;
        best = i;
      }
    }
    return returnBall(ball, best);
  }
  case kBallRemove:
    return removeBall(ball);
  default:
    return false;
  }
}

void BounceView::showBallMenu(int ball, juce::Point<int> screen_at) {
  auto menu = ballMenu(ball);
  if (menu.getNumItems() == 0) {
    return;
  }
  menu.setLookAndFeel(&getLookAndFeel());
  juce::Component::SafePointer<BounceView> safe(this);
  menu.showMenuAsync(
      juce::PopupMenu::Options()
          .withTargetScreenArea({screen_at.x, screen_at.y, 1, 1})
          .withMinimumWidth(160),
      [safe, ball](int id) {
        if (safe != nullptr && id != 0) {
          safe->chooseFromBallMenu(ball, id);
        }
      });
}

bool BounceView::removeBall(int ball) {
  if (proc_.isPlaying()) {
    say("pause to place the balls");
    return false;
  }
  handOverSetup();
  const auto r = remove_single(edit_setup_, ball);
  ballNotice(r);
  if (r != BallEditResult::Done) {
    return false;
  }
  selectBall(-1);
  ballsEdited();
  say("ball removed: " + juce::String(static_cast<int>(edit_setup_.balls.size())) + " left");
  return true;
}

void BounceView::selectLine(int line) {
  const int l = line >= 0 && line < edit_setup_.lineCount() ? line : -1;
  if (l == selected_line_) {
    return;
  }
  selected_line_ = l;
  if (l >= 0) {
    selectBall(-1); // one thing chosen at a time
    selectPoint(-1);
    selectMiddle(-1);
  }
  repaint(canvasBounds());
}

bool BounceView::removeLine(int line) {
  if (proc_.isPlaying()) {
    say("pause to edit the ball lines");
    return false;
  }
  handOverSetup();
  const int balls = line >= 0 && line < edit_setup_.lineCount() ? edit_setup_.ballLine(line).count : 0;
  const auto r = remove_ball_line(edit_setup_, line);
  ballNotice(r);
  if (r != BallEditResult::Done) {
    return false;
  }
  selected_line_ = -1;
  selectBall(-1);
  ballsEdited();
  juce::String what = "ball line removed";
  if (balls > 0) {
    what << " with its " << (balls == 1 ? juce::String("ball") : juce::String(balls) + " balls");
  }
  if (line == 0) {
    what << "; the next line sets the tempo now";
  }
  say(what);
  return true;
}

bool BounceView::throwBall(int ball, double vx, double vy) {
  if (proc_.isPlaying()) {
    say("pause to place the balls");
    return false;
  }
  handOverSetup();
  const auto r = throw_single(edit_setup_, ball, {vx, vy});
  ballNotice(r);
  if (r == BallEditResult::Unchanged && vx == 0.0 && vy == 0.0) {
    say("that ball is at rest already: pull its small ring to throw it");
  }
  if (r != BallEditResult::Done) {
    return false;
  }
  ballsEdited();
  if (vx == 0.0 && vy == 0.0) {
    say("at rest: it drops straight down");
  }
  return true;
}

void BounceView::resetBalls() {
  if (proc_.isPlaying()) {
    return;
  }
  syncFromParameters();
  reset_balls(edit_setup_);
  selectBall(-1);
  fall_dirty_ = true;
  ballsEdited();
  say("balls reset to the default line");
}

juce::Line<float> BounceView::screenLine(const BallLine& line) const {
  float ax, ay, bx, by;
  worldToScreen(line.p0.x, line.p0.y, ax, ay);
  worldToScreen(line.p1.x, line.p1.y, bx, by);
  return {ax, ay, bx, by};
}

BallLine BounceView::draggedLine() const {
  return drawing_line_ ? draft_line_ : edit_setup_.ballLine(drag_.line);
}

std::vector<bounce::core::curve::Vec2> BounceView::linePeers(int skip) const {
  std::vector<bounce::core::curve::Vec2> peers;
  for (int i = 0; i < edit_setup_.lineCount(); ++i) {
    if (i != skip) {
      const auto line = edit_setup_.ballLine(i);
      peers.push_back(line.p0);
      peers.push_back(line.p1);
    }
  }
  return peers;
}

// A single Motion-style number follows the nearest line. Its parameter is local
// to the view. Only the resulting total is a host parameter.
class BounceView::LineCount final : public DragNumber {
public:
  explicit LineCount(BounceView& view)
      : DragNumber(view.look_, view.ctx_, "Line balls", view.count_link_,
                   Spec{1, 4, false, [](float v) {
                     const int n = juce::roundToInt(v);
                     return juce::String(n) + (n == 1 ? " ball" : " balls");
                   }}), view_(view) {
    setDrawing();
    setTip("Drag up or down, or double-click to type. Set an extra line to 0 to remove it.");
  }

  void showLine(int index) {
    if (index == line_) {
      return;
    }
    line_ = index;
    if (index >= 0) {
      setBounds(view_.lineCountBounds(index));
      sync();
    }
    setVisible(index >= 0);
  }

  void sync() {
    if (line_ < 0) {
      return;
    }
    const auto& s = view_.edit_setup_;
    if (view_.proc_.isPlaying() || line_ >= s.lineCount()) {
      showLine(-1);
      return;
    }
    const auto count = s.ballLine(line_).count;
    auto& p = view_.count_link_.param();
    p.setValue(p.convertTo0to1(static_cast<float>(count))); // silent, including after clamping
    refresh();
  }

  bool editing() const { return view_.count_link_.active() || getNumChildComponents() > 0; }

  void edit(float value, bool finished) {
    auto& s = view_.edit_setup_;
    if (line_ < 0 || line_ >= s.lineCount() || view_.proc_.isPlaying()) {
      return;
    }
    const int delta = juce::roundToInt(value) - s.ballLine(line_).count;
    const bool erase = finished && line_ > 0 && juce::roundToInt(value) == 0;
    if (!erase && (finished || delta == 0)) {
      return;
    }
    const auto result = change_line_balls(s, line_, delta, erase);
    if (result == BallEditResult::Done) {
      if (erase) {
        showLine(-1);
      }
      view_.selectBall(-1);
      view_.ballsEdited();
    } else {
      view_.ballNotice(result);
    }
    sync();
  }

private:
  BounceView& view_;
  int line_ = -1;
};

juce::Rectangle<int> BounceView::lineCountBounds(int index) const {
  constexpr float w = 80, h = 24, gap = 16;
  const auto area = canvasBounds().withBottom(noteNamesBand().getY()).reduced(3).toFloat();
  std::vector<juce::Point<float>> handles;
  const auto remember = [&](bounce::core::curve::Vec2 p) {
    const auto at = onPaper(p.x, p.y);
    handles.emplace_back(static_cast<float>(at.x), static_cast<float>(at.y));
  };
  for (const auto& p : linePeers()) {
    remember(p);
  }
  for (const auto& piece : edit_setup_.curve.segments) {
    for (int c = 0; c < 3; ++c) {
      remember(piece.control[static_cast<std::size_t>(c)]);
    }
  }
  for (int i = 0; i < static_cast<int>(edit_setup_.balls.size()); ++i) {
    handles.push_back(ballCentre(i));
    if (throwAnchorShown(i)) {
      handles.push_back(throwHead(i));
    }
  }
  const auto line = edit_setup_.ballLine(index);
  auto a = onPaper(line.p0.x, line.p0.y);
  auto b = onPaper(line.p1.x, line.p1.y);
  if (a.x > b.x) {
    std::swap(a, b);
  }
  const float x = static_cast<float>(b.x), y = static_cast<float>(b.y);
  const juce::Rectangle<float> candidates[] = {
      {x + gap, y - h / 2, w, h},
      {static_cast<float>(a.x) - gap - w, static_cast<float>(a.y) - h / 2, w, h},
      {x - w / 2, y + gap, w, h}, {x - w / 2, y - gap - h, w, h}};
  for (auto candidate : candidates) {
    candidate = candidate.constrainedWithin(area);
    const auto margin = candidate.expanded(kHitPx);
    if (std::none_of(handles.begin(), handles.end(), [&](auto p) { return margin.contains(p); })) {
      return candidate.toNearestInt();
    }
  }
  return candidates[2].constrainedWithin(area).toNearestInt();
}

void BounceView::mouseMove(const juce::MouseEvent& e) {
  updateHover(e.position);
  if (proc_.isPlaying() || line_count_->editing() || drag_.valid() || drawing_line_) {
    return;
  }
  // Bridge the gap between the endpoint and the number.
  if (line_count_->isVisible() && line_count_->getBounds().expanded(8).contains(e.getPosition())) {
    return;
  }
  float best = 20.0f;
  int closest = -1;
  if (canvasBounds().contains(e.getPosition())) {
    for (int i = 0; i < edit_setup_.lineCount(); ++i) {
      juce::Point<float> near;
      const auto line = edit_setup_.ballLine(i);
      const float d = screenLine(line).getDistanceFromPoint(e.position, near);
      if (d < best) {
        best = d;
        closest = i;
      }
    }
  }
  line_count_->showLine(closest);
}

void BounceView::mouseExit(const juce::MouseEvent& e) {
  updateHover({});
  if (!line_count_->editing() && !line_count_->getBounds().expanded(3).contains(e.getPosition())) {
    line_count_->showLine(-1);
  }
}

void BounceView::snapToLoop(int ball, bool throw_head, bool hold_a, bool hold_b, double& a,
                            double& b) {
  loop_snap_ = {};
  if (hold_a && hold_b) {
    return; // both values are held: nothing is left to move
  }
  // The view's pixels a world unit; a throw's arrow is its speed × kThrowArrowSeconds long.
  float x0 = 0.0f, y0 = 0.0f, x1 = 0.0f, y1 = 0.0f;
  worldToScreen(0.0, 0.0, x0, y0);
  worldToScreen(1.0, 1.0, x1, y1);
  const double scale = throw_head ? kThrowArrowSeconds : 1.0;
  LoopAsk ask;
  ask.drag = throw_head ? (hold_b ? LoopDrag::ThrowX : hold_a ? LoopDrag::ThrowY : LoopDrag::Throw)
                        : (hold_b ? LoopDrag::PlaceX : hold_a ? LoopDrag::PlaceY : LoopDrag::Place);
  ask.a = a;
  ask.b = b;
  ask.px_per_a = static_cast<double>(std::abs(x1 - x0)) * scale;
  ask.px_per_b = static_cast<double>(std::abs(y1 - y0)) * scale;
  loop_snap_ = loop_snapper_.snap(edit_setup_, ball, playGravity(), ask);
  if (loop_snap_.found) {
    a = loop_snap_.a;
    b = loop_snap_.b;
  }
}

void BounceView::ballDragTo(const DragInput& in, bool free) {
  const auto r = canvasBounds();
  const auto room = drag_room(vp_);
  double wx = 0.0, wy = 0.0, down_x = 0.0, down_y = 0.0;
  screenToWorld(in.at.x, in.at.y, wx, wy);
  screenToWorld(in.down.x, in.down.y, down_x, down_y);
  peer_snap_active_ = false;
  peer_snap_show_x_ = false;
  peer_snap_show_y_ = false;
  proportions_ = {};
  drop_line_ = -1;
  curve_snap_ = false;
  drag_moved_ = true;
  if (drag_.throw_head) {
    if (is_line_ball(edit_setup_, drag_.ball)) {
      // A ball of the ball line pulled by its anchor: only a single ball is thrown (the line's
      // are at rest), so it comes off the line where it is; the others stay.
      const auto& at = edit_setup_.balls[static_cast<std::size_t>(drag_.ball)].init;
      const int line = line_of_ball(edit_setup_, drag_.ball);
      const double t = line_spot(edit_setup_, drag_.ball);
      int out = -1;
      if (take_off_line(edit_setup_, drag_.ball, {at.x0, at.y0}, out) != BallEditResult::Done) {
        return;
      }
      pulled_line_ = line;
      pulled_t_ = t;
      hover_ball_ = -1; // the balls are numbered afresh
      hover_throw_ = false;
      drag_.ball = out;
      selectBall(out, true);
      if (isShowing()) {
        ball_keys_->grabKeyboardFocus();
      }
    }
    // The head goes where the hand is: the tip under it (drawn from the ball's centre). One
    // grabbed on the paper's edge moves by the hand's motion from where it really lies.
    const auto hand = in.at + throw_grab_;
    const int b = drag_.ball;
    const auto& init = edit_setup_.balls[static_cast<std::size_t>(b)].init;
    const auto c = ballCentre(b);
    double tx = 0.0, ty = 0.0;
    float px = 0.0f, py = 0.0f;
    worldToScreen(init.x0, init.y0, px, py);
    screenToWorld(hand.x - (c.x - px), hand.y - (c.y - py), tx, ty);
    tx = std::clamp(tx, room.x_min, room.x_max);
    ty = std::clamp(ty, room.y_min, room.y_max);
    auto v = throw_from_tip(edit_setup_.balls[static_cast<std::size_t>(b)], {tx, ty});
    // A ball on the drawn line is thrown along it (throw_single()): no level or upright throw.
    const bool rolls = edit_setup_.balls[static_cast<std::size_t>(b)].on_curve;
    if (!free) {
      // Back onto the ball: at rest. Within 4 px of level or upright: exactly so.
      if (hand.getDistanceFrom(c) < kRestSnapPx) {
        v = {0.0, 0.0};
      } else if (!rolls) {
        if (std::abs(hand.y - c.y) < kZoneSnapPx) {
          v.y = 0.0;
          peer_snap_show_y_ = true;
          peer_snap_guide_y_ = init.y0;
        }
        if (std::abs(hand.x - c.x) < kZoneSnapPx) {
          v.x = 0.0;
          peer_snap_show_x_ = true;
          peer_snap_guide_x_ = init.x0;
        }
      }
    }
    loop_snap_ = {};
    if (!free && !rolls && (v.x != 0.0 || v.y != 0.0)) {
      // Then to a throw that closes the ball's path, along what the exact snaps leave free.
      snapToLoop(b, true, peer_snap_show_x_, peer_snap_show_y_, v.x, v.y);
      if (loop_snap_.found && v.y == 0.0 && !peer_snap_show_y_) {
        peer_snap_show_y_ = true; // the loop is a level throw: the guide says so
        peer_snap_guide_y_ = init.y0;
      }
      if (loop_snap_.found && v.x == 0.0 && !peer_snap_show_x_) {
        peer_snap_show_x_ = true;
        peer_snap_guide_x_ = init.x0;
      }
    }
    peer_snap_active_ = peer_snap_show_x_ || peer_snap_show_y_;
    throw_single(edit_setup_, b, v);
    refreshPath();
    setup_pending_ = true;
    repaint(r);
    return;
  }
  // The ball moves by the hand's motion from where it was grabbed (B7.6's way: a ball pinned
  // on the paper's edge does not jump to the hand).
  wx = std::clamp(drag_from_x_ + (wx - down_x), room.x_min, room.x_max);
  wy = std::clamp(drag_from_y_ + (wy - down_y), room.y_min, room.y_max);
  const double hand_x = wx, hand_y = wy; // before any snap
  if (!is_single(edit_setup_, drag_.ball)) {
    // D61: a ball of the ball line dragged: single while it is held (the line's others stay
    // where they are); let go on a ball line, it is the line's again, where it lies.
    int out = -1;
    if (take_off_line(edit_setup_, drag_.ball, {wx, wy}, out) != BallEditResult::Done) {
      return;
    }
    drag_.ball = out;
    selectBall(out);
    if (isShowing()) {
      ball_keys_->grabKeyboardFocus();
    }
  }
  bool held_x = false, held_y = false; // a peer's place or height holds the ball's
  if (!free) {
    // The line's points' snaps: the other balls' and the ball line ends' heights and places,
    // their mirror, the centre.
    auto peers = linePeers();
    for (int i = edit_setup_.line_count; i < static_cast<int>(edit_setup_.balls.size()); ++i) {
      if (i != drag_.ball) {
        const auto& o = edit_setup_.balls[static_cast<std::size_t>(i)].init;
        peers.push_back({o.x0, o.y0});
      }
    }
    const double asked_y = wy;
    const auto snap =
        apply_curve_peer_snaps(wx, wy, peers, snapThresholdWorldX(), snapThresholdWorldY());
    wx = snap.x;
    wy = snap.y;
    held_x = snap.snapped_x;
    held_y = snap.snapped_y;
    peer_snap_show_y_ = snap.snapped_y;
    peer_snap_show_x_ = snap.snapped_x && !snap.snapped_center;
    peer_snap_guide_y_ = snap.guide_y;
    peer_snap_guide_x_ = snap.guide_x;
    if (snap.snapped_x) {
      // Straight over or under another single ball: its height over the line under them a
      // simple share of the other's (½, ⅓ … or 2, 3 times), unless a peer's height is nearer.
      ProportionView pv;
      pv.px_per_y = static_cast<double>(r.getHeight()) / (vp_.y_max - vp_.y_min);
      pv.catch_px = kZoneSnapPx;
      ProportionSnap best;
      for (int i = edit_setup_.line_count; i < static_cast<int>(edit_setup_.balls.size()); ++i) {
        const auto& o = edit_setup_.balls[static_cast<std::size_t>(i)].init;
        if (i == drag_.ball || o.x0 != wx) {
          continue;
        }
        const double floor = line_height_below(edit_setup_, wx, o.y0);
        const auto share = find_height_share(floor, o.y0, asked_y, pv, room.y_min, room.y_max);
        if (share.found() && (!best.found() || share.distance < best.distance)) {
          best = share;
        }
      }
      if (best.found() && (!snap.snapped_y || best.distance < std::abs(asked_y - snap.y))) {
        wy = best.value;
        held_y = true;
        peer_snap_show_y_ = false;
        proportions_.y = best;
      }
    }
    peer_snap_active_ = peer_snap_show_x_ || peer_snap_show_y_;
    // Dropped here, back on the ball line? (Its point within 8 px of the dashed segment.)
    float mx, my;
    worldToScreen(wx, wy, mx, my);
    float best = kDropOnLinePx;
    for (int i = 0; i < edit_setup_.lineCount() && edit_setup_.spare_singles.empty(); ++i) {
      juce::Point<float> near;
      const float d = screenLine(edit_setup_.ballLine(i)).getDistanceFromPoint({mx, my}, near);
      if (d <= best) {
        best = d;
        drop_line_ = i;
      }
    }
    if (drop_line_ >= 0) {
      // On the line: the ball sits on it, anywhere along it; near the slot the line's others
      // leave it (where it was, when it came off this line), in it.
      const auto line = edit_setup_.ballLine(drop_line_);
      drop_t_ = line.nearest_t({wx, wy});
      drop_slot_t_ = return_arranged_spot(edit_setup_, drop_line_, drop_t_);
      const auto spot = line.at(drop_t_);
      const auto slot = line.at(drop_slot_t_);
      float sx = 0.0f, sy = 0.0f, ax = 0.0f, ay = 0.0f;
      worldToScreen(spot.x, spot.y, sx, sy);
      worldToScreen(slot.x, slot.y, ax, ay);
      drop_in_slot_ = juce::Point<float>(sx, sy).getDistanceFrom({ax, ay}) <= kSlotSnapPx;
      if (drop_in_slot_) {
        drop_t_ = drop_slot_t_;
      }
      const auto on = line.at(drop_t_);
      wx = on.x;
      wy = on.y;
      proportions_ = {};
      peer_snap_active_ = false; // the line holds the ball: no peer's guide
      peer_snap_show_x_ = false;
      peer_snap_show_y_ = false;
    } else {
      // Near the drawn line (within 8 px): on it, where it rolls. Straight over a peer's place
      // or the centre, at that x exactly (the guide stays), when that point is as near.
      float hx = 0.0f, hy = 0.0f;
      worldToScreen(hand_x, hand_y, hx, hy);
      const auto near_hand = [&](const CurvePoint& p) {
        float cx = 0.0f, cy = 0.0f;
        worldToScreen(p.at.x, p.at.y, cx, cy);
        return can_sit(p) && juce::Point<float>(hx, hy).getDistanceFrom({cx, cy}) <= kOnCurvePx;
      };
      const auto at_x = held_x ? curve_point_at_x(edit_setup_.curve, wx, hand_y) : CurvePoint{};
      const bool on_held_x = near_hand(at_x);
      const auto on = on_held_x ? at_x : nearest_curve_point(edit_setup_.curve, {hand_x, hand_y});
      if (on_held_x || near_hand(on)) {
        curve_snap_ = true;
        wx = on.at.x;
        wy = on.at.y;
        proportions_ = {};
        peer_snap_show_y_ = false;
        peer_snap_show_x_ = peer_snap_show_x_ && on_held_x;
        peer_snap_active_ = peer_snap_show_x_;
      }
    }
  }
  loop_snap_ = {};
  if (!free && drop_line_ < 0 && !curve_snap_) {
    // Then to a place that closes the ball's path, along what the peers leave free: a thrown
    // ball's, or a ball at rest's (a place from which it comes back to where it was dropped).
    snapToLoop(drag_.ball, false, held_x, held_y, wx, wy);
  }
  if (curve_snap_) {
    put_on_curve(edit_setup_, drag_.ball, {wx, wy});
  } else {
    move_single(edit_setup_, drag_.ball, {wx, wy});
  }
  refreshPath();
  setup_pending_ = true;
  repaint(r);
}

// A ball's throw: its arrow and head, or at rest its anchor, a small ring on a stem to pull
// (larger and filled under the mouse); the chosen ball ringed; the ball line lit when a dragged
// ball would go back on it; the paths ahead.
void BounceView::paintBalls(juce::Graphics& g) const {
  const auto& balls = edit_setup_.balls;
  const auto paper = ink_canvas_.paper();
  const auto accent = accent_for(paper);
  // A head: a filled arrowhead pointing along `dir` (a unit vector), its tip at `tip`.
  const auto head = [&](juce::Point<float> tip, juce::Point<float> dir, float size, bool hollow,
                        juce::Colour c) {
    const juce::Point<float> side{-dir.y, dir.x};
    const auto base = tip - dir * size;
    juce::Path p;
    p.addTriangle(tip, base + side * (size * 0.55f), base - side * (size * 0.55f));
    if (hollow) {
      g.setColour(paper_colour(paper));
      g.fillPath(p);
      g.setColour(c);
      g.strokePath(p, juce::PathStrokeType(1.2f));
    } else {
      g.setColour(c);
      g.fillPath(p);
    }
  };
  if (curve_snap_ && drag_.ball >= 0 && drag_.ball < static_cast<int>(balls.size())) {
    // Put on the drawn line: where it touches, ringed.
    const auto& at = balls[static_cast<std::size_t>(drag_.ball)].init;
    float sx = 0.0f, sy = 0.0f;
    worldToScreen(at.x0, at.y0, sx, sy);
    g.setColour(paper_colour(paper));
    g.fillEllipse(sx - 4.0f, sy - 4.0f, 8.0f, 8.0f);
    g.setColour(accent);
    g.drawEllipse(sx - 4.0f, sy - 4.0f, 8.0f, 8.0f, 1.5f);
  }
  if (drop_line_ >= 0) {
    const auto line = edit_setup_.ballLine(drop_line_);
    g.setColour(accent.withAlpha(0.85f));
    g.drawLine(screenLine(line), 3.0f);
    if (!drop_in_slot_) {
      // The ball's arranged slot on it, where it snaps.
      const auto slot = line.at(drop_slot_t_);
      float sx = 0.0f, sy = 0.0f;
      worldToScreen(slot.x, slot.y, sx, sy);
      g.setColour(paper_colour(paper));
      g.fillEllipse(sx - 4.0f, sy - 4.0f, 8.0f, 8.0f);
      g.setColour(accent);
      g.drawEllipse(sx - 4.0f, sy - 4.0f, 8.0f, 8.0f, 1.5f);
    }
  }
  paintPath(g); // under the balls' arrows and rings
  for (int i = 0; i < static_cast<int>(balls.size()); ++i) {
    if (!throwAnchorShown(i)) {
      continue; // at rest among crowded balls: its anchor shows under the mouse
    }
    const auto c = ballCentre(i);
    const auto h = throwHead(i);
    const bool chosen_throw = selected_ball_ == i && selected_throw_;
    const bool hot = hover_ball_ == i && hover_throw_;
    auto dir = h - c;
    const float len = dir.getDistanceFromOrigin();
    dir = len > 0.0f ? dir / len : juce::Point<float>{0.0f, -1.0f};
    const auto from = c + dir * static_cast<float>(ink::kPebbleRadius + 1.0);
    if (at_rest(balls[static_cast<std::size_t>(i)])) {
      // The anchor: a ring, as the line's handles are, on a stem from the ball.
      const float r = chosen_throw ? 7.0f : hot ? kAnchorHotR : kAnchorR;
      g.setColour(overlayInk(hot || chosen_throw ? 0.7f : 0.4f));
      g.drawLine(from.x, from.y, h.x - dir.x * r, h.y - dir.y * r, 1.0f);
      const juce::Rectangle<float> ring(h.x - r, h.y - r, 2.0f * r, 2.0f * r);
      g.setColour(hot && !chosen_throw ? overlayInk(0.9f) : paper_colour(paper));
      g.fillEllipse(ring);
      g.setColour(overlayInk(hot || chosen_throw ? 0.9f : 0.65f));
      g.drawEllipse(ring, 1.2f);
      if (chosen_throw) {
        g.fillEllipse(h.x - 2.5f, h.y - 2.5f, 5.0f, 5.0f); // chosen: as a chosen point
      }
      continue;
    }
    const auto ink = overlayInk(hot ? 0.95f : 0.8f);
    if (throwHeadUnpinned(i).getDistanceFrom(h) > 1.0f) {
      head(h - dir * 9.0f, dir, 9.0f, false, ink); // it goes on past the paper: a second head
    }
    g.setColour(ink);
    g.drawLine(from.x, from.y, h.x - dir.x * 6.0f, h.y - dir.y * 6.0f, hot ? 1.8f : 1.2f);
    if (chosen_throw) {
      // Chosen: an outline round the head, as a chosen handle's larger mark (a shape, not a
      // colour), the head filled inside it.
      head(h + dir * 4.0f, dir, 18.0f, true, overlayInk(0.9f));
      head(h, dir, 9.0f, false, overlayInk(0.9f));
    } else {
      head(h, dir, hot ? 12.0f : 9.0f, false, ink);
    }
  }
  if (selected_ball_ >= 0 && selected_ball_ < static_cast<int>(balls.size())) {
    const auto c = ballCentre(selected_ball_);
    if (!selected_throw_) {
      const float rr = static_cast<float>(ink::kPebbleRadius) + 4.0f;
      g.setColour(overlayInk(0.9f));
      g.drawEllipse(c.x - rr, c.y - rr, 2.0f * rr, 2.0f * rr, 1.4f);
    }
    if (ball_keys_ != nullptr && ball_keys_->hasKeyboardFocus(false)) {
      const auto at = selected_throw_ ? throwHead(selected_ball_) : c;
      g.setColour(overlayInk(0.7f));
      g.drawRect(juce::Rectangle<float>(at.x - 14.0f, at.y - 14.0f, 28.0f, 28.0f), 1.0f);
    }
  }
}

// ---- B7.7: exact values --------------------------------------------------------------------

// A small box over the paper beside a handle: "x [ … ]  y [ … ]". Enter applies, Escape
// leaves, Tab moves between the two; a click elsewhere applies (BounceView::closeValues).
class BounceView::PointValues : public juce::Component, private juce::TextEditor::Listener {
public:
  static constexpr int kW = 196;
  static constexpr int kH = 30;

  explicit PointValues(BounceView& view) : view_(view) {
    setTitle("The point's x and y");
    setDescription("Type the handle's place in world units; Enter puts it there, Escape "
                   "leaves it");
    setFocusContainerType(FocusContainerType::keyboardFocusContainer);
    setWantsKeyboardFocus(false);
    for (int a = 0; a < 2; ++a) {
      auto& f = fields_[static_cast<std::size_t>(a)];
      f.setTitle(a == 0 ? "x" : "y");
      f.setDescription(a == 0 ? "across, world units (0 the centre)"
                              : "up, world units (the paper shows -0.8 to 8)");
      f.setFont(InkLookAndFeel::type(13.0f));
      f.setJustification(juce::Justification::centredLeft);
      f.setSelectAllWhenFocused(true);
      f.setIndents(4, 4);
      f.setExplicitFocusOrder(a + 1);
      f.addListener(this);
      addAndMakeVisible(f);
    }
    setInterceptsMouseClicks(true, true);
  }

  // Shows the handle's values; `select`: the x field's text selected, the focus there.
  void show(HandleRef h, juce::Point<float> at) {
    handle_ = h;
    // B7.9: a throw's two speeds, else a place's two coordinates.
    names_ = h.throw_v ? std::array<juce::String, 2>{"vx", "vy"}
                       : std::array<juce::String, 2>{"x", "y"};
    setTitle(h.throw_v ? "The throw's vx and vy" : "The point's x and y");
    fields_[0].setTitle(names_[0]);
    fields_[1].setTitle(names_[1]);
    fields_[0].setDescription(h.throw_v ? "speed across, world units a second (right positive)"
                                        : "across, world units (0 the centre)");
    fields_[1].setDescription(h.throw_v ? "speed up, world units a second (up positive)"
                                        : "up, world units (the paper shows -0.8 to 8)");
    const auto p = handle_position(view_.edit_setup_, h);
    for (int a = 0; a < 2; ++a) {
      const auto t = juce::String(format_coordinate(a == 0 ? p.x : p.y));
      shown_[static_cast<std::size_t>(a)] = t;
      fields_[static_cast<std::size_t>(a)].setText(t, juce::dontSendNotification);
    }
    // Up and to the right of the handle, inside the paper.
    const auto paper = view_.canvasBounds().reduced(4);
    auto box = juce::Rectangle<int>(kW, kH).withPosition(juce::roundToInt(at.x) + 14,
                                                        juce::roundToInt(at.y) - kH - 10);
    if (box.getRight() > paper.getRight()) {
      box.setX(juce::roundToInt(at.x) - 14 - kW);
    }
    if (box.getY() < paper.getY()) {
      box.setY(juce::roundToInt(at.y) + 12);
    }
    setBounds(box.constrainedWithin(paper));
    open_ = true;
    setVisible(true);
    toFront(false);
    if (isShowing()) {
      fields_[0].grabKeyboardFocus();
    }
  }
  void hide() {
    open_ = false;
    setVisible(false);
  }
  bool isOpen() const noexcept { return open_; }
  HandleRef handle() const noexcept { return handle_; }
  juce::TextEditor& field(int a) { return fields_[static_cast<std::size_t>(a != 0 ? 1 : 0)]; }
  // The field's text when the box opened (an untouched field is not read again).
  bool edited(int a) const {
    const auto i = static_cast<std::size_t>(a != 0 ? 1 : 0);
    return fields_[i].getText().trim() != shown_[i];
  }

  void paint(juce::Graphics& g) override {
    const auto r = getLocalBounds().toFloat();
    g.setColour(view_.look_.paperColour());
    g.fillRect(r);
    g.setColour(view_.look_.inkColour(0.45f));
    g.drawRect(r, 1.0f);
    g.setColour(view_.look_.inkColour(0.8f));
    g.setFont(InkLookAndFeel::type(13.0f, juce::Font::italic));
    for (int a = 0; a < 2; ++a) {
      g.drawText(names_[static_cast<std::size_t>(a)], label_[static_cast<std::size_t>(a)],
                 juce::Justification::centred, false);
    }
  }
  void resized() override {
    auto r = getLocalBounds().reduced(4, 4);
    for (int a = 0; a < 2; ++a) {
      label_[static_cast<std::size_t>(a)] = r.removeFromLeft(18).toFloat();
      fields_[static_cast<std::size_t>(a)].setBounds(r.removeFromLeft(72));
      r.removeFromLeft(6);
    }
  }

private:
  void textEditorReturnKeyPressed(juce::TextEditor&) override { view_.closeValues(true); }
  void textEditorEscapeKeyPressed(juce::TextEditor&) override { view_.closeValues(false); }
  void textEditorFocusLost(juce::TextEditor&) override {
    // The focus gone elsewhere than the other field (a click on the paper, Tab out): applied.
    if (open_ && !isParentOf(juce::Component::getCurrentlyFocusedComponent())) {
      view_.closeValues(true, true);
    }
  }

  BounceView& view_;
  std::array<juce::TextEditor, 2> fields_;
  std::array<juce::String, 2> shown_;
  std::array<juce::String, 2> names_{"x", "y"};
  std::array<juce::Rectangle<float>, 2> label_;
  HandleRef handle_{};
  bool open_ = false;
};

HandleRef BounceView::refOf(HandleId h) const {
  HandleRef r;
  r.ball_line = h.is_line_end;
  r.line = h.line;
  r.index = h.line_end;
  r.segment = h.segment;
  r.control = h.control;
  return r;
}

HandleRef BounceView::pointRef(int p) const {
  const int n = line_point_count(edit_setup_.curve);
  if (p < 0 || p >= n) {
    return {};
  }
  return p < n - 1 ? HandleRef{false, -1, p, 0} : HandleRef{false, -1, p - 1, 2};
}

void BounceView::say(const juce::String& text, double ms) {
  notice_ = text;
  notice_until_ms_ = juce::Time::getMillisecondCounterHiRes() + ms;
  updateParts();
}

bool BounceView::openValues(HandleRef h) {
  if (proc_.isPlaying()) {
    say("pause to change the line");
    return false;
  }
  handOverSetup(); // a drag's last edit first
  if (!h.valid_for(edit_setup_)) {
    return false;
  }
  if (h.ball >= 0) {
    selectBall(h.ball, h.throw_v); // B7.9
  } else if (!h.ball_line) {
    // The handle chosen, as a click would (Delete, the arrows then act on it).
    if (h.control == 1) {
      selectMiddle(h.segment);
    } else {
      selectPoint(h.control == 0 ? h.segment : h.segment + 1);
    }
  }
  const auto p = handle_position(edit_setup_, h);
  const auto at = onPaper(p.x, p.y); // B7.6: beside where it is drawn
  // B7.9: beside the ball, or beside its throw's head.
  const auto beside = h.ball >= 0 ? (h.throw_v ? throwHead(h.ball) : ballCentre(h.ball))
                                  : juce::Point<float>{static_cast<float>(at.x),
                                                       static_cast<float>(at.y)};
  point_values_->show(h, beside);
  repaint(canvasBounds());
  return true;
}

bool BounceView::valuesOpen() const { return point_values_ != nullptr && point_values_->isOpen(); }

juce::TextEditor* BounceView::valuesField(int axis) const {
  return point_values_ != nullptr ? &point_values_->field(axis) : nullptr;
}

bool BounceView::closeValues(bool apply, bool left) {
  if (!valuesOpen()) {
    return false;
  }
  const HandleRef h = point_values_->handle();
  const bool back_to_points = !h.ball_line && point_values_->hasKeyboardFocus(true);
  auto close = [&] {
    point_values_->hide();
    juce::Component* back = h.ball >= 0 ? static_cast<juce::Component*>(ball_keys_) : line_points_;
    if (back_to_points && back->isShowing()) {
      back->grabKeyboardFocus();
    }
    repaint(canvasBounds());
  };
  if (!apply || proc_.isPlaying() || !h.valid_for(edit_setup_)) {
    close();
    return true;
  }
  const auto was = handle_position(edit_setup_, h);
  double v[2] = {was.x, was.y};
  for (int a = 0; a < 2; ++a) {
    if (!point_values_->edited(a)) {
      continue; // as it was, bit for bit (the box may show it rounded)
    }
    const auto text = point_values_->field(a).getText();
    if (!parse_coordinate(text.toStdString(), v[a])) {
      say((a == 0 ? (h.throw_v ? "vx" : "x") : (h.throw_v ? "vy" : "y")) +
          juce::String(": \"") + text.trim() +
          "\" is not a number; nothing changed");
      if (!left) {
        if (point_values_->isShowing()) {
          point_values_->field(a).grabKeyboardFocus();
        }
        point_values_->field(a).selectAll();
        return false; // still open: the hand corrects it
      }
      close(); // clicked away: left as it was
      return true;
    }
  }
  close();
  if (v[0] == was.x && v[1] == was.y && std::signbit(v[0]) == std::signbit(was.x) &&
      std::signbit(v[1]) == std::signbit(was.y)) {
    return true; // nothing changed
  }
  const auto room = drag_room(vp_);
  const auto res = set_handle(edit_setup_, h, v[0], v[1], room.x_min, room.x_max, room.y_min,
                              room.y_max);
  if (res != ValuesResult::Done && res != ValuesResult::Clamped) {
    return true;
  }
  if (h.ball >= 0) {
    ballsEdited(); // B7.9
  } else if (h.ball_line) {
    sync_shared_controls(edit_setup_);
    recompute_domain(edit_setup_);
    fit_zones(edit_setup_);
    setup_pending_ = true;
    fall_dirty_ = true;
    handOverSetup();
    repaint(canvasBounds());
  } else {
    lineEdited();
  }
  if (res == ValuesResult::Clamped && h.throw_v) {
    say("a throw is kept within " + juce::String(format_coordinate(kMaxThrowSpeed)) +
        " a second each way");
  } else if (res == ValuesResult::Clamped) {
    say("kept within the paper's room: x " + juce::String(format_coordinate(room.x_min)) +
        " to " + juce::String(format_coordinate(room.x_max)) + ", y " +
        juce::String(format_coordinate(room.y_min)) + " to " +
        juce::String(format_coordinate(room.y_max)));
  }
  return true;
}

// ---- A zone's note set by hand -----------------------------------------------------------

// A small box over a key of the keyboard: "note [ D3 ]". Enter applies, Escape leaves; a
// click elsewhere applies (BounceView::closeZoneNote).
class BounceView::ZoneNoteBox : public juce::Component, private juce::TextEditor::Listener {
public:
  static constexpr int kW = 112;
  static constexpr int kH = 30;

  explicit ZoneNoteBox(BounceView& view) : view_(view) {
    setTitle("The zone's note");
    setDescription("Type a note (D3, F#4, Bb2) or a MIDI number; Enter sets it, Escape leaves "
                   "it. Empty: the scale's note again");
    setFocusContainerType(FocusContainerType::keyboardFocusContainer);
    setWantsKeyboardFocus(false);
    field_.setTitle("note");
    field_.setDescription("a note name or MIDI number; empty for the scale's note");
    field_.setFont(InkLookAndFeel::type(13.0f));
    field_.setJustification(juce::Justification::centredLeft);
    field_.setSelectAllWhenFocused(true);
    field_.setIndents(4, 4);
    field_.addListener(this);
    addAndMakeVisible(field_);
    setInterceptsMouseClicks(true, true);
  }

  // Shows zone `zone`'s note, over (centred on) `at_x`, its foot on `foot_y` (view px).
  void show(int zone, const juce::String& note, float at_x, float foot_y) {
    zone_ = zone;
    shown_ = note;
    field_.setText(note, juce::dontSendNotification);
    const auto paper = view_.canvasBounds().reduced(4);
    const auto box = juce::Rectangle<int>(kW, kH).withPosition(juce::roundToInt(at_x) - kW / 2,
                                                               juce::roundToInt(foot_y) - kH - 4);
    setBounds(box.constrainedWithin(paper));
    open_ = true;
    setVisible(true);
    toFront(false);
    if (isShowing()) {
      field_.grabKeyboardFocus();
    }
    field_.selectAll();
  }
  void hide() {
    open_ = false;
    setVisible(false);
  }
  bool isOpen() const noexcept { return open_; }
  int zone() const noexcept { return zone_; }
  juce::TextEditor& field() { return field_; }
  bool edited() const { return field_.getText().trim() != shown_; }

  void paint(juce::Graphics& g) override {
    const auto r = getLocalBounds().toFloat();
    g.setColour(view_.look_.paperColour());
    g.fillRect(r);
    g.setColour(view_.look_.inkColour(0.45f));
    g.drawRect(r, 1.0f);
    g.setColour(view_.look_.inkColour(0.8f));
    g.setFont(InkLookAndFeel::type(13.0f, juce::Font::italic));
    g.drawText("note", label_, juce::Justification::centred, false);
  }
  void resized() override {
    auto r = getLocalBounds().reduced(4, 4);
    label_ = r.removeFromLeft(34).toFloat();
    field_.setBounds(r);
  }

private:
  void textEditorReturnKeyPressed(juce::TextEditor&) override { view_.closeZoneNote(true); }
  void textEditorEscapeKeyPressed(juce::TextEditor&) override { view_.closeZoneNote(false); }
  void textEditorFocusLost(juce::TextEditor&) override {
    if (open_ && !isParentOf(juce::Component::getCurrentlyFocusedComponent())) {
      view_.closeZoneNote(true, true);
    }
  }

  BounceView& view_;
  juce::TextEditor field_;
  juce::String shown_;
  juce::Rectangle<float> label_;
  int zone_ = -1;
  bool open_ = false;
};

int BounceView::guideKeyAt(float view_x, float view_y) {
  if (sanitized(edit_setup_.pitch).source != PitchSource::Position) {
    return -1;
  }
  ensureGuide();
  if (guide_.look == guide::Look::Off) {
    return -1;
  }
  const auto canvas = canvasBounds().toFloat();
  const double x = static_cast<double>(view_x - canvas.getX());
  const double y = static_cast<double>(view_y - canvas.getY());
  if (y < guide_.band_top - 1.0 || y > guide_.band_top + guide_.band_h + 1.0) {
    return -1;
  }
  for (const auto& k : guide_.keys) {
    if (x >= k.x0 && x < k.x1) {
      return k.zone;
    }
  }
  return -1;
}

bool BounceView::openZoneNote(int zone, float view_x) {
  if (zone_note_box_ == nullptr || sanitized(edit_setup_.pitch).source != PitchSource::Position) {
    return false;
  }
  ensureGuide();
  if (zone < 0 || zone >= guide_.zones) {
    return false;
  }
  closeValues(true, true); // one box at a time
  // Over the key of that zone nearest the click (else the right-hand one, or the centre's).
  const auto canvas = canvasBounds().toFloat();
  const guide::Key* best = nullptr;
  double best_d = std::numeric_limits<double>::infinity();
  for (const auto& k : guide_.keys) {
    if (k.zone != zone) {
      continue;
    }
    const double mid = static_cast<double>(canvas.getX()) + 0.5 * (k.x0 + k.x1);
    const double d = std::isnan(view_x) ? (k.side >= 0 ? 0.0 : 1.0)
                                        : std::abs(mid - static_cast<double>(view_x));
    if (best == nullptr || d < best_d) {
      best = &k;
      best_d = d;
    }
  }
  if (best == nullptr) {
    return false;
  }
  const PitchMap m = sanitized(edit_setup_.pitch);
  const float at_x = canvas.getX() + static_cast<float>(0.5 * (best->x0 + best->x1));
  const float foot_y = canvas.getY() + static_cast<float>(guide_.band_top);
  zone_note_box_->show(zone, juce::String(note_name(zone_pitch(m, zone)).c_str()), at_x, foot_y);
  return true;
}

bool BounceView::zoneNoteOpen() const {
  return zone_note_box_ != nullptr && zone_note_box_->isOpen();
}

juce::TextEditor* BounceView::zoneNoteField() const {
  return zone_note_box_ != nullptr ? &zone_note_box_->field() : nullptr;
}

bool BounceView::closeZoneNote(bool apply, bool left) {
  if (!zoneNoteOpen()) {
    return false;
  }
  const int zone = zone_note_box_->zone();
  auto close = [&] {
    zone_note_box_->hide();
    repaint(canvasBounds());
  };
  if (!apply || !zone_note_box_->edited()) {
    close();
    return true;
  }
  const auto text = zone_note_box_->field().getText().trim();
  int note = -1; // empty: the scale's note again
  if (text.isNotEmpty() && !parse_note(text.toStdString(), note)) {
    say("\"" + text + "\" is not a note (D3, F#4, Bb2 or 0 to 127); nothing changed");
    if (!left) {
      if (zone_note_box_->isShowing()) {
        zone_note_box_->field().grabKeyboardFocus();
      }
      zone_note_box_->field().selectAll();
      return false; // still open: the hand corrects it
    }
    close();
    return true;
  }
  close();
  proc_.setZoneNote(zone, note);
  syncFromParameters();
  updateParts();
  repaint(canvasBounds());
  const PitchMap m = sanitized(edit_setup_.pitch);
  const juce::String name(note_name(zone_pitch(m, zone)).c_str());
  say(zone_note_set(m, zone) ? "this zone plays " + name + ", set by hand"
                             : "this zone plays the scale's " + name + " again");
  return true;
}

void BounceView::selectMiddle(int piece) {
  const int n = static_cast<int>(edit_setup_.curve.segments.size());
  const int m = piece < 0 || n == 0 ? -1 : std::min(piece, n - 1);
  if (m != selected_middle_ || selected_point_ >= 0) {
    selected_middle_ = m;
    selected_point_ = -1;
    repaint(canvasBounds());
  }
  if (m >= 0 && selected_ball_ >= 0) {
    selectBall(-1); // B7.9: one thing chosen at a time
  }
  if (m >= 0 && selected_line_ >= 0) {
    selectLine(-1);
  }
  if (line_points_ != nullptr) {
    line_points_->describe();
  }
}

bounce::core::curve::Vec2 BounceView::handlePosition(HandleId h) const {
  if (drawing_line_ && h.is_line_end) {
    return h.line_end == 0 ? draft_line_.p0 : draft_line_.p1;
  }
  return handle_position(edit_setup_, refOf(h));
}

int BounceView::pointOfHandle(HandleId h) const {
  if (!h.lineHandle() || h.control == 1) {
    return -1;
  }
  return h.control == 0 ? h.segment : h.segment + 1;
}

void BounceView::selectPoint(int point) {
  const int n = line_point_count(edit_setup_.curve);
  const int p = n == 0 || point < 0 ? -1 : std::min(point, n - 1);
  if (p != selected_point_ || selected_middle_ >= 0) {
    selected_point_ = p;
    selected_middle_ = -1; // B7.7: a point or a middle handle, not both
    repaint(canvasBounds());
  }
  if (p >= 0 && selected_ball_ >= 0) {
    selectBall(-1); // B7.9: one thing chosen at a time
  }
  if (p >= 0 && selected_line_ >= 0) {
    selectLine(-1);
  }
  if (line_points_ != nullptr) {
    line_points_->describe();
  }
}

void BounceView::lineNotice(LineEditResult why) {
  juce::String s;
  switch (why) {
  case LineEditResult::Done:
    return;
  case LineEditResult::TooManyPieces:
    s = "the line holds " + juce::String(kMaxLinePieces) + " pieces at most";
    break;
  case LineEditResult::TooShort:
    s = "too near a point to add one there";
    break;
  case LineEditResult::NotAJoint:
    s = "the line keeps its two ends: choose a point between two pieces to remove it";
    break;
  case LineEditResult::NotQuadratic:
    s = "this line's pieces cannot be split";
    break;
  case LineEditResult::Straight:
    s = "this piece is straight already: drag its middle to bend it";
    break;
  }
  say(s);
}

void BounceView::lineEdited() {
  sync_shared_controls(edit_setup_);
  recompute_domain(edit_setup_);
  fit_zones(edit_setup_); // B7.11: with Fit, the zones follow the line
  setup_pending_ = true;
  fall_dirty_ = true; // B5.9: the fall drawing measures the new line
  handOverSetup();    // one edit, handed over at once (as a drag's release)
  layoutZoneGrips();
  if (selected_middle_ >= 0) { // still on the line
    selectMiddle(selected_middle_);
  } else {
    selectPoint(selected_point_);
  }
  repaint(canvasBounds());
}

// ---- B7.5: starting shapes -----------------------------------------------------------------

namespace {
// A count of hits as the menu says it: whole, or with a half (Fall 4 beats: ½, 1, 1½ …).
juce::String hits_text(double v) {
  const double whole = std::floor(v);
  const bool half = v - whole > 0.25;
  if (!half) {
    return juce::String(static_cast<int>(whole));
  }
  return (whole > 0.0 ? juce::String(static_cast<int>(whole)) : juce::String()) +
         juce::String::fromUTF8("\xc2\xbd");
}
// Steps in time with n steps at this Fall: the hits a bar of 4 beats, step by step (the centre
// ball hits every 2F beats).
juce::String steps_in_time_hits(int n, double fall_beats) {
  juce::String s;
  const double centre = 2.0 / fall_beats;
  for (int i = 0; i < n; ++i) {
    s << (i > 0 ? " " : "") << hits_text(centre * steps_in_time_ratio(i));
  }
  return s;
}
constexpr int kShapeMenuSteps = 100;       // + n: Steps
constexpr int kShapeMenuStepsInTime = 200; // + n: Steps in time
} // namespace

void BounceView::showShapesMenu() {
  const bool playing = proc_.isPlaying();
  juce::PopupMenu menu;
  menu.setLookAndFeel(&getLookAndFeel());
  menu.addSectionHeader(playing ? "Pause to change the line" : "Replace the line with");
  const char* about[] = {"a hollow, the default line's", "square arches all take one time",
                         "down from the left into a curve", "two hollows and a peak",
                         "a floor between two walls"};
  constexpr int kPlain = static_cast<int>(std::size(about)); // the shapes without steps
  static_assert(kPlain == static_cast<int>(LineShape::Steps));
  for (int k = 0; k < kPlain; ++k) {
    juce::PopupMenu::Item item(juce::String(std::string(line_shape_name(static_cast<LineShape>(k)))));
    item.itemID = k + 1;
    item.isEnabled = !playing;
    item.shortcutKeyDescription = about[k];
    menu.addItem(item);
  }
  juce::PopupMenu steps;
  for (int n = kMinShapeSteps; n <= kMaxShapeSteps; ++n) {
    steps.addItem(juce::PopupMenu::Item(juce::String(n) + " steps each side")
                      .setID(kShapeMenuSteps + n)
                      .setEnabled(!playing));
  }
  menu.addSubMenu("Steps", steps, !playing);
  juce::PopupMenu timed;
  const double fall = edit_setup_.tempo.fall_beats;
  timed.addSectionHeader(edit_setup_.tempo.lock
                             ? juce::String("hits a bar, step by step (Tempo)")
                             : juce::String("hits a bar with Tempo on; in Free, the same ratios"));
  for (int n = kMinShapeSteps; n <= kMaxShapeSteps; ++n) {
    juce::PopupMenu::Item item(juce::String(n) + " steps");
    item.itemID = kShapeMenuStepsInTime + n;
    item.isEnabled = !playing;
    item.shortcutKeyDescription = steps_in_time_hits(n, fall);
    timed.addItem(item);
  }
  menu.addSubMenu("Steps in time", timed, !playing);

  juce::Component::SafePointer<BounceView> safe(this);
  menu.showMenuAsync(
      juce::PopupMenu::Options().withTargetComponent(&shapes_btn_).withMinimumWidth(240),
      [safe](int id) {
        if (safe == nullptr || id == 0) {
          return;
        }
        if (id >= 1 && id <= kPlain) {
          safe->applyShape(static_cast<LineShape>(id - 1), 0);
        } else if (id > kShapeMenuStepsInTime) {
          safe->applyShape(LineShape::StepsInTime, id - kShapeMenuStepsInTime);
        } else if (id > kShapeMenuSteps) {
          safe->applyShape(LineShape::Steps, id - kShapeMenuSteps);
        }
      });
}

bool BounceView::applyShape(LineShape shape, int steps) {
  auto say = [this](const juce::String& text) {
    notice_ = text;
    notice_until_ms_ = juce::Time::getMillisecondCounterHiRes() + 6000.0;
    updateParts();
  };
  if (proc_.isPlaying()) {
    say("pause to change the line");
    return false;
  }
  handOverSetup(); // a drag's last edit first
  LiveSetup s = edit_setup_;
  if (apply_line_shape(s, shape, steps) != ShapeResult::Done) {
    say("no room for that shape around these balls");
    return false;
  }
  edit_setup_ = std::move(s);
  selectBall(-1);
  selected_point_ = -1;
  lineEdited();
  juce::String what(std::string(line_shape_name(shape)));
  if (shape == LineShape::Steps) {
    what << ", " << steps << " steps each side";
  } else if (shape == LineShape::StepsInTime) {
    what << ": " << steps << " balls, " << steps_in_time_hits(steps, edit_setup_.tempo.fall_beats)
         << " hits a bar" << (edit_setup_.tempo.lock ? "" : " with Tempo on");
  }
  say(what);
  return true;
}

bool BounceView::addPointAt(float view_x, float view_y) {
  if (proc_.isPlaying()) {
    return false; // the handles are hidden while playing
  }
  const auto r = canvasBounds().toFloat();
  double wx = 0.0, wy = 0.0;
  screenToWorld(view_x, view_y, wx, wy);
  const auto pick = nearest_on_line(edit_setup_.curve, wx, wy,
                                    r.getWidth() / (vp_.x_max - vp_.x_min),
                                    r.getHeight() / (vp_.y_max - vp_.y_min));
  if (pick.segment < 0 || pick.distance_px > kSplitPx) {
    return false; // off the line: nothing
  }
  const auto why = split_line_piece(edit_setup_.curve, pick.segment, pick.t);
  if (why != LineEditResult::Done) {
    lineNotice(why);
    return false;
  }
  selected_point_ = pick.segment + 1;
  lineEdited();
  return true;
}

bool BounceView::addPointAfter(int point) {
  if (proc_.isPlaying()) {
    return false;
  }
  const int pieces = static_cast<int>(edit_setup_.curve.segments.size());
  const int piece = std::clamp(point, 0, std::max(0, pieces - 1));
  const auto why = split_line_piece(edit_setup_.curve, piece, 0.5);
  if (why != LineEditResult::Done) {
    lineNotice(why);
    return false;
  }
  selected_point_ = piece + 1;
  lineEdited();
  return true;
}

bool BounceView::removePoint(int point) {
  if (proc_.isPlaying()) {
    return false;
  }
  const auto why = remove_line_joint(edit_setup_.curve, point);
  if (why != LineEditResult::Done) {
    lineNotice(why);
    return false;
  }
  // The next joint takes its place; at the right end, the point before.
  selected_point_ = is_line_joint(edit_setup_.curve, point) ? point : point - 1;
  lineEdited();
  return true;
}

bool BounceView::middleShown(int piece) const {
  const auto& segs = edit_setup_.curve.segments;
  if (piece < 0 || piece >= static_cast<int>(segs.size())) {
    return false;
  }
  const bool dragged = drag_.valid() && !drag_.is_line_end && drag_.segment == piece &&
                       drag_.control == 1 && drag_moved_;
  return dragged || !piece_straight(segs[static_cast<std::size_t>(piece)]);
}

bool BounceView::straightenPiece(int piece) {
  if (proc_.isPlaying()) {
    return false;
  }
  const auto why = straighten_line_piece(edit_setup_.curve, piece);
  if (why == LineEditResult::Straight) {
    say("piece " + juce::String(piece + 1) +
        " is straight already: drag its middle to bend it, or Enter to type where its handle goes");
    return false;
  }
  if (why != LineEditResult::Done) {
    lineNotice(why);
    return false;
  }
  // The keyboard stays on the piece's middle (Shift + arrows go on from there); the paper
  // draws no handle there now, only the keyboard's box.
  selected_point_ = -1;
  selected_middle_ = piece;
  lineEdited();
  say("piece " + juce::String(piece + 1) + " straightened: drag its middle to bend it again");
  return true;
}

void BounceView::dragZoneEdge(float view_x) {
  double wx = 0.0, wy = 0.0;
  screenToWorld(view_x, 0.0f, wx, wy);
  double w = std::fabs(wx - curveCenterX());
  const double thr = snapThresholdWorldX();
  const double reach = line_reach(edit_setup_.curve);
  const double paper = std::min(-vp_.x_min, vp_.x_max);
  const bool fit = reach > 0.0 && std::fabs(w - reach) <= thr;
  if (w >= paper - thr) {
    w = paper;
  }
  setZoneWidth(std::max(w, kMinFieldHalfWidth), fit);
}

void BounceView::nudgeZoneWidth(int steps) {
  // On the 0.1 grid: a first step from an odd W (a fitted one) lands on the grid.
  constexpr double kStep = 0.1;
  const double paper = std::min(-vp_.x_min, vp_.x_max);
  const double w0 = edit_setup_.pitch.field_half_width;
  double k = steps > 0 ? std::floor(w0 / kStep + 1e-9) : std::ceil(w0 / kStep - 1e-9);
  k += steps;
  const double w = std::clamp(k * kStep, kMinFieldHalfWidth, std::max(paper, w0));
  setZoneWidth(w, false);
}

void BounceView::setZoneWidth(double width, bool fit) {
  proc_.setZoneWidth(width, fit);
  syncFromParameters();
  updateParts();
  repaint(canvasBounds());
}

void BounceView::layoutZoneGrips() {
  const bool shown = guide_look_ == guide::Look::Keys &&
                     sanitized(edit_setup_.pitch).source == PitchSource::Position;
  const auto band = noteNamesBand();
  const auto paper = canvasBounds();
  const double w = sanitized(edit_setup_.pitch).field_half_width;
  for (int i = 0; i < 2; ++i) {
    auto* grip = grips_[static_cast<std::size_t>(i)];
    if (grip == nullptr) {
      continue;
    }
    float sx = 0.0f, sy = 0.0f;
    worldToScreen(curveCenterX() + (i == 0 ? -w : w), 0.0, sx, sy);
    const int half = ZoneGrip::kWidth / 2;
    const int x = std::clamp(static_cast<int>(std::lround(sx)), paper.getX() + half,
                             paper.getRight() - half);
    grip->setBounds(x - half, band.getY() - 3, ZoneGrip::kWidth, band.getHeight() + 6);
    grip->setVisible(shown);
  }
}

BounceView::BounceView(BounceAudioProcessor& p, InkLookAndFeel& look)
    : proc_(p), look_(look), play_btn_(look, GlyphButton::Kind::PlayPause),
      reset_btn_(look, GlyphButton::Kind::Reset), trace_btn_(look, GlyphButton::Kind::Trace),
      shapes_btn_(look, GlyphButton::Kind::Shapes),
      count_link_(local_count_, [this](float v, bool done) { line_count_->edit(v, done); }) {
  setTitle("Bounce");
  setOpaque(true);
  seen_setup_serial_ = proc_.setupSerial(); // before the copy: a restore in between reloads
  edit_setup_ = proc_.getSetup();
  sync_shared_controls(edit_setup_);
  recompute_domain(edit_setup_);
  fit_zones(edit_setup_); // B7.11
  if (edit_setup_.balls.empty() || static_cast<int>(edit_setup_.balls.size()) !=
                                        edit_setup_.line_count + single_count(edit_setup_)) {
    regenerate_line_balls(edit_setup_);
    proc_.setSetup(edit_setup_);
  }
  addAndMakeVisible(ink_canvas_); // first: behind every other child

  // ---- the header: play / pause and reset in the middle, the trace switch at the right.
  for (auto* b : {&play_btn_, &reset_btn_, &trace_btn_, &shapes_btn_}) {
    addAndMakeVisible(b);
    b->addListener(this);
  }
  addAndMakeVisible(controls_btn_);
  controls_btn_.setPaintingIsUnclipped(true);
  controls_btn_.setTitle("Hide controls");
  controls_btn_.setMouseCursor(juce::MouseCursor::PointingHandCursor);
  controls_btn_.onClick = [this] { setControlsVisible(!rack_open_); };
  shapes_btn_.setTooltip("Starting shapes: replace the line with a bowl, a ramp, a hump, a box "
                         "or steps (while stopped)");
  play_btn_.getProperties().set("param", param_id::kRun);
  play_btn_.setTooltip("Play / pause (space)");
  reset_btn_.setTooltip("Stop and rewind to the current starting positions");
  trace_btn_.setTooltip("Orbit trace: each flight leaves a faint trace; a periodic orbit prints "
                        "one figure, a chaotic one a fog");
  trace_btn_.getProperties().set("view", "orbit_trace");

  // B6.1: the preset menu.
  preset_bar_ = std::make_unique<PresetBar>(proc_, look_);
  addAndMakeVisible(*preset_bar_);
  preset_bar_->onBeforeSave = [this] { handOverSetup(); }; // a drag's last edit is saved
  preset_bar_->onNotice = [this](const juce::String& text) {
    notice_ = text;
    notice_until_ms_ = juce::Time::getMillisecondCounterHiRes() + 8000.0;
  };

  using Spec = DragNumber::Spec;
  auto& balls = link(param_id::kBalls);
  auto& gravity = link(param_id::kGravity);
  auto& lock = link(param_id::kTempoLock);
  auto& fall = link(param_id::kFall);
  auto& tempo = link(param_id::kTempo);
  auto& source = link(param_id::kPitchSource);
  auto& root = link(param_id::kRoot);
  auto& scale = link(param_id::kScale);
  auto& range = link(param_id::kRange);
  auto& transpose = link(param_id::kTranspose);
  auto& length_mode = link(param_id::kNoteLength);
  auto& length_ms = link(param_id::kLengthMs);
  auto& air = link(param_id::kAirPercent);
  auto& vmin = link(param_id::kVelocityMin);
  auto& vmax = link(param_id::kVelocityMax);
  auto& vcurve = link(param_id::kVelocityCurve);
  auto& quantize = link(param_id::kQuantize);
  auto& swing = link(param_id::kSwing);
  auto& restart = link(param_id::kRestartBars);

  // ---- Motion: the balls, free or in tempo, the fall.
  balls_num_ = &keep(std::make_unique<DragNumber>(
      look_, ctx_, "Balls", balls,
      Spec{1.0f, 4.0f, false, [](float v) { return juce::String(static_cast<int>(v)); }}));
  balls_num_->setTip("Every ball (1 to 100): the single balls placed by hand, the rest on the "
                     "ball line; a change while running waits for the next start");
  balls_caption_ = &caption("balls");
  line_count_ = std::make_unique<LineCount>(*this);
  addChildComponent(*line_count_);
  addAndMakeVisible(reset_balls_btn_);
  reset_balls_btn_.setTitle("Reset balls");
  reset_balls_btn_.setPaintingIsUnclipped(true);
  reset_balls_btn_.setTooltip("Gather all balls on the default line, clearing throws and extra lines. "
                              "Keep the ball count and bounce curve.");
  reset_balls_btn_.onClick = [this] { resetBalls(); };
  rings_ = &keep(std::make_unique<BallRings>(look_, ctx_, balls));
  time_words_ = &keep(WordChoice::onChoice(look_, ctx_, "Time", lock, {"Free", "Tempo"}));
  time_words_->setTips({"Free: gravity as you set it", "Tempo: gravity from the tempo, so a ball "
                                                       "dropped at the centre falls for the beats chosen"});
  g_caption_ = &caption("g");
  gravity_num_ = &keep(std::make_unique<DragNumber>(
      look_, ctx_, "Gravity", gravity,
      Spec{0.1f, 3.0f, false, [](float v) { return juce::String(v, 1); }}));
  gravity_num_->setTip("Gravity (1 to 30); each ball takes a change at its next contact");
  fall_words_ = &keep(WordChoice::onChoice(
      look_, ctx_, "Fall in beats", fall,
      {juce::String::fromUTF8(kFallWords[0]), juce::String::fromUTF8(kFallWords[1]), "1", "2", "4"},
      part_type::kBody));
  fall_words_->setTips({"a quarter beat fall", "a half beat fall", "a one beat fall",
                        "a two beat fall", "a four beat fall"});
  tempo_num_ = &keep(std::make_unique<DragNumber>(
      look_, ctx_, "Tempo", tempo,
      Spec{1.0f, 3.0f, false, [](float v) { return juce::String(v, 0); }}));
  tempo_num_->setTip("Tempo, used when the host gives none (the Standalone app)");
  bpm_caption_ = &caption("BPM");
  fall_draw_ = &keep(std::make_unique<FallDrawing>(look_, ctx_, gravity, lock, fall));

  // ---- Pitch: what the zones play.
  source_words_ = &keep(WordChoice::onChoice(look_, ctx_, "Pitch source", source,
                                             {"Position", "Classic"}));
  source_words_->setTips({"Position: the note follows where a ball lands",
                          "Classic: each ball has its own note"});
  range_text_ = &caption({}, part_type::kBody, 1.0f);
  range_text_->setJustification(juce::Justification::centredRight);
  scale_words_ = &keep(WordChoice::onChoice(
      look_, ctx_, "Scale", scale, {"Major", "Minor", "Penta", "Dorian", "Chrom", "Custom"},
      part_type::kSmall + 0.5f));
  scale_words_->setTips({"major", "natural minor", "major pentatonic", "dorian", "all twelve",
                         "your own notes: click the keys below to turn them on and off"});
  // B7.3: the strip turns the Custom notes on and off (the processor keeps them, saved with
  // the setup; the next hits follow).
  keys_ = &keep(std::make_unique<KeysDrawing>(
      look_, ctx_, root, range, transpose, [this](std::uint16_t mask) { proc_.setCustomMask(mask); }));
  for (const int side : {-1, 1}) {
    grips_[side > 0 ? 1 : 0] = &keep(std::make_unique<ZoneGrip>(*this, side));
  }
  line_points_ = &keep(std::make_unique<LinePoints>(*this)); // B7.4
  ball_keys_ = &keep(std::make_unique<BallKeys>(*this));     // B7.9
  ball_panel_ = &keep(std::make_unique<BallPanel>(*this));
  ball_panel_->setVisible(false);
  point_values_ = &keep(std::make_unique<PointValues>(*this)); // B7.7: over the paper, hidden
  point_values_->setVisible(false);
  zone_note_box_ = &keep(std::make_unique<ZoneNoteBox>(*this)); // over the keyboard, hidden
  zone_note_box_->setVisible(false);

  // ---- Notes: length and velocity.
  length_words_ = &keep(WordChoice::onChoice(look_, ctx_, "Note length", length_mode,
                                             {"Fixed", "To next hit", "Air time"},
                                             part_type::kSmall + 0.5f));
  length_words_->setTips({"Fixed: the length set here", "Until the ball's next hit (legato)",
                          "A share of the flight to the ball's next hit"});
  length_num_ = &keep(std::make_unique<DragNumber>(
      look_, ctx_, "Length", length_ms,
      Spec{1.0f, 3.0f, true, [](float v) {
             return v >= 1000.0f ? juce::String(v / 1000.0f, 2) + " s"
                                 : juce::String(static_cast<int>(std::lround(v))) + " ms";
           }}));
  length_num_->setTip("Fixed note length; also used when a ball's next hit is not known");
  air_num_ = &keep(std::make_unique<DragNumber>(
      look_, ctx_, "Air share", air,
      Spec{1.0f, 2.0f, false, [](float v) {
             return juce::String(static_cast<int>(std::lround(v))) + " % of the flight";
           }}));
  air_num_->setTip("Air time: the share of the flight a note lasts");
  legato_caption_ = &caption("legato");
  length_draw_ = &keep(std::make_unique<LengthDrawing>(look_, ctx_, length_mode, length_ms, air));
  vel_draw_ = &keep(std::make_unique<VelocityDrawing>(look_, ctx_, vmin, vmax, vcurve));
  vel_captions_[0] = &caption("velocity");
  vmin_num_ = &keep(std::make_unique<DragNumber>(look_, ctx_, "Velocity min", vmin,
                                                 Spec{1.0f, 2.0f, false, {}}));
  vmin_num_->setTip("Velocity of the softest hit");
  vel_captions_[1] = &caption("to");
  vmax_num_ = &keep(std::make_unique<DragNumber>(look_, ctx_, "Velocity max", vmax,
                                                 Spec{1.0f, 2.0f, false, {}}));
  vmax_num_->setTip("Velocity of the hardest hit");
  vel_captions_[2] = &caption(juce::String::fromUTF8("\xc2\xb7 curve"));
  vcurve_num_ = &keep(std::make_unique<DragNumber>(
      look_, ctx_, "Velocity curve", vcurve,
      Spec{0.01f, 2.0f, false, [](float v) {
             return juce::String::fromUTF8(v >= 0.0f ? "+" : "\xe2\x88\x92") +
                    juce::String(std::abs(v), 2);
           }}));
  vcurve_num_->setTip("0: linear; above 0 favours loud hits, below soft ones");

  // ---- Rhythm: quantize, swing; then Host.
  grid_caption_ = &caption("grid");
  {
    auto* q = &quantize;
    grid_words_ = &keep(std::make_unique<WordChoice>(
        look_, ctx_, "Quantize", juce::StringArray{"Off", "1/4", "1/8", "1/16", "1/32"},
        [q] { return grid_word(choice_index(q->param())); },
        [q](int w) {
          q->setOnce(static_cast<float>(grid_index(w, grid_triplet(choice_index(q->param())))));
        },
        part_type::kSmall + 0.5f));
    grid_words_->getProperties().set("param", param_id::kQuantize);
    grid_words_->setTips({"Notes as they fall", "Each note delayed to the next quarter",
                          "... to the next eighth", "... to the next sixteenth",
                          "... to the next thirty-second"});
    triplets_btn_.setTitle("Triplets");
    triplets_btn_.setTooltip("The grid in triplets (1/4, 1/8 and 1/16)");
    triplets_btn_.getProperties().set("param", param_id::kQuantize);
    triplets_btn_.setMouseClickGrabsKeyboardFocus(false);
    triplets_btn_.onClick = [this, q] {
      const int i = choice_index(q->param());
      q->setOnce(static_cast<float>(grid_index(grid_word(i), triplets_btn_.getToggleState())));
    };
    addAndMakeVisible(triplets_btn_);
  }
  grid_draw_ = &keep(std::make_unique<GridDrawing>(look_, ctx_, quantize, swing));
  swing_caption_ = &caption("swing");
  swing_num_ = &keep(std::make_unique<DragNumber>(
      look_, ctx_, "Swing", swing,
      Spec{1.0f, 4.0f, false, [](float v) { return juce::String(static_cast<int>(std::lround(v))) + " %"; }}));
  swing_num_->setTip("Where every second grid line falls in its pair (50 %: straight)");
  restart_caption_ = &caption("restart every");
  restart_words_ = &keep(WordChoice::onChoice(look_, ctx_, "Restart every", restart,
                                              {"off", "1", "2", "4", "8"}));
  restart_words_->setTips({"Never restarted by the host's bars", "Every bar", "Every 2 bars",
                           "Every 4 bars", "Every 8 bars"});
  bars_caption_ = &caption("bars");
  if (proc_.wrapperType == juce::AudioProcessor::wrapperType_Standalone) {
    restart_caption_->setVisible(false);
    restart_words_->setVisible(false);
    bars_caption_->setVisible(false);
  }

  key_struck_.fill(-1.0e9); // B7.2: no key struck yet

  // Keyboard: Tab runs through the header, then the panels from left to right, top down.
  setFocusContainerType(juce::Component::FocusContainerType::keyboardFocusContainer);
  setWantsKeyboardFocus(false);
  {
    int order = 1;
    for (juce::Component* c : std::initializer_list<juce::Component*>{
             &shapes_btn_, &play_btn_, &reset_btn_, preset_bar_.get(), &trace_btn_,
             line_points_, ball_keys_, &controls_btn_, balls_num_, &reset_balls_btn_, time_words_, gravity_num_,
             fall_words_, tempo_num_, source_words_, scale_words_, keys_, grips_[1],
             length_words_, length_num_, air_num_, vmin_num_, vmax_num_,
             vcurve_num_, grid_words_, &triplets_btn_, swing_num_, restart_words_}) {
      c->setExplicitFocusOrder(order++);
    }
  }

  applyView(proc_.viewPrefs()); // B5.7: as the setup was last seen
  calm_ = system_prefers_reduced_motion();
  // JUCE 8.0.4 counts a double-click within a fixed 400 ms; the system's time (macOS: 500 ms
  // by default) is the one the hand knows. Slower double-clicks on a joint were two clicks.
  juce::MouseEvent::setDoubleClickTimeout(system_double_click_ms());
  setSize(kBaseWidth, kBaseHeight);
  overlay_playing_ = proc_.isPlaying();
  overlay_pitch_ = edit_setup_.pitch;
  updateParts();
  // B5.2: the timer keeps the parts; the canvas moves at the display's
  // vertical blank, and only when something on it moved.
  startTimerHz(30);
  // Our own clock, not the vblank's: its time base is per display (B5.3 rakes in time).
  vblank_ = juce::VBlankAttachment(this, [this] {
    handOverSetup(); // B1.8: the drag's latest edit, once a frame (outside the frame's timing)
    const std::uint64_t t0 = perf_ != nullptr ? PerfLog::threadCpuNs() : 0;
    const double now = juce::Time::getMillisecondCounterHiRes() * 1.0e-3;
    slideControls(now);
    inkFrame(now);
    if (perf_ != nullptr) {
      perf_->frameDone(PerfLog::threadCpuNs() - t0);
    }
  });
}

BounceView::~BounceView() {
  handOverSetup(); // B1.8: closed mid-drag, the edit is kept
  for (auto* b : {&play_btn_, &reset_btn_, &trace_btn_, &shapes_btn_}) {
    b->removeListener(this);
  }
  stopTimer();
}

juce::Rectangle<int> BounceView::canvasBounds() const {
  return {kPaperX, kHeaderHeight, kPaperW, kPaperH + rack_offset_};
}

void BounceView::worldToScreen(double wx, double wy, float& sx, float& sy) const {
  const auto r = canvasBounds().toFloat();
  const double u = (wx - vp_.x_min) / (vp_.x_max - vp_.x_min);
  const double v = (wy - vp_.y_min) / (vp_.y_max - vp_.y_min);
  sx = r.getX() + static_cast<float>(u) * r.getWidth();
  sy = r.getBottom() - static_cast<float>(v) * r.getHeight();
}

void BounceView::screenToWorld(float sx, float sy, double& wx, double& wy) const {
  const auto r = canvasBounds().toFloat();
  const double u = static_cast<double>((sx - r.getX()) / r.getWidth());
  const double v = static_cast<double>((r.getBottom() - sy) / r.getHeight());
  wx = vp_.x_min + u * (vp_.x_max - vp_.x_min);
  wy = vp_.y_min + v * (vp_.y_max - vp_.y_min);
}

// ---- B7.6: room beyond the paper ---------------------------------------------------------

PinnedPoint BounceView::onPaper(double wx, double wy) const {
  float sx = 0.0f, sy = 0.0f;
  worldToScreen(wx, wy, sx, sy);
  const auto r = canvasBounds().toFloat();
  const auto seen = r.reduced(kPinVisiblePx);
  if (std::isfinite(sx) && std::isfinite(sy) && seen.contains(sx, sy)) {
    return {sx, sy, 0, 0};
  }
  return pin_to_area(sx, sy, r.getX() + kPinSidePx, r.getY() + kPinTopPx,
                     r.getRight() - kPinSidePx,
                     static_cast<float>(noteNamesBand().getY()) - kPinOverKeysPx);
}

double BounceView::curveCenterX() const {
  // Decision 26 / C-004-T4: fixed world x=0 (not domain midpoint).
  return curve_center_x(edit_setup_);
}

double BounceView::snapThresholdWorldX() const {
  const auto r = canvasBounds().toFloat();
  return snap_threshold_world_x(vp_.x_min, vp_.x_max, r.getWidth(), kCenterSnapPx);
}

double BounceView::snapThresholdWorldY() const {
  const auto r = canvasBounds().toFloat();
  return snap_threshold_world_y(vp_.y_min, vp_.y_max, r.getHeight(), kCenterSnapPx);
}

double BounceView::maybeSnapX(double wx) const {
  return maybe_snap_x(wx, curveCenterX(), snapThresholdWorldX());
}

void BounceView::syncFromParameters() {
  edit_setup_.pitch = proc_.pitchMap(); // B2.7: the zones follow the Pitch parameters
  // B7.11: with Fit, W from this copy's line: a drag not yet handed over is ahead of the
  // processor's.
  fit_zones(edit_setup_);
  const double g = proc_.gravity();
  if (edit_setup_.gravity != g) {
    edit_setup_.gravity = g;
    for (auto& b : edit_setup_.balls) {
      b.init.g = g;
    }
  }
  if (const int n = proc_.ballCount(); n != static_cast<int>(edit_setup_.balls.size())) {
    // The audio thread places the same balls (restart_with) at the next start, or at once
    // while stopped at t = 0. B7.9 (D60): Balls is every ball; the single balls stay.
    selectBall(-1);
    if (setup_pending_) {
      place_balls(edit_setup_, n);
    } else {
      // Read the processor's original slots when a lowered count comes back up.
      edit_setup_ = proc_.getSetup();
    }
    repaint(canvasBounds());
  }
}

BounceView::HandleId BounceView::hitTestHandle(
    float mx, float my) const {
  HandleId best{};
  float best_d2 = kHitPx * kHitPx;

  if (!proc_.isPlaying()) {
    // Line endpoints (priority over Bézier when overlapping).
    for (int i = 0; i < edit_setup_.lineCount(); ++i) {
      const auto line = edit_setup_.ballLine(i);
      for (int e = 0; e < 2; ++e) {
        const auto p = e == 0 ? line.p0 : line.p1;
        const auto at = onPaper(p.x, p.y);
        const float dx = static_cast<float>(at.x) - mx;
        const float dy = static_cast<float>(at.y) - my;
        const float d2 = dx * dx + dy * dy;
        if (d2 <= best_d2) {
          best_d2 = d2;
          best = {};
          best.is_line_end = true;
          best.line = i;
          best.line_end = e;
        }
      }
    }

    // B7.12: a straight piece's handle is not drawn: it is found only where no ring is (a
    // drag from the piece's middle bends it again; a double-click there adds a point).
    for (const bool hidden : {false, true}) {
      if (hidden && best.valid()) {
        break;
      }
      for (std::size_t si = 0; si < edit_setup_.curve.segments.size(); ++si) {
        const auto& seg = edit_setup_.curve.segments[si];
        const bool shown = middleShown(static_cast<int>(si));
        for (int c = 0; c < 3; ++c) {
          if ((c == 1 && shown == hidden) || (c != 1 && hidden)) {
            continue;
          }
          const auto at = onPaper(seg.control[static_cast<std::size_t>(c)].x,
                                  seg.control[static_cast<std::size_t>(c)].y);
          const float dx = static_cast<float>(at.x) - mx;
          const float dy = static_cast<float>(at.y) - my;
          const float d2 = dx * dx + dy * dy;
          // A point wins over a handle at the same distance (it is drawn over it).
          if (d2 <= best_d2 && (d2 < best_d2 || c != 1)) {
            best_d2 = d2;
            best = {};
            best.segment = static_cast<int>(si);
            best.control = c;
          }
        }
      }
    }
  }
  // B7.9: the balls' throw heads and anchors, then every ball (the line's too: dragged, it
  // comes off). A ring of the line nearer than a ball's centre keeps its press; so does an
  // anchor, while an arrow's head wins over any ball it lies on.
  if (!proc_.isPlaying()) {
    const auto& balls = edit_setup_.balls;
    const juce::Point<float> m{mx, my};
    bool head_found = false;
    for (int i = 0; i < static_cast<int>(balls.size()); ++i) {
      const float d = throwHead(i).getDistanceFrom(m);
      if (d <= kHeadHitPx && d * d <= best_d2 && throwAnchorShown(i)) {
        best_d2 = d * d;
        best = {};
        best.ball = i;
        best.throw_head = true;
        head_found = !at_rest(balls[static_cast<std::size_t>(i)]);
      }
    }
    const float reach = static_cast<float>(ink::kPebbleRadius) + 3.0f;
    for (int i = 0; i < static_cast<int>(balls.size()) && !head_found; ++i) {
      const float d = ballCentre(i).getDistanceFrom(m);
      if (d <= reach && d * d < best_d2) {
        best_d2 = d * d;
        best = {};
        best.ball = i;
      }
    }
  }
  return best;
}

void BounceView::applyDrag(HandleId id, double wx, double wy) {
  if (!id.valid()) {
    return;
  }
  if (id.is_line_end) {
    if (drawing_line_) {
      draft_line_.p1 = {wx, wy};
      return;
    }
    edit_setup_.setLineEnd(id.line, id.line_end, {wx, wy});
  } else if (const int p = pointOfHandle(id); p >= 0) {
    // A point of the line: both pieces' copies (C0 junctions shared). B7.12: a straight piece
    // beside it stays straight (it shows no handle to hold a bend).
    move_line_point(edit_setup_.curve, p, {wx, wy});
  } else {
    auto& seg = edit_setup_.curve.segments[static_cast<std::size_t>(id.segment)];
    seg.control[static_cast<std::size_t>(id.control)].x = wx;
    seg.control[static_cast<std::size_t>(id.control)].y = wy;
  }
  sync_shared_controls(edit_setup_);
  recompute_domain(edit_setup_);
  fit_zones(edit_setup_); // B7.11: with Fit, the zones follow the line as it is dragged
  // B1.8 (D49): handed to the processor at the next vertical blank (handOverSetup), not at
  // every event: each hand-over stages a whole program that the next event would replace.
  setup_pending_ = true;
  fall_dirty_ = true; // B5.9: the fall drawing measures the new line
}

bool BounceView::handOverSetup() {
  if (!setup_pending_) {
    return false;
  }
  setup_pending_ = false;
  proc_.setSetup(edit_setup_);
  return true;
}

void BounceView::paint(juce::Graphics& g) {
  // B5.7: the whole editor is paper; the canvas is the ink canvas (an opaque child) and the
  // overlays come after the children.
  g.fillAll(look_.paperColour());
  paintHeader(g);
  if (controls_visible_) {
    const juce::Graphics::ScopedSaveState save(g);
    g.setOrigin(0, rack_offset_);
    paintRack(g);
  }
}

// B5.7: as the site's header (cuicui-instruments.com): the name large in IM Fell, the beta
// mark in a thin box, the house's name in italic after it. The switches sit on the right.
void BounceView::paintHeader(juce::Graphics& g) const {
  // B1.7: JUCE shapes text before it clips it; most paints (a tick's parts, the paper's
  // tiles) do not reach the header, and shaping it there cost ≈ 0.3 ms a paint in a window.
  // B1.9: it is drawn once into an image (left of the play button), then blitted.
  const juce::Rectangle<int> area(0, 0, kBaseWidth / 2 - 40, 56);
  if (!g.clipRegionIntersects(area)) {
    return;
  }
  header_cache_.update(g, area, 1, juce::Colours::transparentBlack, [this](juce::Graphics& hg) {
    const auto ink = look_.inkColour();
    const float base = 37.0f; // the baseline of the name
    float x = 20.0f;
    const auto name = InkLookAndFeel::brand(38.0f); // the name keeps the site's IM Fell
    hg.setColour(ink);
    hg.setFont(name);
    hg.drawSingleLineText("Bounce", static_cast<int>(x), static_cast<int>(base));
    x += juce::GlyphArrangement::getStringWidth(name, "Bounce") + 9.0f;

    const auto beta = InkLookAndFeel::brand(14.0f, true);
    const float bw = juce::GlyphArrangement::getStringWidth(beta, "beta") + 14.0f;
    const juce::Rectangle<float> badge(x, base - 24.0f, bw, 17.0f);
    hg.drawRoundedRectangle(badge, 3.0f, 1.0f);
    hg.setFont(beta);
    hg.drawText("beta", badge.translated(0.0f, -0.5f), juce::Justification::centred, false);
    x += bw + 22.0f;

    hg.setColour(ink.withAlpha(0.75f));
    hg.setFont(InkLookAndFeel::brand(21.0f, true));
    hg.drawSingleLineText("Cuicui Instruments", static_cast<int>(x), static_cast<int>(base));
  });
  header_cache_.drawTo(g);
}

// B5.9: the rack under the paper: a hairline over it, one between the panels; each panel's
// title in small spaced capitals over a faint rule.
void BounceView::paintRack(juce::Graphics& g) const {
  const auto rule = look_.inkColour(0.13f);
  g.setColour(rule);
  // Break the separator at the tab so it meets the panel without a seam.
  g.fillRect(kPaperX, kRackTop, controls_btn_.getX() - kPaperX, 1);
  g.fillRect(controls_btn_.getRight(), kRackTop, kPaperX + kPaperW - controls_btn_.getRight(), 1);
  for (int i = 1; i < 4; ++i) {
    g.fillRect(kPaperX + i * (kPaperW / 4), kRackTop, 1, kRackH);
  }
  // B1.9: each title and its rule drawn once into an image, then blitted.
  const auto title = [&](std::size_t slot, juce::Rectangle<int> col, int y, const char* text) {
    const juce::Rectangle<int> area(col.getX(), y, col.getWidth(), 20);
    if (!g.clipRegionIntersects(area)) {
      return; // B1.7: as the header, text not in the paint is not shaped
    }
    auto& cache = title_cache_[slot];
    cache.update(g, area, 1, juce::Colours::transparentBlack, [&](juce::Graphics& tg) {
      auto f = InkLookAndFeel::type(part_type::kTitle, juce::Font::bold);
      f.setExtraKerningFactor(0.14f);
      tg.setFont(f);
      tg.setColour(look_.inkColour(0.55f));
      tg.drawText(text, col.getX(), y, col.getWidth(), 14, juce::Justification::centredLeft, false);
      tg.setColour(rule);
      tg.fillRect(col.getX(), y + 19, col.getWidth(), 1);
    });
    cache.drawTo(g);
  };
  const char* const titles[] = {"MOTION", "PITCH", "NOTES", "RHYTHM"};
  for (int i = 0; i < 4; ++i) {
    const auto col = panel(i);
    title(static_cast<std::size_t>(i), col, col.getY(), titles[i]);
  }
}

juce::Colour BounceView::overlayInk(float alpha) const {
  const auto& c = ink::paper_style(ink_canvas_.paper()).ink;
  return juce::Colour(c.r, c.g, c.b).withAlpha(alpha);
}

// B5.2: what is drawn over the paper, in the paper's ink: the zones, the centre guide, the
// snap guides, the handles while editing, and the canvas's frame. The line and the balls are
// grains in the ink canvas.
void BounceView::paintOverChildren(juce::Graphics& g) {
  const auto canvas = canvasBounds();
  if (!g.clipRegionIntersects(canvas)) {
    return; // a control repainted elsewhere
  }
  const juce::Graphics::ScopedSaveState saved(g);
  g.reduceClipRegion(canvas);
  g.excludeClipRegion(controls_btn_.getBounds());
  if (ball_panel_->isVisible()) {
    g.excludeClipRegion(ball_panel_->getBounds());
  }
  if (line_count_->isVisible()) {
    g.excludeClipRegion(line_count_->getBounds());
  }
  const auto paper = ink_canvas_.paper();
  const auto accent = accent_for(paper);

  // What changes only with the Pitch settings, the paper or the size (the zones and their
  // names, the centre guide, the frame) is drawn once into an image at the canvas's density;
  // each frame then costs one blit, not dozens of fills and texts.
  {
    const double k = ink_canvas_.density();
    ensureGuide(); // B7.2
    const StaticOverlayKey key{edit_setup_.pitch, paper, canvas.getWidth(), canvas.getHeight(), k,
                               guide_.look};
    // B7.2: the guide's still lines in it, except while a handle is dragged.
    const std::uint64_t lines =
        guide_.look != guide::Look::Off && !drag_.valid() ? guide_serial_ : 0;
    if (!static_overlay_.isValid() || !(key == static_overlay_key_)) {
      static_overlay_key_ = key;
      overlay_lines_serial_ = lines;
      // B7.2: the image is reused when its size holds, and where it has ink is known from
      // what is drawn, not scanned for (a scan of every pixel: ≈ 4–8 ms at density 2).
      const int iw = std::max(1, static_cast<int>(std::lround(canvas.getWidth() * k)));
      const int ih = std::max(1, static_cast<int>(std::lround(canvas.getHeight() * k)));
      if (static_overlay_.isValid() && static_overlay_.getWidth() == iw &&
          static_overlay_.getHeight() == ih) {
        static_overlay_.clear(static_overlay_.getBounds());
      } else {
        static_overlay_ = juce::Image(juce::Image::ARGB, iw, ih, true, juce::NativeImageType());
      }
      juce::Graphics og(static_overlay_);
      og.addTransform(juce::AffineTransform::translation(static_cast<float>(-canvas.getX()),
                                                         static_cast<float>(-canvas.getY()))
                          .scaled(static_cast<float>(k)));
      paintStaticOverlay(og);
      static_overlay_ink_ = staticOverlayInk();
      overlay_lines_ink_ = lines != 0 ? guideLinesInk() : juce::RectangleList<int>();
    } else if (lines != overlay_lines_serial_) {
      redrawOverlayLines(lines, k);
    }
    const juce::Graphics::ScopedSaveState only_ink(g);
    if (!overlay_clip_ || g.reduceClipRegion(static_overlay_ink_)) {
      g.drawImage(static_overlay_, canvas.toFloat());
    }
  }
  // B7.2: the guide's lines drawn live while they move with a drag; what hits light.
  paintGuideLines(g, overlay_lines_serial_ == 0, true);

  // Optional peer-snap feedback guides (C-004-T4).
  if (peer_snap_active_) {
    g.setColour(accent.withAlpha(0.6f));
    if (peer_snap_show_y_) {
      float sx0 = 0.0f, sy = 0.0f, sx1 = 0.0f, sy_unused = 0.0f;
      worldToScreen(vp_.x_min, peer_snap_guide_y_, sx0, sy);
      worldToScreen(vp_.x_max, peer_snap_guide_y_, sx1, sy_unused);
      g.drawLine(sx0, sy, sx1, sy, 1.0f);
    }
    if (peer_snap_show_x_) {
      float sx = 0.0f, sy0 = 0.0f, sy1 = 0.0f, sx_unused = 0.0f;
      worldToScreen(peer_snap_guide_x_, vp_.y_min, sx, sy0);
      worldToScreen(peer_snap_guide_x_, vp_.y_max, sx_unused, sy1);
      g.drawLine(sx, sy0, sx, sy1, 1.0f);
    }
  }

  if (ring_) { // where inkFrame() put it: round the ball as it is inked, not where it is by now
    g.setColour(accent);
    g.drawEllipse(juce::Rectangle<float>(2.0f * kRingR, 2.0f * kRingR).withCentre(*ring_), kRingW);
  }
  // Handles (edit mode): paper-filled rings, as in the style studies. The ball line and its
  // ends in the accent and larger; the line's points in ink. B7.12 (D59): the pieces' handles
  // drawn apart from the points by shape, not by colour: diamonds (the user's choice, from
  // window snapshots of diamonds, squares and crosses).
  if (!proc_.isPlaying()) {
    enum class Mark { Ring, Diamond };
    // A mark of `shape` around (x, y), `r` its radius: paper-filled, outlined in c.
    const auto mark = [&](Mark shape, float x, float y, float r, juce::Colour c, float w) {
      juce::Path p;
      switch (shape) {
      case Mark::Ring:
        p.addEllipse(x - r, y - r, 2.0f * r, 2.0f * r);
        break;
      case Mark::Diamond: {
        const float d = r * 1.25f; // as much ink as a ring of r
        p.startNewSubPath(x, y - d);
        p.lineTo(x + d, y);
        p.lineTo(x, y + d);
        p.lineTo(x - d, y);
        p.closeSubPath();
        break;
      }
      }
      g.setColour(paper_colour(paper));
      g.fillPath(p);
      g.setColour(c);
      g.strokePath(p, juce::PathStrokeType(w));
    };
    // B7.12: a handle's diamond: as much ink as a point's ring.
    constexpr float kHandleR = 4.5f;
    // B7.6: a point off the paper: its ring on the edge, a small arrowhead between the ring
    // and the edge pointing the way it lies, and the coordinate that is off ("y 9.5").
    const auto pinned_mark = [&](Mark shape, double wx, double wy, float r, juce::Colour c,
                                 float w) {
      const auto at = onPaper(wx, wy);
      const auto x = static_cast<float>(at.x);
      const auto y = static_cast<float>(at.y);
      mark(shape, x, y, r, c, w);
      if (!at.pinned()) {
        return;
      }
      // The way out, as a unit vector (screen y down).
      float ux = static_cast<float>(at.out_x);
      float uy = static_cast<float>(-at.out_y);
      const float len = std::sqrt(ux * ux + uy * uy);
      ux /= len;
      uy /= len;
      const float tip = r + 9.0f;
      const float base = r + 2.0f;
      juce::Path arrow;
      arrow.addTriangle(x + ux * tip, y + uy * tip, x + ux * base - uy * 4.5f,
                        y + uy * base + ux * 4.5f, x + ux * base + uy * 4.5f,
                        y + uy * base - ux * 4.5f);
      g.setColour(c);
      g.fillPath(arrow);
      const auto value = [](double v) { // 9.5, −3, 9.25: two decimals at most, none trailing
        auto t = juce::String(std::round(v * 100.0) / 100.0, 2);
        if (t.containsChar('.')) {
          t = t.trimCharactersAtEnd("0").trimCharactersAtEnd(".");
        }
        return t == "-0" ? juce::String("0") : t.replace("-", juce::String::fromUTF8("\xe2\x88\x92"));
      };
      const juce::String text = at.out_y != 0 ? "y " + value(wy) : "x " + value(wx);
      const auto font = InkLookAndFeel::type(11.0f);
      g.setFont(font);
      const float tw = juce::GlyphArrangement::getStringWidth(font, text) + 2.0f;
      // Beside the ring, on the paper's side of it: right of it unless that runs off the paper.
      float tx = x + r + 4.0f;
      if (at.out_x > 0 || tx + tw > static_cast<float>(canvasBounds().getRight()) - 2.0f) {
        tx = x - r - 4.0f - tw;
      }
      const juce::Rectangle<float> box(tx, y - 6.5f, tw, 13.0f);
      g.setColour(paper_colour(paper).withAlpha(0.85f)); // readable over the bank's grains
      g.fillRect(box.expanded(2.0f, 0.0f));
      g.setColour(overlayInk(0.8f));
      g.drawText(text, box, juce::Justification::centredLeft, false);
    };
    const auto pinned_ring = [&](double wx, double wy, float r, juce::Colour c, float w) {
      pinned_mark(Mark::Ring, wx, wy, r, c, w);
    };
    const auto draw_line = [&](const BallLine& line) {
      const auto segment = screenLine(line);
      g.setColour(accent.withAlpha(0.7f));
      const float dashes[] = {4.0f, 3.0f};
      juce::Path ball_line, dashed;
      ball_line.startNewSubPath(segment.getStart());
      ball_line.lineTo(segment.getEnd());
      juce::PathStrokeType(1.2f).createDashedStroke(dashed, ball_line, dashes, 2);
      g.fillPath(dashed);
      pinned_ring(line.p0.x, line.p0.y, 6.0f, accent, 1.8f);
      pinned_ring(line.p1.x, line.p1.y, 6.0f, accent, 1.8f);
    };
    for (int i = 0; i < edit_setup_.lineCount(); ++i) {
      draw_line(edit_setup_.ballLine(i));
    }
    // The chosen ball line: both its ends larger, with an ink dot (as a chosen point).
    if (selected_line_ >= 0 && selected_line_ < edit_setup_.lineCount()) {
      const auto line = edit_setup_.ballLine(selected_line_);
      for (const auto& p : {line.p0, line.p1}) {
        const auto at = onPaper(p.x, p.y);
        const auto sx = static_cast<float>(at.x);
        const auto sy = static_cast<float>(at.y);
        mark(Mark::Ring, sx, sy, 8.0f, accent, 1.8f);
        g.setColour(accent);
        g.fillEllipse(sx - 2.5f, sy - 2.5f, 5.0f, 5.0f);
      }
    }
    if (drawing_line_ && drag_moved_ && screenLine(draft_line_).getLength() >= kMinDrawPx) {
      draw_line(draft_line_);
      const auto c = pebbleCentre((draft_line_.p0.x + draft_line_.p1.x) * 0.5,
                                  (draft_line_.p0.y + draft_line_.p1.y) * 0.5);
      g.setColour(accent.withAlpha(0.55f));
      g.fillEllipse(c.x - 5, c.y - 5, 10.0f, 10.0f);
    }
    const auto& segs = edit_setup_.curve.segments;
    const int pieces = static_cast<int>(segs.size());
    for (int i = 0; i < pieces; ++i) {
      if (!middleShown(i)) {
        continue; // B7.12: a straight piece: no handle, no arms (they would lie on the line)
      }
      // Control polygon: the handle's arms.
      const auto& seg = segs[static_cast<std::size_t>(i)];
      float x0, y0, x1, y1, x2, y2;
      worldToScreen(seg.control[0].x, seg.control[0].y, x0, y0);
      worldToScreen(seg.control[1].x, seg.control[1].y, x1, y1);
      worldToScreen(seg.control[2].x, seg.control[2].y, x2, y2);
      g.setColour(overlayInk(0.25f));
      g.drawLine(x0, y0, x1, y1, 1.0f);
      g.drawLine(x1, y1, x2, y2, 1.0f);
    }
    // The handles first, then the points over them (a point is never hidden by a handle).
    for (int i = 0; i < pieces; ++i) {
      if (middleShown(i)) {
        const auto& c = segs[static_cast<std::size_t>(i)].control[1];
        pinned_mark(Mark::Diamond, c.x, c.y, kHandleR, overlayInk(0.8f), 1.2f);
      }
    }
    for (int p = 0; p < line_point_count(edit_setup_.curve); ++p) {
      const auto c = line_point(edit_setup_.curve, p);
      pinned_ring(c.x, c.y, 5.0f, overlayInk(0.8f), 1.2f);
    }
    // B7.4: the chosen point: a larger ring with an ink dot in it (a shape, not a colour); a
    // box round it while the keyboard is on the line's points.
    const bool middle_chosen =
        selected_middle_ >= 0 &&
        selected_middle_ < static_cast<int>(edit_setup_.curve.segments.size());
    if (middle_chosen ||
        (selected_point_ >= 0 && selected_point_ < line_point_count(edit_setup_.curve))) {
      const auto p = middle_chosen
                         ? edit_setup_.curve.segments[static_cast<std::size_t>(selected_middle_)]
                               .control[1]
                         : line_point(edit_setup_.curve, selected_point_);
      const auto at = onPaper(p.x, p.y); // B7.6: where it is drawn
      const auto sx = static_cast<float>(at.x);
      const auto sy = static_cast<float>(at.y);
      // B7.12: a chosen handle keeps its own shape, larger, with the dot; a straight piece's
      // middle (chosen from the keyboard) shows only the keyboard's box.
      if (!middle_chosen || middleShown(selected_middle_)) {
        mark(middle_chosen ? Mark::Diamond : Mark::Ring, sx, sy, 7.0f, overlayInk(0.9f), 1.4f);
        g.setColour(overlayInk(0.9f));
        g.fillEllipse(sx - 2.5f, sy - 2.5f, 5.0f, 5.0f);
      }
      if (line_points_ != nullptr && line_points_->hasKeyboardFocus(false)) {
        g.setColour(overlayInk(0.7f));
        g.drawRect(juce::Rectangle<float>(sx - 11.0f, sy - 11.0f, 22.0f, 22.0f), 1.0f);
      }
    }
    paintBalls(g); // B7.9
    // B7.8: the lengths a proportion compares, under (across) or left of (up) the point.
    paintProportion(g, proportions_.x);
    paintProportion(g, proportions_.y);
    // B7.7, B7.8: what the snaps give, beside the dragged handle, in words (a line each).
    if (const auto labels = snapLabels();
        !labels.isEmpty() && (drag_.lineHandle() || drag_.is_line_end || ballPlaceDragged())) {
      const auto w = proportionPoint();
      const auto at = onPaper(w.x, w.y);
      const auto font = InkLookAndFeel::type(12.0f, juce::Font::italic);
      g.setFont(font);
      for (int i = 0; i < labels.size(); ++i) {
        const auto& text = labels[labels.size() - 1 - i]; // the first on top
        const float tw = juce::GlyphArrangement::getStringWidth(font, text) + 2.0f;
        float tx = static_cast<float>(at.x) + 12.0f;
        if (tx + tw > static_cast<float>(canvasBounds().getRight()) - 4.0f) {
          tx = static_cast<float>(at.x) - 12.0f - tw;
        }
        if (const int side = ballPanelSide(); side != 0) {
          // A dragged ball's words: away from its panel, past the heights' dimension line.
          const float past = proportions_.y.found() ? 44.0f : 12.0f;
          tx = side < 0 ? static_cast<float>(at.x) + past : static_cast<float>(at.x) - past - tw;
        }
        const juce::Rectangle<float> box(tx, static_cast<float>(at.y) - 22.0f - 15.0f * i, tw,
                                         14.0f);
        g.setColour(paper_colour(paper).withAlpha(0.85f));
        g.fillRect(box.expanded(2.0f, 0.0f));
        g.setColour(overlayInk(0.85f));
        g.drawText(text, box, juce::Justification::centredLeft, false);
      }
    }
  }

}

juce::StringArray BounceView::snapLabels() const {
  juce::StringArray out;
  if (drag_.is_line_end && peer_snap_show_x_) {
    const auto line = draggedLine();
    if (line.p0.x != 0.0 && line.p0.x == -line.p1.x) {
      out.add("1:1");
    }
  }
  for (const auto* s : {&proportions_.x, &proportions_.y}) {
    if (s->found()) {
      out.add(juce::String::fromUTF8(proportion_label(*s).c_str()));
    }
  }
  if (time_snap_label_.isNotEmpty()) {
    out.add(time_snap_label_);
  }
  return out;
}

std::vector<juce::Point<float>> BounceView::proportionAnchors(const ProportionSnap& s) const {
  std::vector<juce::Point<float>> out;
  const auto& line = edit_setup_.curve;
  const auto put = [&](bounce::core::curve::Vec2 w) {
    const auto at = onPaper(w.x, w.y);
    out.emplace_back(static_cast<float>(at.x), static_cast<float>(at.y));
  };
  const int count = line_point_count(line);
  const auto point = [&](int i) {
    if (i >= 0 && i < count) {
      put(line_point(line, i));
    }
  };
  const int p = pointOfHandle(drag_);
  switch (s.kind) {
  case ProportionKind::Pieces:
    point(p - 1);
    point(p);
    point(p + 1);
    break;
  case ProportionKind::Repeat: {
    const int k = s.step ? 1 : 0;
    if (s.before) {
      point(p - 2 - k);
      point(p - 1 - k);
      point(p - 1);
      point(p);
    } else {
      point(p);
      point(p + 1);
      point(p + 1 + k);
      point(p + 2 + k);
    }
    break;
  }
  case ProportionKind::ZoneMiddle:
    point(p);
    break;
  case ProportionKind::PieceMiddle:
    if (drag_.segment >= 0 && drag_.segment < static_cast<int>(line.segments.size())) {
      for (const auto& c : line.segments[static_cast<std::size_t>(drag_.segment)].control) {
        put(c);
      }
    }
    break;
  case ProportionKind::Height: {
    // The line under the two balls, the lower ball and the higher (one of them the dragged).
    const double x = proportionPoint().x;
    put({x, s.first.from});
    put({x, s.first.to});
    put({x, s.second.to});
    break;
  }
  case ProportionKind::None:
    break;
  }
  return out;
}

// B7.8: a dimension line along the two lengths compared (across: under the point; up: left
// of it; a zone's middle: on the keyboard's top), a tick at each end, each length's share
// written on it ("1", "2"), and faint dashed lines from the points it measures.
bool BounceView::ballPlaceDragged() const {
  return drag_.ball >= 0 && !drag_.throw_head &&
         drag_.ball < static_cast<int>(edit_setup_.balls.size());
}

int BounceView::ballPanelSide() const {
  if (!ballPlaceDragged() || ball_panel_ == nullptr || !ball_panel_->isVisible()) {
    return 0;
  }
  return ball_panel_->getBounds().toFloat().getCentreX() < ballCentre(drag_.ball).x ? -1 : 1;
}

bounce::core::curve::Vec2 BounceView::proportionPoint() const {
  if (ballPlaceDragged()) {
    const auto& init = edit_setup_.balls[static_cast<std::size_t>(drag_.ball)].init;
    return {init.x0, init.y0};
  }
  return handlePosition(drag_);
}

void BounceView::paintProportion(juce::Graphics& g, const ProportionSnap& s) const {
  if (!s.found() || !(drag_.lineHandle() || ballPlaceDragged())) {
    return;
  }
  const auto paper = ink_canvas_.paper();
  const auto accent = accent_for(paper);
  const auto canvas = canvasBounds().toFloat();
  const auto w = proportionPoint();
  const auto at = onPaper(w.x, w.y);
  const auto px = static_cast<float>(at.x);
  const auto py = static_cast<float>(at.y);
  const bool across = s.axis == 0;
  const auto along = [&](double v) {
    float sx = 0.0f, sy = 0.0f;
    if (across) {
      worldToScreen(v, 0.0, sx, sy);
      return sx;
    }
    worldToScreen(0.0, v, sx, sy);
    return sy;
  };
  const auto band_top = static_cast<float>(noteNamesBand().getY());
  float dim = 0.0f; // the dimension line's place across its own direction
  if (across) {
    if (s.kind == ProportionKind::ZoneMiddle) {
      dim = band_top - 7.0f;
    } else {
      dim = py + 26.0f;
      if (dim > band_top - 12.0f) {
        dim = py - 26.0f;
      }
    }
  } else {
    dim = px - 30.0f;
    if (dim < canvas.getX() + 24.0f) {
      dim = px + 30.0f;
    }
    if (const int side = ballPanelSide(); side != 0) {
      dim = side < 0 ? px + 30.0f : px - 30.0f; // a dragged ball's: away from its panel
    }
  }
  const auto pt = [&](float a, float d) {
    return across ? juce::Point<float>(a, d) : juce::Point<float>(d, a);
  };
  // Dashed lines from each point measured to the dimension line.
  {
    juce::Path lead;
    const auto anchors = proportionAnchors(s);
    for (const auto& a : anchors) {
      const float on = across ? a.x : a.y;
      const float from = across ? a.y : a.x;
      if (std::abs(from - dim) < 3.0f) {
        continue;
      }
      lead.startNewSubPath(pt(on, from));
      lead.lineTo(pt(on, dim));
    }
    const float dashes[] = {2.0f, 3.0f};
    juce::PathStrokeType(1.0f).createDashedStroke(lead, lead, dashes, 2);
    g.setColour(overlayInk(0.35f));
    g.fillPath(lead);
  }
  const auto font = InkLookAndFeel::type(11.0f);
  g.setFont(font);
  const auto length = [&](double from_w, double to_w, int share) {
    const float a = along(from_w);
    const float b = along(to_w);
    g.setColour(accent.withAlpha(0.85f));
    g.drawLine(juce::Line<float>(pt(a, dim), pt(b, dim)), 1.2f);
    for (const float e : {a, b}) {
      g.drawLine(juce::Line<float>(pt(e, dim - 4.0f), pt(e, dim + 4.0f)), 1.2f);
    }
    if (s.kind == ProportionKind::ZoneMiddle) {
      return; // a key is narrow: its middle tick and the words say it
    }
    const juce::String text(share);
    const float tw = juce::GlyphArrangement::getStringWidth(font, text) + 2.0f;
    const float mid = 0.5f * (a + b);
    juce::Rectangle<float> box;
    // The share on the side of the line away from the point (clear of the other axis's line).
    if (across) {
      box = {mid - 0.5f * tw, dim > py ? dim + 3.0f : dim - 15.0f, tw, 12.0f};
    } else {
      box = {dim < px ? dim - 6.0f - tw : dim + 6.0f, mid - 6.0f, tw, 12.0f};
    }
    g.setColour(paper_colour(paper).withAlpha(0.85f));
    g.fillRect(box.expanded(1.5f, 0.0f));
    g.setColour(overlayInk(0.9f));
    g.drawText(text, box, juce::Justification::centred, false);
  };
  length(s.first.from, s.first.to, s.a);
  length(s.second.from, s.second.to, s.b);
}


// B7.2: where paintStaticOverlay() puts ink, in this view's coordinates, rounded outward by a
// pixel (its antialiasing): the note names' band (the guide's keys and names), the guide's
// still lines when they are in, the centre guide.
juce::RectangleList<int> BounceView::staticOverlayInk() const {
  const auto canvas = canvasBounds();
  juce::RectangleList<int> out;
  const auto add = [&](juce::Rectangle<float> r) {
    out.add(r.expanded(1.0f).getSmallestIntegerContainer().getIntersection(canvas));
  };
  add(noteNamesBand().toFloat());
  if (overlay_lines_serial_ != 0) {
    out.add(guideLinesInk());
  }
  float sx = 0.0f, sy_unused = 0.0f;
  worldToScreen(curveCenterX(), 0.0, sx, sy_unused);
  add({sx - 0.5f, static_cast<float>(canvas.getY()) + 6.0f, 1.0f,
       static_cast<float>(canvas.getHeight()) - 28.0f});
  out.consolidate();
  return out;
}

int BounceView::overlayInkOutside() const {
  if (!static_overlay_.isValid()) {
    return 0;
  }
  const auto canvas = canvasBounds();
  const double k = static_cast<double>(static_overlay_.getWidth()) / canvas.getWidth();
  const juce::Image::BitmapData bits(static_overlay_, juce::Image::BitmapData::readOnly);
  int outside = 0;
  for (int y = 0; y < bits.height; ++y) {
    for (int x = 0; x < bits.width; ++x) {
      if (bits.getPixelColour(x, y).getAlpha() != 0 &&
          !static_overlay_ink_.containsPoint(
              juce::Point<int>(canvas.getX() + static_cast<int>(std::floor(x / k)),
                               canvas.getY() + static_cast<int>(std::floor(y / k))))) {
        ++outside;
      }
    }
  }
  return outside;
}

int BounceView::overlayStalePixels() const {
  if (!static_overlay_.isValid()) {
    return 0;
  }
  const auto canvas = canvasBounds();
  const double k = static_cast<double>(static_overlay_.getWidth()) / canvas.getWidth();
  juce::Image fresh(juce::Image::ARGB, static_overlay_.getWidth(), static_overlay_.getHeight(), true,
                    juce::NativeImageType());
  {
    juce::Graphics og(fresh);
    og.addTransform(juce::AffineTransform::translation(static_cast<float>(-canvas.getX()),
                                                       static_cast<float>(-canvas.getY()))
                        .scaled(static_cast<float>(k)));
    paintStaticOverlay(og);
  }
  const juce::Image::BitmapData a(static_overlay_, juce::Image::BitmapData::readOnly);
  const juce::Image::BitmapData b(fresh, juce::Image::BitmapData::readOnly);
  int differ = 0;
  for (int y = 0; y < a.height; ++y) {
    for (int x = 0; x < a.width; ++x) {
      differ += a.getPixelColour(x, y).getARGB() != b.getPixelColour(x, y).getARGB() ? 1 : 0;
    }
  }
  return differ;
}

// B7.2: where the guide's still lines put ink (each 1 px rectangle grown by a pixel).
juce::RectangleList<int> BounceView::guideLinesInk() const {
  const auto canvas = canvasBounds();
  juce::RectangleList<int> out;
  for (const auto& list : guide_rules_) {
    for (const auto& r : list) {
      out.add(r.expanded(1.0f).getSmallestIntegerContainer().getIntersection(canvas));
    }
  }
  out.consolidate();
  return out;
}

// B7.2: the cached overlay with the lines of guide build `serial` (0: none) in place of the
// ones it has: only where the old lines were and the new ones go is cleared, and all of the
// overlay drawn again there, clipped (whole, it cost ≈ 2.5 ms a release).
void BounceView::redrawOverlayLines(std::uint64_t serial, double k) {
  const auto canvas = canvasBounds();
  overlay_lines_serial_ = serial;
  juce::RectangleList<int> area = overlay_lines_ink_;
  overlay_lines_ink_ = serial != 0 ? guideLinesInk() : juce::RectangleList<int>();
  area.add(overlay_lines_ink_);
  juce::RectangleList<int> px; // in the image's pixels, rounded outward
  for (const auto& r : area) {
    px.add(((r - canvas.getPosition()).toDouble() * k)
               .getSmallestIntegerContainer()
               .getIntersection(static_overlay_.getBounds()));
  }
  px.consolidate();
  for (const auto& r : px) {
    static_overlay_.clear(r);
  }
  {
    juce::Graphics og(static_overlay_);
    og.reduceClipRegion(px);
    og.addTransform(juce::AffineTransform::translation(static_cast<float>(-canvas.getX()),
                                                       static_cast<float>(-canvas.getY()))
                        .scaled(static_cast<float>(k)));
    paintStaticOverlay(og);
  }
  static_overlay_ink_ = staticOverlayInk();
}

// B5.2: the overlays that stay put while the balls run, drawn into static_overlay_. B5.9: no
// frame round the paper any more (mock B): it runs into the page.
void BounceView::paintStaticOverlay(juce::Graphics& g) const {
  const auto canvas = canvasBounds();
  paintPitchZones(g);
  if (overlay_lines_serial_ != 0) {
    paintGuideLines(g, true, false); // B7.2: the still lines (no hit lights the cached image)
  }

  // Center-X align guide (thin vertical clip at fixed world x=0).
  {
    const double xc = curveCenterX();
    float sx = 0.0f, sy_unused = 0.0f;
    worldToScreen(xc, 0.0, sx, sy_unused);
    g.setColour(overlayInk(0.12f));
    g.drawLine(sx, static_cast<float>(canvas.getY()) + 6.0f, sx,
               static_cast<float>(canvas.getBottom()) - 22.0f, 1.0f);
  }
}

// B5.2: the ink canvas's frame: the balls where the audio thread last put them (B1.1), or
// their start positions until it shows the program Play just started, and the line.
InkCanvas::FrameStats BounceView::inkFrame(double now) {
  const auto& shown = proc_.pullDisplay();
  const bool live = proc_.isPlaying() && proc_.displayIsCurrent();
  const int n = std::clamp(live ? shown.ball_count : static_cast<int>(edit_setup_.balls.size()),
                           0, static_cast<int>(spots_.size()));
  for (int i = 0; i < n; ++i) {
    auto& spot = spots_[static_cast<std::size_t>(i)];
    if (live) {
      const auto& pose = shown.poses[static_cast<std::size_t>(i)];
      const auto& v = shown.motion[static_cast<std::size_t>(i)];
      spot = {pose.pos.x, pose.pos.y, pose.settled || v.waiting, v.gravity};
    } else {
      const auto& init = edit_setup_.balls[static_cast<std::size_t>(i)].init;
      spot = {init.x0, init.y0, false};
    }
  }
  // B5.4: the hits since the last frame. Only those of the program shown, and recent
  // (a closed editor leaves a backlog, or the hits of a run that has since restarted).
  // B5.9: each also goes to the parts (the note, velocity and beat it made; display only).
  const PitchMap& pitch = ctx_.pitch;
  const int zones = zone_count(pitch);
  int n_strikes = 0;
  for (;;) {
    const int got = proc_.pullHits(hit_marks_.data(), static_cast<int>(hit_marks_.size()));
    for (int i = 0; i < got; ++i) {
      const HitMark& h = hit_marks_[static_cast<std::size_t>(i)];
      if (!live || h.serial != shown.serial || !(std::abs(h.t - shown.play_time) <= 0.5) ||
          n_strikes >= static_cast<int>(strikes_.size())) {
        continue;
      }
      const auto seed = static_cast<std::uint32_t>(h.seq) * 2654435761u ^
                        static_cast<std::uint32_t>(h.ball) * 40503u ^
                        static_cast<std::uint32_t>(h.serial);
      const double g = h.ball >= 0 && h.ball < n
                           ? shown.motion[static_cast<std::size_t>(h.ball)].gravity : shown.gravity;
      strikes_[static_cast<std::size_t>(n_strikes++)] = {
          h.x, h.y, h.nx, h.ny, h.speed, g, seed, h.ball, h.t};
      PartHit part;
      part.wall = now;
      part.ball = h.ball;
      part.note = pitch.source == PitchSource::Classic
                      ? default_map_pitch(h.ball)
                      : zone_pitch(pitch, zone_of_x(h.x, pitch.field_half_width, zones));
      part.velocity = shape_velocity(notes_, h.speed);
      if (h.ball >= 0 && h.ball < static_cast<int>(edit_setup_.balls.size())) {
        part.velocity = ball_velocity(
            part.velocity, edit_setup_.balls[static_cast<std::size_t>(h.ball)].motion.velocity_max);
      }
      part.strength = std::clamp(8.0f * h.speed / 127.0f, 0.0f, 1.0f);
      // Tempo lock: physics seconds are half-beats (L-61); free: the tempo in use.
      part.beat = shown.lock_active ? h.t * 2.0 : h.t * shown.bpm / 60.0;
      ctx_.hits.push(part);
    }
    if (got < static_cast<int>(hit_marks_.size())) {
      break;
    }
  }
  // B5.5: how the balls run, for the orbit trace. A new program starts a new trace; the
  // host's restarts (its loops, N-bar sections) replay the same paths over it.
  ink::Motion motion;
  motion.live = live;
  motion.run = shown.serial;
  motion.leg = shown.restarts;
  motion.t = shown.play_time;
  motion.gravity = shown.gravity;
  motion.trace = trace_btn_.getToggleState();
  {
    const PitchMap m = sanitized(edit_setup_.pitch);
    // B7.2: a hit lights its zone's key and lines (Position source only: in Classic the note
    // follows the ball, not the place).
    guide_now_ = now;
    if (guide_.look != guide::Look::Off && m.source == PitchSource::Position) {
      const int n = zone_count(m);
      for (int i = 0; i < n_strikes; ++i) {
        const int zone = zone_of_x(strikes_[static_cast<std::size_t>(i)].x, m.field_half_width, n);
        if (zone < static_cast<int>(key_struck_.size())) {
          key_struck_[static_cast<std::size_t>(zone)] = now;
        }
      }
      for (int zone = 0; zone < std::min(n, static_cast<int>(key_struck_.size())); ++zone) {
        // Lit, or one frame past its last light (to clear it).
        if (now - key_struck_[static_cast<std::size_t>(zone)] <= kKeyLitSeconds + 0.1) {
          repaint(guideZoneArea(zone));
        }
      }
    }
  }
  placeRing(n);
  const ink::View world{vp_.x_min, vp_.x_max, vp_.y_min, vp_.y_max};
  // B5.7: with reduced motion the bank jumps to its new shape and dust lies where it lands.
  return ink_canvas_.frame(world, edit_setup_.curve, spots_.data(), n, now, calm_,
                           strikes_.data(), n_strikes, &motion);
}

// The ring is drawn over the canvas and reaches past the ball's ink, so the tiles the canvas
// repaints need not hold all of it: what it covered and what it covers now are repainted here.
void BounceView::placeRing(int balls) {
  const auto canvas = canvasBounds();
  const auto area = [&](juce::Point<float> c) { // its stroke's outer edge, and 1 px of antialiasing
    const float d = 2.0f * (kRingR + 0.5f * kRingW + 1.0f);
    return juce::Rectangle<float>(d, d).withCentre(c);
  };
  std::optional<juce::Point<float>> ring;
  if (proc_.isPlaying() && selected_ball_ >= 0 && selected_ball_ < balls) {
    const auto& spot = spots_[static_cast<std::size_t>(selected_ball_)];
    juce::Point<float> c;
    worldToScreen(spot.x, spot.y, c.x, c.y);
    c.y -= static_cast<float>(ink::kPebbleRadius);
    if (area(c).intersects(canvas.toFloat())) { // false too for a ball with no place (NaN)
      ring = c;
    }
  }
  if (ring == ring_) {
    return;
  }
  juce::Rectangle<float> changed;
  for (const auto& r : {ring_, ring}) {
    if (r) {
      changed = changed.isEmpty() ? area(*r) : changed.getUnion(area(*r));
    }
  }
  ring_ = ring;
  repaint(changed.getSmallestIntegerContainer().getIntersection(canvas));
}

// B2.2: the Position zones (PITCH_MAP.md), mirrored about x = 0, zone z from
// zone_lower_bound(z) to zone_lower_bound(z + 1) on each side (the same edges the audio
// thread uses); the top zone runs on past the field's edge, as it sounds. B5.6 (D33): no
// bands on the paper any more. What stays is each zone's note name along the bottom: every octave of the
// Root, and between them every `stride`-th zone, so names never crowd (B5.9: the zones are
// narrower on the wider paper). The top zone sounds on past the field's edge; its name sits
// over one zone's width beyond its start, not out at the paper's edge.
void BounceView::paintPitchZones(juce::Graphics& g) const {
  const PitchMap m = sanitized(edit_setup_.pitch);
  if (m.source != PitchSource::Position) {
    return; // Classic: the note follows the ball, not the place
  }
  if (guide_.look != guide::Look::Off) {
    paintGuideKeys(g); // B7.2: the note names fold into the guide's keyboard
    return;
  }
  const auto canvas = canvasBounds().toFloat();
  const int n = zone_count(m);
  const int k = notes_per_octave(scale_mask(m));
  const double w = m.field_half_width;
  const float bottom = canvas.getBottom() - 1.0f;
  const float label_h = static_cast<float>(kNoteNameH); // noteNamesBand()
  const auto font = InkLookAndFeel::type(12.0f); // B5.7: the controls' type
  g.setFont(font);

  auto screen_x = [&](double wx) {
    float sx = 0.0f, sy = 0.0f;
    worldToScreen(wx, 0.0, sx, sy);
    return std::clamp(sx, canvas.getX(), canvas.getRight());
  };
  const float zone_px = screen_x(w / n) - screen_x(0.0);
  const int stride = std::max(1, static_cast<int>(std::ceil(26.0f / std::max(1.0f, zone_px))));

  for (int z = 0; z < n; ++z) {
    const int in_octave = z % k;
    const bool octave = in_octave == 0;
    if (!octave && (in_octave % stride != 0 || k - in_octave < stride)) {
      continue;
    }
    const double lo = zone_lower_bound(w, n, z);
    const double hi = z + 1 < n ? zone_lower_bound(w, n, z + 1) : lo + w / n;
    const juce::String label(note_name(zone_pitch(m, z)).c_str());
    const float text_w = juce::GlyphArrangement::getStringWidth(font, label) + 4.0f;

    for (int side = 0; side < 2; ++side) {
      if (z == 0 && side == 1) {
        break; // the centre zone is one stretch across x = 0
      }
      const double a = z == 0 ? -hi : (side == 0 ? lo : -hi);
      const double b = z == 0 ? hi : (side == 0 ? hi : -lo);
      const float x0 = screen_x(a);
      const float x1 = screen_x(b);
      if (x1 - x0 <= 0.0f) {
        continue;
      }
      g.setColour(overlayInk(octave ? 0.8f : 0.45f));
      const float box_w = std::max(x1 - x0, text_w);
      g.drawText(label,
                 juce::Rectangle<float>(0.5f * (x0 + x1 - box_w), bottom - label_h, box_w,
                                        label_h),
                 juce::Justification::centred, false);
    }
  }
}

// ---- B7.2: where each note is ------------------------------------------------------------

void BounceView::setNoteGuide(guide::Look look) {
  if (look == guide_look_) {
    return;
  }
  guide_look_ = look;
  repaint(canvasBounds());
}

namespace {
bool same_line(const std::vector<bounce::core::curve::CompiledBezierSegment>& a,
               const std::vector<bounce::core::curve::CompiledBezierSegment>& b) {
  if (a.size() != b.size()) {
    return false;
  }
  for (std::size_t i = 0; i < a.size(); ++i) {
    if (a[i].kind != b[i].kind) {
      return false;
    }
    for (std::size_t c = 0; c < a[i].control.size(); ++c) {
      if (a[i].control[c].x != b[i].control[c].x || a[i].control[c].y != b[i].control[c].y) {
        return false;
      }
    }
  }
  return true;
}
} // namespace

// Built again only when what it is drawn from changed: while playing, never (the line and
// the mapping hold still); while a handle is dragged, once a paint (≈ 0.1 ms: ≤ 196 lines,
// each a few segments' crossings bisected).
void BounceView::ensureGuide() {
  const auto canvas = canvasBounds();
  auto& k = guide_key_;
  if (k.valid && k.look == guide_look_ && k.pitch == edit_setup_.pitch &&
      k.width == canvas.getWidth() && k.height == canvas.getHeight() &&
      same_line(k.line, edit_setup_.curve.segments)) {
    return;
  }
  k.valid = true;
  k.look = guide_look_;
  k.pitch = edit_setup_.pitch;
  k.width = canvas.getWidth();
  k.height = canvas.getHeight();
  k.line = edit_setup_.curve.segments;
  ++guide_serial_; // the lines' layer is drawn again
  ink::View view{vp_.x_min, vp_.x_max, vp_.y_min, vp_.y_max,
                 static_cast<double>(canvas.getWidth()), static_cast<double>(canvas.getHeight())};
  guide::build(guide_, guide_look_, edit_setup_.pitch, edit_setup_.curve, view);

  // The lines as they are filled: 1 px rectangles (vertical), filled as one list each for
  // the plain and the octave lines (a path per line cost ≈ 0.14 ms a paint, L-77).
  for (auto& r : guide_rules_) {
    r.clear();
  }
  const auto ox = static_cast<float>(canvas.getX());
  const auto oy = static_cast<float>(canvas.getY());
  for (const auto& l : guide_.lines) {
    if (l.shown()) {
      guide_rules_[l.octave ? 1 : 0].addWithoutMerging(juce::Rectangle<float>(
          ox + static_cast<float>(l.top_x) - 0.5f, oy + static_cast<float>(l.top_y), 1.0f,
          static_cast<float>(l.foot_y - l.top_y)));
    }
  }
}

float BounceView::keyLit(int z) const {
  if (z < 0 || z >= static_cast<int>(key_struck_.size())) {
    return 0.0f;
  }
  const double age = guide_now_ - key_struck_[static_cast<std::size_t>(z)];
  return age < 0.0 ? 0.0f : static_cast<float>(std::max(0.0, 1.0 - age / kKeyLitSeconds));
}

juce::Rectangle<int> BounceView::guideZoneArea(int z) const {
  const auto canvas = canvasBounds();
  const auto top = static_cast<double>(canvas.getY());
  const auto left = static_cast<double>(canvas.getX());
  juce::Rectangle<double> area;
  const auto add = [&](double x0, double y0, double x1, double y1) {
    const auto r = juce::Rectangle<double>::leftTopRightBottom(std::min(x0, x1), std::min(y0, y1),
                                                               std::max(x0, x1), std::max(y0, y1))
                       .translated(left, top);
    area = area.isEmpty() ? r : area.getUnion(r);
  };
  for (const auto& key : guide_.keys) {
    if (key.zone == z) {
      add(key.x0, guide_.band_top, key.x1, guide_.band_top + guide_.band_h);
    }
  }
  for (const auto& l : guide_.lines) {
    if (l.shown() && (l.lit_a == z || l.lit_b == z)) {
      add(l.foot_x - 0.5, l.foot_y, l.top_x + 0.5, l.top_y); // its 1 px width: getUnion() drops a rectangle without one
    }
  }
  return area.expanded(2.0).getSmallestIntegerContainer().getIntersection(canvas);
}

// The keyboard and its names, into the cached overlay (they follow only the mapping).
void BounceView::paintGuideKeys(juce::Graphics& g) const {
  const auto canvas = canvasBounds().toFloat();
  const float top = canvas.getY() + static_cast<float>(guide_.band_top);
  const float band = static_cast<float>(guide_.band_h);
  const auto ox = canvas.getX();
  // One key per zone. Sharp notes filled; every Root's name, the others' where they fit.
  const auto font = InkLookAndFeel::type(10.0f);
  g.setFont(font);
  for (const auto& k : guide_.keys) {
    const float x0 = ox + static_cast<float>(k.x0);
    const float x1 = ox + static_cast<float>(k.x1);
    const juce::Rectangle<float> r(x0, top, x1 - x0, band);
    if (!g.clipRegionIntersects(r.expanded(1.0f).getSmallestIntegerContainer())) {
      continue; // B7.2: only the lines' strips are being drawn again
    }
    // Keep falling grains behind the labels.
    g.setColour(paper_colour(ink_canvas_.paper()));
    g.fillRect(r);
    if (k.black) {
      g.setColour(overlayInk(0.55f));
      g.fillRect(r);
    }
    g.setColour(overlayInk(0.35f));
    g.drawRect(r.reduced(0.25f, 0.0f), 0.8f);
  }
  // A note set by hand: in italics, underlined, and shown even where it does not fit.
  const auto hand = InkLookAndFeel::type(10.0f, juce::Font::italic);
  for (const auto& k : guide_.keys) {
    const juce::String name(note_name(k.note).c_str());
    const float x0 = ox + static_cast<float>(k.x0);
    const float x1 = ox + static_cast<float>(k.x1);
    const auto& f = k.manual ? hand : font;
    const float tw = juce::GlyphArrangement::getStringWidth(f, name);
    const bool fits = tw + 3.0f <= x1 - x0;
    if (!k.root && !k.manual && !fits) {
      continue;
    }
    const juce::Rectangle<float> box(0.5f * (x0 + x1) - 0.5f * tw - 2.0f, top + 3.0f, tw + 4.0f,
                                     band - 6.0f);
    if (!g.clipRegionIntersects(box.withY(top).withHeight(band).expanded(1.0f)
                                    .getSmallestIntegerContainer())) {
      continue;
    }
    if (!fits) {
      // A Root wider than its key: on a patch of paper over its neighbours.
      g.setColour(paper_colour(ink_canvas_.paper()));
      g.fillRect(box);
    }
    g.setColour(k.black && fits ? paper_colour(ink_canvas_.paper()).withAlpha(0.95f)
                                : overlayInk(k.root || k.manual ? 0.9f : 0.5f));
    g.setFont(f);
    g.drawText(name, box.withY(top).withHeight(band), juce::Justification::centred, false);
    if (k.manual) {
      const float cx = 0.5f * (x0 + x1);
      const float base = top + 0.5f * band + 0.5f * f.getAscent() + 1.5f;
      g.fillRect(juce::Rectangle<float>(cx - 0.5f * tw, base, tw, 0.8f));
    }
  }
  g.setFont(font);
}

// The lines (they follow the line, so they are drawn at every paint, from what ensureGuide
// made), then what the hits light: keys and lines, fading with the line's stretch.
void BounceView::paintGuideLines(juce::Graphics& g, bool still, bool lit) const {
  if (guide_.look == guide::Look::Off) {
    return;
  }
  if (still) {
    g.setColour(overlayInk(kRuleAlpha));
    g.fillRectList(guide_rules_[0]);
    g.setColour(overlayInk(kOctaveRuleAlpha));
    g.fillRectList(guide_rules_[1]);
  }
  if (!lit) {
    return;
  }
  const auto canvas = canvasBounds().toFloat();
  const float ox = canvas.getX();
  const float oy = canvas.getY();
  const float top = oy + static_cast<float>(guide_.band_top);
  const float band = static_cast<float>(guide_.band_h);
  const int n = std::min(guide_.zones, static_cast<int>(key_struck_.size()));
  bool any = false;
  for (int z = 0; z < n && !any; ++z) {
    any = keyLit(z) > 0.0f;
  }
  if (!any) {
    return;
  }
  // Gathered by how lit they are, in kLitLevels steps of the fade, and filled one list a
  // step: a fill a key and a line cost ≈ 0.2 ms a paint with every zone struck (L-77).
  std::array<juce::RectangleList<float>, kLitLevels> sharp, natural, lines;
  const auto level = [](float l) {
    return std::clamp(static_cast<int>(std::ceil(l * kLitLevels)), 1, kLitLevels) - 1;
  };
  for (const auto& k : guide_.keys) {
    const float l = keyLit(k.zone);
    if (l <= 0.0f) {
      continue;
    }
    const float x0 = ox + static_cast<float>(k.x0);
    const float x1 = ox + static_cast<float>(k.x1);
    (k.black ? sharp : natural)[static_cast<std::size_t>(level(l))].addWithoutMerging(
        juce::Rectangle<float>(x0 + 1.0f, top + 1.0f, x1 - x0 - 2.0f, band - 2.0f));
  }
  for (const auto& line : guide_.lines) {
    if (!line.shown()) {
      continue;
    }
    const float l = std::max(keyLit(line.lit_a), keyLit(line.lit_b));
    if (l <= 0.0f) {
      continue;
    }
    // Vertical: a rectangle, not a path (a path per line cost ≈ 0.14 ms a paint).
    lines[static_cast<std::size_t>(level(l))].addWithoutMerging(
        juce::Rectangle<float>(ox + static_cast<float>(line.top_x) - 0.5f,
                               oy + static_cast<float>(line.top_y), 1.0f,
                               static_cast<float>(line.foot_y - line.top_y)));
  }
  const auto paper = paper_colour(ink_canvas_.paper());
  for (int i = 0; i < kLitLevels; ++i) {
    const float l = static_cast<float>(i + 1) / kLitLevels;
    const auto at = static_cast<std::size_t>(i);
    // A sharp key lightens, a natural one darkens.
    if (!sharp[at].isEmpty()) {
      g.setColour(paper.withAlpha(0.6f * l));
      g.fillRectList(sharp[at]);
    }
    if (!natural[at].isEmpty()) {
      g.setColour(overlayInk(0.5f * l));
      g.fillRectList(natural[at]);
    }
    if (!lines[at].isEmpty()) {
      g.setColour(overlayInk(kLitLineAlpha * l));
      g.fillRectList(lines[at]);
    }
  }
}

void BounceView::ControlsTab::paintButton(juce::Graphics& g, bool hover, bool down) {
  const bool active = hover || down || hasKeyboardFocus(true);
  const auto ink = active ? look.accentColour() : look.inkColour();
  // Only the shoulders are rounded. The base is open to the rack below.
  const float w = static_cast<float>(getWidth());
  const float h = static_cast<float>(getHeight());
  juce::Path tab;
  tab.startNewSubPath(0.5f, h);
  tab.lineTo(0.5f, 6.5f);
  tab.quadraticTo(0.5f, 0.5f, 6.5f, 0.5f);
  tab.lineTo(w - 6.5f, 0.5f);
  tab.quadraticTo(w - 0.5f, 0.5f, w - 0.5f, 6.5f);
  tab.lineTo(w - 0.5f, h);
  g.setColour(look.paperColour());
  g.fillPath(tab);
  if (active) {
    g.setColour(ink.withAlpha(down ? 0.12f : 0.06f));
    g.fillPath(tab);
  }
  g.setColour(ink.withAlpha(active ? 0.6f : 0.25f));
  g.strokePath(tab, juce::PathStrokeType(1.0f));
  const float x = w * 0.5f, y = h * 0.5f + 0.5f;
  const float d = getToggleState() ? -2.5f : 2.5f;
  juce::Path chevron;
  chevron.startNewSubPath(x - 5, y - d);
  chevron.lineTo(x, y + d);
  chevron.lineTo(x + 5, y - d);
  g.setColour(ink.withAlpha(active ? 1.0f : 0.82f));
  g.strokePath(chevron, juce::PathStrokeType(1.7f, juce::PathStrokeType::curved,
                                             juce::PathStrokeType::rounded));
}

void BounceView::setControlsVisible(bool visible) {
  if (rack_open_ == visible) return;
  rack_open_ = visible;
  controls_btn_.setTitle(visible ? "Hide controls" : "Show controls");
  controls_btn_.setToggleState(!visible, juce::dontSendNotification);
  slide_from_ = rack_offset_;
  slide_start_ = juce::Time::getMillisecondCounterHiRes() * 1.0e-3;
  if (visible) showRackParts(true);
  if (calm_ || !isShowing()) slideControls(slide_start_ + 1);
}

void BounceView::slideControls(double now) {
  const int end = rack_open_ ? 0 : kSlide;
  if (rack_offset_ == end) return;
  const double t = calm_ ? 1.0 : std::clamp((now-slide_start_)/0.28, 0.0, 1.0);
  const int offset = slide_from_ + static_cast<int>(std::lround((end-slide_from_)*t*t*(3-2*t)));
  if (offset == rack_offset_) return;
  rack_offset_ = offset;
  if (offset == kSlide) showRackParts(false);
  resized();
  repaint();
}

void BounceView::showRackParts(bool visible) {
  controls_visible_ = visible;
  // Leave the keyboard guide, editor handles and transport on the paper.
  for (auto* part : std::initializer_list<juce::Component*>{
           balls_num_, balls_caption_, &reset_balls_btn_, rings_, time_words_, tempo_num_,
           bpm_caption_, fall_draw_, source_words_, range_text_, scale_words_, keys_,
           length_words_, length_draw_, vel_draw_, vel_captions_[0], vel_captions_[1],
           vel_captions_[2], vmin_num_, vmax_num_, vcurve_num_, grid_caption_, grid_words_,
           &triplets_btn_, grid_draw_, swing_caption_, swing_num_}) {
    part->setVisible(visible);
  }
  const bool host = proc_.wrapperType != juce::AudioProcessor::wrapperType_Standalone;
  restart_caption_->setVisible(visible && host);
  restart_words_->setVisible(visible && host);
  bars_caption_->setVisible(visible && host);
  updateParts(); // apply the current tempo and note length modes
}

void BounceView::resized() {
  // Keep the tab on the same edge throughout the slide, clear of the resize corner.
  controls_btn_.setBounds(kBaseWidth - 20 - kTabW, kRackTop + rack_offset_ - kTabH,
                          kTabW, kTabH);
  // The header: play / pause and reset in the middle; the trace switch at the right.
  play_btn_.setBounds(kBaseWidth / 2 - 39, 7, 38, 38);
  reset_btn_.setBounds(kBaseWidth / 2 + 11, 10, 32, 32);
  trace_btn_.setBounds(kBaseWidth - 22 - 84, 11, 84, 30);
  shapes_btn_.setBounds(kBaseWidth / 2 - 39 - 30 - 96, 11, 96, 30); // B7.5: left of play
  preset_bar_->setBounds(kBaseWidth / 2 + 70, 8, 400, 34); // B6.1: right of reset

  ink_canvas_.setBounds(canvasBounds());
  layoutZoneGrips(); // B7.11
  line_points_->setBounds(canvasBounds()); // B7.4: takes no click
  ball_keys_->setBounds(canvasBounds());   // B7.9: nor this

  const int top = kRackTop + rack_offset_ + kTitleInset + 24; // under a panel's title and its rule
  // ---- Motion.
  {
    const auto col = panel(0);
    Row row{col.getX(), top};
    row.add(*balls_num_, balls_num_->idealWidth(), 4);
    row.add(*balls_caption_, balls_caption_->idealWidth());
    reset_balls_btn_.setBounds(col.getRight() - 80, top, 80, kRowH);
    rings_->setBounds(col.getX(), top + kRowH + 2, col.getWidth(), 22);
    Row r2{col.getX(), top + kRowH + 26};
    r2.right = col.getRight();
    r2.addRight(*bpm_caption_, bpm_caption_->idealWidth(), 3);
    r2.addRight(*tempo_num_, tempo_num_->idealWidth(), 6);
    r2.add(*time_words_, time_words_->idealWidth(), 10);
    const int after_time = r2.x;
    r2.add(*g_caption_, g_caption_->idealWidth(), 2);
    r2.add(*gravity_num_, gravity_num_->idealWidth());
    r2.x = after_time;
    r2.add(*fall_words_, fall_words_->idealWidth());
    fall_draw_->setBounds(col.getX(), r2.y + kRowH, col.getWidth(), 80);
  }
  // ---- Pitch.
  {
    const auto col = panel(1);
    Row row{col.getX(), top};
    row.add(*source_words_, source_words_->idealWidth());
    range_text_->setBounds(row.x, top, col.getRight() - row.x, kRowH);
    Row r2{col.getX(), top + kRowH};
    r2.add(*scale_words_, std::min(col.getWidth(), scale_words_->idealWidth()));
    keys_->setBounds(col.getX(), top + 2 * kRowH + 8, col.getWidth(), 96);
  }
  // ---- Notes.
  {
    const auto col = panel(2);
    Row row{col.getX(), top};
    row.add(*length_words_, length_words_->idealWidth());
    for (juce::Component* c : std::initializer_list<juce::Component*>{length_num_, air_num_}) {
      const int w = dynamic_cast<DragNumber*>(c)->idealWidth();
      c->setBounds(col.getRight() - w, top, w, kRowH);
    }
    legato_caption_->setBounds(col.getRight() - legato_caption_->idealWidth(), top,
                               legato_caption_->idealWidth(), kRowH);
    length_draw_->setBounds(col.getX(), top + kRowH + 2, col.getWidth(), 40);
    vel_draw_->setBounds(col.getX(), length_draw_->getBottom() + 2, col.getWidth(), 60);
    Row r3{col.getX(), vel_draw_->getBottom() + 2};
    r3.add(*vel_captions_[0], vel_captions_[0]->idealWidth(), 2);
    r3.add(*vmin_num_, vmin_num_->idealWidth(), 2);
    r3.add(*vel_captions_[1], vel_captions_[1]->idealWidth(), 2);
    r3.add(*vmax_num_, vmax_num_->idealWidth(), 6);
    r3.add(*vel_captions_[2], vel_captions_[2]->idealWidth(), 2);
    r3.add(*vcurve_num_, vcurve_num_->idealWidth());
  }
  // ---- Rhythm.
  {
    const auto col = panel(3);
    Row row{col.getX(), top};
    row.add(*grid_caption_, grid_caption_->idealWidth(), 2);
    row.add(*grid_words_, grid_words_->idealWidth(), 6);
    row.add(triplets_btn_, col.getRight() - row.x);
    grid_draw_->setBounds(col.getX(), top + kRowH + 2, col.getWidth(), 74);
    Row r2{col.getX(), grid_draw_->getBottom() + 2};
    r2.add(*swing_caption_, swing_caption_->idealWidth(), 2);
    r2.add(*swing_num_, swing_num_->idealWidth(), 4);
    Row r3{col.getX(), r2.y + kRowH + 2};
    r3.add(*restart_caption_, restart_caption_->idealWidth(), 2);
    r3.add(*restart_words_, restart_words_->idealWidth(), 2);
    r3.add(*bars_caption_, bars_caption_->idealWidth());
  }
}

void BounceView::mouseDown(const juce::MouseEvent& e) {
  if (proc_.isPlaying()) {
    int nearest = -1;
    float distance = static_cast<float>(ink::kPebbleRadius) + 5.0f;
    const auto& shown = proc_.display();
    for (int i = 0; i < shown.ball_count; ++i) {
      const auto p = shown.poses[static_cast<std::size_t>(i)].pos;
      float x, y;
      worldToScreen(p.x, p.y, x, y);
      const float d = e.position.getDistanceFrom({x, y - static_cast<float>(ink::kPebbleRadius)});
      if (d < distance) {
        distance = d;
        nearest = i;
      }
    }
    selectBall(nearest);
    if (nearest >= 0 && e.mods.isPopupMenu()) {
      showBallMenu(nearest, e.getScreenPosition());
    }
    return;
  }
  drawing_line_ = false;
  line_count_->showLine(-1);
  syncFromParameters();
  drag_ = hitTestHandle(static_cast<float>(e.x), static_cast<float>(e.y));
  drag_moved_ = false;
  drag_pinned_ = false;
  pulled_line_ = -1;
  last_drag_ = {}; // B7.8
  proportions_ = {};
  loop_snapper_.reset(); // a new drag: no loop known, none held
  loop_snap_ = {};
  const int kept_path = path_ball_; // kept in view while the drawn line is edited
  drop_line_ = -1;
  if (!drag_.valid()) {
    drawing_line_ = canvasBounds().withBottom(noteNamesBand().getY()).contains(e.getPosition()) &&
                    !e.mods.isPopupMenu() && e.getNumberOfClicks() == 1;
  }
  if (drag_.ball >= 0) {
    // Selection leaves a ball on its line. Only a drag of at least 4 px frees it.
    const auto& init = edit_setup_.balls[static_cast<std::size_t>(drag_.ball)].init;
    drag_from_x_ = init.x0;
    drag_from_y_ = init.y0;
    time_snap_label_ = {};
    selectPoint(-1);
    selectBall(drag_.ball, drag_.throw_head);
    throw_grab_ = drag_.throw_head ? throwHeadUnpinned(drag_.ball) - throwHead(drag_.ball)
                                   : juce::Point<float>{};
    if (isShowing()) {
      ball_keys_->grabKeyboardFocus();
    }
    if (e.mods.isPopupMenu()) {
      const int b = drag_.ball;
      drag_ = {}; // a right-click opens the menu: it drags nothing
      showBallMenu(b, e.getScreenPosition());
    }
    return;
  }
  selectBall(-1); // B7.9
  if (drag_.valid()) {
    // B7.6: grabbed on the paper's edge: it holds its place until dragged 4 px, then moves by
    // the mouse's motion from where it really lies.
    const auto w = handlePosition(drag_);
    drag_pinned_ = onPaper(w.x, w.y).pinned();
    drag_from_x_ = w.x;
    drag_from_y_ = w.y;
  }
  // B7.4: a click on a point of the line chooses it (Delete then removes a joint); elsewhere,
  // none is chosen. B7.7: a piece's middle handle is chosen too. B7.12: not a straight piece's
  // (none is drawn): it is chosen once the drag bends it.
  if (!drag_.is_line_end && drag_.valid() && drag_.control == 1 && middleShown(drag_.segment)) {
    selectMiddle(drag_.segment);
  } else if (!drag_.is_line_end && drag_.valid() && drag_.control == 1) {
    selectPoint(-1);
  } else {
    selectPoint(pointOfHandle(drag_));
  }
  // A click on an end of a ball line chooses that line (Delete then removes it, its balls
  // with it); elsewhere, none.
  selectLine(drag_.is_line_end && !drawing_line_ && !e.mods.isPopupMenu() ? drag_.line : -1);
  if ((selected_point_ >= 0 || selected_middle_ >= 0) && isShowing()) {
    line_points_->grabKeyboardFocus();
  }
  // B7.7: the time grid as the line stands now (a drag of the centre moves the reference).
  time_snap_label_ = {};
  if (drag_.valid() && !drag_.is_line_end) {
    drag_start_ = edit_setup_;
  }
  if (drag_.lineHandle()) {
    showFlight(kept_path); // a handle of the drawn line: the path stays (a ball line's end: none)
  }
}

void BounceView::mouseDoubleClick(const juce::MouseEvent& e) {
  const auto x = static_cast<float>(e.x);
  const auto y = static_cast<float>(e.y);
  auto h = hitTestHandle(x, y); // none while playing
  // On a key of the keyboard (and no handle over it): its zone's note, by hand. Also while
  // playing: the next hits play it.
  if (!h.valid()) {
    if (const int zone = guideKeyAt(x, y); zone >= 0) {
      openZoneNote(zone, x);
      return;
    }
  }
  if (proc_.isPlaying()) {
    return;
  }
  if (h.ball >= 0) {
    // B7.9: Alt: its x and y, or its throw's vx and vy; else a single ball removed, a throw
    // stopped. A ball of the line: what to do instead.
    if (!is_single(edit_setup_, h.ball)) {
      say(h.throw_head ? "that ball is at rest already: pull its small ring to throw it"
                       : "a ball of the ball line: drag it off to place it alone");
    } else if (e.mods.isAltDown()) {
      HandleRef r;
      r.ball = h.ball;
      r.throw_v = h.throw_head;
      openValues(r);
    } else if (h.throw_head) {
      throwBall(h.ball, 0.0, 0.0);
    } else {
      removeBall(h.ball);
    }
    return;
  }
  if (h.valid() && !h.is_line_end && h.control == 1 && !middleShown(h.segment)) {
    h = {}; // B7.12: a straight piece's middle shows no handle: the line there (adds a point)
  }
  if (h.valid() && e.mods.isAltDown()) {
    openValues(refOf(h)); // B7.7: Alt (Option) + double-click: its x and y as text
    return;
  }
  if (h.valid()) {
    // On a point of the line: a joint is removed, an end says it stays. B7.12 (D59): on a
    // handle, its piece goes straight. On the ball line's ends: nothing.
    if (const int p = pointOfHandle(h); p >= 0) {
      removePoint(p);
    } else if (!h.is_line_end && h.control == 1) {
      straightenPiece(h.segment);
    }
    return;
  }
  // On the drawn line: a point there (B7.4); off it: a ball there.
  const auto r = canvasBounds().toFloat();
  double wx = 0.0, wy = 0.0;
  screenToWorld(x, y, wx, wy);
  const auto pick = nearest_on_line(edit_setup_.curve, wx, wy,
                                    r.getWidth() / (vp_.x_max - vp_.x_min),
                                    r.getHeight() / (vp_.y_max - vp_.y_min));
  if (pick.segment >= 0 && pick.distance_px <= kSplitPx) {
    addPointAt(x, y);
  } else {
    addBallAt(x, y);
  }
}

void BounceView::mouseDrag(const juce::MouseEvent& e) {
  if ((!drag_.valid() && !drawing_line_) || proc_.isPlaying()) {
    return;
  }
  DragInput in;
  in.at = e.position;
  in.down = e.mouseDownPosition;
  in.distance = e.getDistanceFromDragStart();
  in.valid = true;
  last_drag_ = in;
  dragTo(in, e.mods.isCommandDown()); // B7.8 (D58): ⌘ held: no snap
}

// B7.8: ⌘ pressed or let go while the mouse is still: the drag again from where it is.
void BounceView::modifierKeysChanged(const juce::ModifierKeys& mods) {
  if (drag_.valid() && drag_moved_ && last_drag_.valid && !proc_.isPlaying()) {
    dragTo(last_drag_, mods.isCommandDown());
  }
  if (ball_panel_->dragging()) {
    ball_panel_->dragAgain(mods.isCommandDown());
  }
}

juce::String BounceView::ballPanelStatus() const { return ball_panel_->status(); }
const FieldSnap& BounceView::fieldSnap() const { return ball_panel_->caught(); }

void BounceView::dragTo(const DragInput& in, bool free) {
  // B7.6: a pinned point is not snatched onto the paper by a click that wobbles. Since the
  // double-click fix, no handle moves for a click: a hand's press wobbles 1–3 px, and the
  // snaps could carry the point further; under 4 px JUCE still counts it a click (or the
  // double-click that removes a joint). Measured unrounded, as JUCE does.
  if (!drag_moved_ && in.at.getDistanceFrom(in.down) < kPinDragPx) {
    return;
  }
  if (drawing_line_) {
    drag_.is_line_end = true;
    drag_.line = edit_setup_.lineCount();
    drag_.line_end = 1;
    auto& a = draft_line_.p0;
    screenToWorld(in.down.x, in.down.y, a.x, a.y);
    if (!free) {
      const auto snap = apply_curve_peer_snaps(a.x, a.y, linePeers(),
                                               snapThresholdWorldX(), snapThresholdWorldY());
      a = {snap.x, snap.y};
    }
  }
  if (drag_.ball >= 0) {
    ballDragTo(in, free); // B7.9
    return;
  }
  if (!drag_moved_ && !drag_.is_line_end && drag_.control == 1 && selected_middle_ != drag_.segment) {
    drag_moved_ = true;
    selectMiddle(drag_.segment); // B7.12: a straight piece bent from its middle: its handle now
    if (isShowing()) {
      line_points_->grabKeyboardFocus();
    }
  }
  drag_moved_ = true;
  double wx = 0.0, wy = 0.0;
  screenToWorld(in.at.x, in.at.y, wx, wy);
  if (drag_pinned_) {
    // B7.6 (D56, the user: "it should move from where it is"): a pinned handle is drawn on the
    // paper's edge, not where it lies; it follows the mouse's motion from its true place, for
    // the whole drag (it does not jump to the mouse once back on the paper).
    double down_x = 0.0, down_y = 0.0;
    screenToWorld(in.down.x, in.down.y, down_x, down_y);
    wx = drag_from_x_ + (wx - down_x);
    wy = drag_from_y_ + (wy - down_y);
  }
  const auto r = canvasBounds();
  // B7.6: no further than half the paper's height past its default world.
  const auto room = drag_room(vp_);
  wx = std::clamp(wx, room.x_min, room.x_max);
  wy = std::clamp(wy, room.y_min, room.y_max);
  const double wx_before = wx;
  const double wy_before = wy;
  peer_snap_active_ = false;
  peer_snap_show_y_ = false;
  peer_snap_show_x_ = false;
  time_snap_label_ = {};
  proportions_ = {};
  snapped_last_drag_ = false;
  if (free) {
    // B7.8 (D58, the user: "yes for off"): ⌘ held, the point goes where the hand puts it.
    applyDrag(drag_, wx, wy);
    refreshPath();
    layoutZoneGrips();
    repaint(r);
    return;
  }

  // Peer snaps (C-004-T4 Bézier; C-004-T5 line ends): same Y / same X / mirror −X / center.
  std::vector<bounce::core::curve::Vec2> peers;
  if (drag_.is_line_end) {
    peers = linePeers(drag_.line);
    const auto line = draggedLine();
    peers.push_back(drag_.line_end == 0 ? line.p1 : line.p0);
  } else {
    peers = collect_bezier_peers(edit_setup_, drag_.segment, drag_.control);
  }
  const auto snap =
      apply_curve_peer_snaps(wx, wy, peers, snapThresholdWorldX(), snapThresholdWorldY());
  wx = snap.x;
  wy = snap.y;
  bool exact_x = snap.snapped_x; // B7.8: an exact snap holds this axis
  bool exact_y = snap.snapped_y;
  peer_snap_show_y_ = snap.snapped_y;
  peer_snap_show_x_ = snap.snapped_x && !snap.snapped_center; // center already has main guide
  peer_snap_guide_y_ = snap.guide_y;
  peer_snap_guide_x_ = snap.guide_x;
  // B7.4 (the user: "tight snaps around the notes zones limits for the curve dots"): a point of
  // the line (an end or a joint) dragged within 4 px of a note zone's edge lands on it exactly,
  // unless a peer snap is nearer. Not the outer edge ±W while Fit makes W follow the line.
  if (double edge = 0.0;
      pointOfHandle(drag_) >= 0 &&
      nearest_zone_edge(edit_setup_.pitch, wx_before,
                        snap_threshold_world_x(vp_.x_min, vp_.x_max,
                                               static_cast<float>(r.getWidth()), kZoneSnapPx),
                        !edit_setup_.pitch.field_fit, edge) &&
      (!snap.snapped_x || std::abs(wx_before - edge) <= std::abs(wx_before - snap.x))) {
    wx = edge;
    exact_x = true;
    peer_snap_show_x_ = true;
    peer_snap_guide_x_ = edge;
  }
  // B7.8 (D58): proportions of what lies next to the point, on the setup as the drag started.
  // On each axis the nearest wins: a proportion only where no exact snap is as near. Across
  // first, so the time grid is read at the x the point lands on (as B7.7 reads it).
  Proportions found;
  if (!drag_.is_line_end) {
    ProportionDrag pd;
    if (drag_.control == 1) {
      pd.middle = drag_.segment;
    } else {
      pd.point = pointOfHandle(drag_);
    }
    ProportionView pv;
    pv.px_per_x = static_cast<double>(r.getWidth()) / (vp_.x_max - vp_.x_min);
    pv.px_per_y = static_cast<double>(r.getHeight()) / (vp_.y_max - vp_.y_min);
    pv.catch_px = kZoneSnapPx;
    found = find_proportions(drag_start_, pd, wx_before, wy_before, pv, room);
  }
  // Where an exact snap and a proportion fall on the same place (a shape's steps lie on zone
  // edges, so ⅓ of a bowl often is one), the point keeps the exact place and both are said.
  constexpr double kSamePlace = 1e-9; // world units
  if (found.x.found() && (!exact_x || found.x.distance < std::abs(wx - wx_before))) {
    wx = found.x.value;
    exact_x = false;
    peer_snap_show_x_ = false;
    proportions_.x = found.x;
  } else if (found.x.found() && std::abs(found.x.value - wx) <= kSamePlace) {
    proportions_.x = found.x;
    proportions_.x.value = wx;
  }
  // B7.7: the time grid. A handle of the line within 4 px of a height where a ball dropped
  // from the ball line bounces n times per bounce of the centre's lands on it, unless a peer
  // snap's height is nearer. The grid is the drag's start's (time_grid()).
  if (!drag_.is_line_end) {
    time_grid(drag_start_, wx, time_grid_);
    TimeStep step;
    const double thr = snap_threshold_world_y(vp_.y_min, vp_.y_max,
                                              static_cast<float>(r.getHeight()), kZoneSnapPx);
    if (nearest_time_step(time_grid_, wy_before, thr, step) &&
        (!snap.snapped_y || std::abs(wy_before - step.y) <= std::abs(wy_before - snap.y))) {
      wy = step.y;
      exact_y = true;
      peer_snap_show_y_ = true;
      peer_snap_guide_y_ = step.y;
      // The lock and Fall as the rack has them (the parameters, not this copy's setup).
      const auto param = [&](const char* id) {
        auto* p = proc_.parameters().getParameter(id);
        return p->convertFrom0to1(p->getValue());
      };
      const double fall = fall_beats_from_index(
          static_cast<int>(std::lround(param(param_id::kFall))));
      if (param(param_id::kTempoLock) > 0.5f && fall > 0.0) {
        const double a_bar = step.n * 2.0 / fall; // the centre hits every 2F beats
        time_snap_label_ = hits_text(a_bar) + (a_bar == 1.0 ? " hit a bar" : " hits a bar");
      } else {
        time_snap_label_ = step.n == 1 ? juce::String("as the centre")
                                       : juce::String(step.n) + "x the centre";
      }
    }
  }
  if (found.y.found() && (!exact_y || found.y.distance < std::abs(wy - wy_before))) {
    wy = found.y.value;
    exact_y = false;
    peer_snap_show_y_ = false;
    time_snap_label_ = {};
    proportions_.y = found.y;
  } else if (found.y.found() && std::abs(found.y.value - wy) <= kSamePlace) {
    proportions_.y = found.y;
    proportions_.y.value = wy;
  }
  peer_snap_active_ = peer_snap_show_x_ || peer_snap_show_y_;
  snapped_last_drag_ = wx != wx_before || wy != wy_before || exact_x || exact_y ||
                       proportions_.x.found() || proportions_.y.found();
  applyDrag(drag_, wx, wy);
  refreshPath();
  layoutZoneGrips(); // B7.11: with Fit, the keyboard's ends follow the line
  repaint(r); // the handles and guides; the line's grains follow at the next frame
}

void BounceView::mouseUp(const juce::MouseEvent& e) {
  const int target = drop_line_;
  drop_line_ = -1;
  if (drawing_line_ && drag_moved_ && !proc_.isPlaying() &&
      screenLine(draft_line_).getLength() >= kMinDrawPx) {
    const auto result = add_ball_line(edit_setup_, draft_line_.p0, draft_line_.p1);
    if (result == BallEditResult::Done) {
      ballsEdited();
    } else {
      ballNotice(result);
    }
  }
  drawing_line_ = false;
  handOverSetup(); // B1.8: the last edit, at release
  if (target >= 0 && drag_.ball >= 0 && !drag_.throw_head && drag_moved_) {
    returnBall(drag_.ball, target, drop_t_);
  }
  if (pulled_line_ >= 0 && is_single(edit_setup_, drag_.ball)) {
    if (at_rest(edit_setup_.balls[static_cast<std::size_t>(drag_.ball)])) {
      // Let go back on the ball: not thrown, so the line's again, at the spot it was.
      const int rank = return_slot(edit_setup_, pulled_line_, pulled_t_);
      if (const int line = pulled_line_; returnBall(drag_.ball, line, pulled_t_)) {
        selectBall(first_ball_of_line(edit_setup_, line) + rank);
        say("at rest: still on the ball line");
      }
    } else {
      say("thrown: it is a single ball now, off the ball line; drop it on the line to give it "
          "back");
    }
  }
  pulled_line_ = -1;
  if (curve_snap_ && drag_moved_) {
    say("on the line: it rolls, and plays as it rolls into another note zone");
  }
  curve_snap_ = false;
  drop_in_slot_ = false;
  drag_ = {};
  drag_moved_ = false;
  drag_pinned_ = false;
  last_drag_ = {}; // B7.8
  proportions_ = {};
  loop_snap_ = {};
  peer_snap_active_ = false;
  peer_snap_show_y_ = false;
  peer_snap_show_x_ = false;
  time_snap_label_ = {}; // B7.7
  updateHover(e.position);
  repaint(canvasBounds());
}

void BounceView::timerCallback() {
  // The host restored a state (B1.2): show and edit the restored setup.
  if (const auto serial = proc_.setupSerial(); serial != seen_setup_serial_) {
    line_count_->showLine(-1);
    seen_setup_serial_ = serial;
    edit_setup_ = proc_.getSetup();
    drag_ = {};
    drawing_line_ = false;
    drop_line_ = -1;
    pulled_line_ = -1;
    updateHover({});
    selectBall(-1);
    selected_point_ = -1; // B7.4
    selected_middle_ = -1;
    selected_line_ = -1;
    point_values_->hide(); // B7.7: the box's handle may be gone
    zone_note_box_->hide(); // its zone may be gone
    setup_pending_ = false; // B1.8: the restored setup wins over a drag not yet handed over
    peer_snap_active_ = false;
    proportions_ = {}; // B7.8
    loop_snap_ = {};
    last_drag_ = {};
    fall_dirty_ = true;
    applyView(edit_setup_.view); // B5.7: the restored trace and size
    if (onViewRestored) {
      onViewRestored(edit_setup_.view);
    }
    repaint(canvasBounds());
  }
  if (valuesOpen() && proc_.isPlaying()) {
    closeValues(false); // B7.7: the handles are hidden while playing
  }
  if (hover_ball_ >= 0 && proc_.isPlaying()) {
    updateHover({}); // so are the balls' anchors
  }
  line_count_->sync();
  if (line_count_->isVisible() && isShowing() && !line_count_->editing()) {
    const auto mouse = getMouseXYRelative();
    if (!line_count_->getBounds().expanded(8).contains(mouse) && !isMouseOver()) {
      line_count_->showLine(-1);
    }
  }
  preset_bar_->refresh(); // B6.1: its name and edited mark
  // B5.7: the system's reduced motion, about once a second (the timer runs at 30 Hz).
  if (!calm_fixed_ && ++calm_poll_ >= 30) {
    calm_poll_ = 0;
    calm_ = system_prefers_reduced_motion();
  }
  syncFromParameters();
  if (loop_snap_.more && drag_.ball >= 0 && drag_moved_ && last_drag_.valid && !proc_.isPlaying()) {
    // The loop search left leads for later (a still hand sends no mouse move): go on with it.
    dragTo(last_drag_, juce::ModifierKeys::currentModifiers.isCommandDown());
  }
  if (ball_panel_->searching()) {
    ball_panel_->dragAgain(juce::ModifierKeys::currentModifiers.isCommandDown());
  }
  refreshPath(); // gravity, the Fall, a typed value or the notes may have changed
  // B5.2: the overlays are repainted when what they show changes (the handles come and go
  // with play; the zones follow the Pitch settings). The canvas repaints its own tiles.
  if (proc_.isPlaying() != overlay_playing_ || !(edit_setup_.pitch == overlay_pitch_)) {
    overlay_playing_ = proc_.isPlaying();
    overlay_pitch_ = edit_setup_.pitch;
    repaint(canvasBounds());
  }
  updateParts();
}

// B5.9: the parts' context (the tempo, the mapping, the fall), which parts apply now,
// then every part reads its parameters again.
void BounceView::updateParts() {
  const auto& shown = proc_.pullDisplay();
  auto& params = proc_.parameters();
  const auto value = [&](const char* id) {
    auto* p = params.getParameter(id);
    return p->convertFrom0to1(p->getValue());
  };

  ctx_.now = juce::Time::getMillisecondCounterHiRes() * 1.0e-3;
  ctx_.calm = calm_;
  ctx_.playing = proc_.isPlaying();
  reset_balls_btn_.setEnabled(!ctx_.playing);
  ctx_.bpm = shown.bpm_from_host ? shown.bpm : static_cast<double>(value(param_id::kTempo));
  ctx_.lock_active = shown.lock_active;
  ctx_.gravity = shown.lock_active ? shown.gravity : proc_.gravity();
  ctx_.pitch = sanitized(proc_.pitchMap());
  ctx_.ball_count = proc_.ballCount();
  // B7.9 (D60): Balls counts every ball; how many of them are single.
  {
    const int singles = single_count(edit_setup_);
    juce::String text = ctx_.ball_count == 1 ? "ball" : "balls";
    if (singles > 0) {
      text << ", " << singles << " single";
    }
    if (balls_caption_ != nullptr && balls_caption_->text() != text) {
      balls_caption_->setText(text);
      balls_caption_->setSize(balls_caption_->idealWidth(), balls_caption_->getHeight());
    }
  }
  if (fall_dirty_) {
    ctx_.fall = tempo_lock_reference(edit_setup_);
    fall_dirty_ = false;
  }
  notes_.length = static_cast<LengthMode>(std::clamp(
      static_cast<int>(std::lround(value(param_id::kNoteLength))), 0, kLengthModeCount - 1));
  notes_.length_ms = value(param_id::kLengthMs);
  notes_.air_percent = value(param_id::kAirPercent);
  notes_.velocity_min = static_cast<int>(std::lround(value(param_id::kVelocityMin)));
  notes_.velocity_max = static_cast<int>(std::lround(value(param_id::kVelocityMax)));
  notes_.velocity_curve = value(param_id::kVelocityCurve);
  notes_ = sanitized(notes_);

  // Which parts apply now. What does not apply keeps its value, greyed or put away.
  ball_panel_->sync();
  const bool locked = value(param_id::kTempoLock) > 0.5f;
  g_caption_->setVisible(controls_visible_ && !locked);
  gravity_num_->setVisible(controls_visible_ && !locked);
  fall_words_->setVisible(controls_visible_ && locked);
  tempo_num_->setEnabled(!shown.bpm_from_host);
  tempo_num_->setTip(shown.bpm_from_host
                         ? "The host's tempo is used: " + juce::String(shown.bpm, 1) + " BPM"
                         : "Tempo, used when the host gives none (the Standalone app)");
  const bool position = ctx_.pitch.source == PitchSource::Position;
  scale_words_->setEnabled(position);
  {
    juce::String text = "by ball";
    if (position) {
      int lo = 127;
      int hi = 0;
      for (int z = 0; z < zone_count(ctx_.pitch); ++z) {
        lo = std::min(lo, zone_pitch(ctx_.pitch, z));
        hi = std::max(hi, zone_pitch(ctx_.pitch, z));
      }
      text = juce::String(note_name(lo).c_str()) + juce::String::fromUTF8(" \xe2\x80\x93 ") +
             juce::String(note_name(hi).c_str());
    }
    range_text_->setText(text);
  }
  layoutZoneGrips();
  const auto mode = notes_.length;
  length_num_->setVisible(controls_visible_ && mode == LengthMode::Fixed);
  air_num_->setVisible(controls_visible_ && mode == LengthMode::AirTime);
  legato_caption_->setVisible(controls_visible_ && mode == LengthMode::NextHit);
  {
    const int q = static_cast<int>(std::lround(value(param_id::kQuantize)));
    const bool grid = q > 0;
    swing_num_->setEnabled(grid);
    swing_caption_->setEnabled(grid);
    triplets_btn_.setEnabled(grid_has_triplet(grid_word(q)));
    triplets_btn_.setToggleState(grid_triplet(q), juce::dontSendNotification);
  }
  play_btn_.setEnabled(!shown.host_in_charge);
  play_btn_.setPlaying(proc_.isPlaying());

  for (auto* p : parts_) {
    if (p->isVisible()) {
      p->refresh();
    }
  }
}

// Diagnostics for the editor checks and benchmark only.
juce::String BounceView::statusText() const {
  if (juce::Time::getMillisecondCounterHiRes() < notice_until_ms_) {
    return notice_;
  }
  const auto& shown = proc_.display();
  juce::StringArray why;
  if (shown.host_in_charge && !shown.host_playing) {
    why.add("host stopped: start the host to play");
  }
  if (shown.lock_on && !shown.lock_active) {
    why.add("tempo lock waiting: no line under the ball line at the centre");
  }
  // Nothing changes without a visible reason: a ball count set while running waits for
  // the next Play (or the host's next start or restart), and says so.
  if (proc_.isPlaying() && proc_.displayIsCurrent() && shown.running &&
      shown.ball_count != static_cast<int>(edit_setup_.balls.size())) {
    why.add(juce::String(static_cast<int>(edit_setup_.balls.size())) + " balls from the next " +
            (shown.host_in_charge ? "restart" : "Play"));
  }
  if (!proc_.isPlaying() && drag_.ball >= 0 && drag_moved_ && drag_.throw_head &&
      is_single(edit_setup_, drag_.ball)) {
    // B7.9: the throw as it is aimed.
    const auto& init = edit_setup_.balls[static_cast<std::size_t>(drag_.ball)].init;
    why.add(init.vx == 0.0 && init.vy == 0.0
                ? juce::String("at rest: it drops straight down")
                : "thrown at vx " + speed_text(init.vx) + ", vy " + speed_text(init.vy) +
                      " a second" +
                      (flightShown().hit
                           ? "; first hit after " + juce::String(flightShown().t, 2) + " s"
                           : juce::String("; it meets no line")) +
                      (loopLabel().isNotEmpty() ? "; " + loopLabel() : juce::String()));
    if (loop_snap_.found) {
      // The loop snap holds the throw: how to aim past it.
#if JUCE_MAC
      why.add(juce::String::fromUTF8("caught by the loop: hold \xe2\x8c\x98 to aim it freely"));
#else
      why.add("caught by the loop: hold Ctrl to aim it freely");
#endif
    }
  } else if (!proc_.isPlaying() && drag_.ball >= 0 && drag_moved_ && drop_line_ >= 0) {
    why.add(drop_in_slot_ ? "let go to put it back in its place on the ball line"
                          : "let go to leave it here on the ball line; near the ring, in its place");
#if JUCE_MAC
    why.add(juce::String::fromUTF8("hold \xe2\x8c\x98 to keep it single"));
#else
    why.add("hold Ctrl to keep it single");
#endif
  } else if (!proc_.isPlaying() && drag_.valid() && drag_moved_) {
    if (drag_.ball >= 0 && loop_snap_.found && loopLabel().isNotEmpty()) {
      why.add("caught by " + loopLabel()); // a ball's place, drawn to where its path closes
    }
    // B7.8 (D58): while a point is dragged, how to put it down without the snaps.
#if JUCE_MAC
    why.add(juce::String::fromUTF8("hold \xe2\x8c\x98 to place it freely, without snapping"));
#else
    why.add("hold Ctrl to place it freely, without snapping");
#endif
  } else if (!proc_.isPlaying()) {
    // B7.12 (D59): which kind is chosen, and what Delete does to it.
    const int n = line_point_count(edit_setup_.curve);
    const int p = selected_point_;
    const int m = selected_middle_;
    if (hover_throw_ && hover_ball_ >= 0 &&
        hover_ball_ < static_cast<int>(edit_setup_.balls.size()) &&
        at_rest(edit_setup_.balls[static_cast<std::size_t>(hover_ball_)])) {
      why.add("pull this ring to throw the ball: the arrow is its direction and its speed");
    } else if (selected_line_ >= 0 && selected_line_ < edit_setup_.lineCount()) {
      if (edit_setup_.lineCount() == 1) {
        why.add("the ball line: drag its ends; it stays, as the only one (it sets the tempo)");
      } else {
        const int n_balls = edit_setup_.ballLine(selected_line_).count;
        why.add("a ball line: drag its ends; Delete removes it" +
                (n_balls == 0 ? juce::String()
                              : " and its " + (n_balls == 1 ? juce::String("ball")
                                                            : juce::String(n_balls) + " balls")) +
                " (single balls stay)");
      }
    } else if (is_single(edit_setup_, selected_ball_)) {
      // B7.9: a single ball, or its throw.
      why.add(selected_throw_
                  ? "its throw: drag the head to aim it; Delete stops it; Alt-double-click "
                    "to type vx and vy"
                  : "a single ball: drag it; pull its small ring (or its arrow's head) to throw "
                    "it; Delete removes it; drop it on the ball line to give it back");
    } else if (is_line_ball(edit_setup_, selected_ball_)) {
      why.add("a ball of the ball line: drag it off to place it alone; pull its small ring to "
              "throw it from where it is");
    } else if (p >= 0 && p < n) {
      why.add(is_line_joint(edit_setup_.curve, p)
                  ? "a point on the line: drag it; Delete removes it, its two pieces become one"
                  : "an end of the line: drag it; the line keeps its two ends");
    } else if (m >= 0 && m < n - 1 && middleShown(m)) {
      why.add("a handle, bending its piece: drag it; Delete puts the piece straight");
    } else if (m >= 0 && m < n - 1) {
      why.add("piece " + juce::String(m + 1) +
              " is straight: drag its middle to bend it, or Enter to type its handle");
    } else {
      // B7.9: and the balls (a ball of the ball line dragged off it is single).
      why.add("Drag empty space to draw a ball line, drag the line's handles or pull a ball free. "
              "Double-click the line to edit points, empty space to add a ball; "
              "Alt-double-click for values. Click a ball line's end, then Delete, to remove it.");
    }
  }
  return why.joinIntoString(juce::String::fromUTF8(" \xc2\xb7 "));
}

juce::Rectangle<int> BounceView::noteNamesBand() const {
  // B7.2: the guide's keyboard, where the note names now are (the old names' band with the
  // guide off, the bench's A/B only).
  const auto canvas = canvasBounds();
  const int h = guide_look_ == guide::Look::Keys ? static_cast<int>(guide::kKeysBand) : kNoteNameH;
  return canvas.withTop(canvas.getBottom() - 1 - h);
}

bool BounceView::lineKey(const juce::KeyPress& k) {
  if (selected_line_ < 0 || selected_line_ >= edit_setup_.lineCount()) {
    return false;
  }
  const int code = k.getKeyCode();
  if (code == juce::KeyPress::escapeKey) {
    selectLine(-1);
    return true;
  }
  if (code == juce::KeyPress::deleteKey || code == juce::KeyPress::backspaceKey) {
    removeLine(selected_line_);
    return true;
  }
  return false;
}

bool BounceView::keyPressed(const juce::KeyPress& k) {
  // Space plays and pauses, unless the host runs the balls (then the key is the host's).
  if (k == juce::KeyPress::spaceKey && !proc_.display().host_in_charge) {
    buttonClicked(&play_btn_);
    return true;
  }
  if (lineKey(k)) {
    return true;
  }
  if (selected_ball_ >= 0 && k.getKeyCode() == juce::KeyPress::escapeKey) {
    if (ball_panel_open_) {
      closeBallPanel(); // the panel first, the ball stays chosen
    } else {
      selectBall(-1);
    }
    return true;
  }
  // B7.9: Delete removes the single ball chosen by a click (or stops its throw); Enter types
  // its values.
  if (is_single(edit_setup_, selected_ball_) && (k.getKeyCode() == juce::KeyPress::deleteKey ||
                              k.getKeyCode() == juce::KeyPress::backspaceKey)) {
    if (selected_throw_) {
      throwBall(selected_ball_, 0.0, 0.0);
    } else {
      removeBall(selected_ball_);
    }
    return true;
  }
  if (is_single(edit_setup_, selected_ball_) && k.getKeyCode() == juce::KeyPress::returnKey) {
    HandleRef h;
    h.ball = selected_ball_;
    h.throw_v = selected_throw_;
    openValues(h);
    return true;
  }
  // B7.4: Delete removes the point chosen by a click, wherever the focus is. B7.12: a chosen
  // handle's piece goes straight.
  if ((k.getKeyCode() == juce::KeyPress::deleteKey ||
       k.getKeyCode() == juce::KeyPress::backspaceKey) &&
      (selected_point_ >= 0 || selected_middle_ >= 0)) {
    if (selected_middle_ >= 0) {
      straightenPiece(selected_middle_);
    } else {
      removePoint(selected_point_);
    }
    return true;
  }
  // B7.7: Enter types the chosen handle's x and y.
  if (k.getKeyCode() == juce::KeyPress::returnKey &&
      (selected_point_ >= 0 || selected_middle_ >= 0)) {
    openValues(selected_middle_ >= 0 ? HandleRef{false, -1, selected_middle_, 1}
                                     : pointRef(selected_point_));
    return true;
  }
  return false;
}

void BounceView::buttonClicked(juce::Button* b) {
  // B1.3: Play and Pause set the Run parameter (a host sees and can record them).
  if (b == &play_btn_ || b == &reset_btn_) {
    handOverSetup(); // B1.8: a run starts from the line as last edited, not a frame before
  }
  if (b == &play_btn_) {
    if (proc_.isPlaying()) {
      proc_.pause();
    } else {
      proc_.play();
    }
    play_btn_.setPlaying(proc_.isPlaying());
  } else if (b == &reset_btn_) {
    proc_.resetPlay();
    edit_setup_ = proc_.getSetup();
    ctx_.hits.clear();
    play_btn_.setPlaying(false);
  } else if (b == &trace_btn_) {
    storeView();
  } else if (b == &shapes_btn_) {
    showShapesMenu();
  }
  repaint(canvasBounds());
}

// B5.7: the Orbit trace switch as the setup's view says.
void BounceView::applyView(const ViewPrefs& view) {
  trace_btn_.setToggleState(view.orbit_trace, juce::dontSendNotification);
}

void BounceView::storeView() {
  ViewPrefs v = proc_.viewPrefs();
  v.orbit_trace = trace_btn_.getToggleState();
  proc_.setViewPrefs(v);
}

// ---- the editor ---------------------------------------------------------------------------


BounceAudioProcessorEditor::BounceAudioProcessorEditor(BounceAudioProcessor& p)
    : AudioProcessorEditor(&p), proc_(p), view_(p, look_) {
  const double saved_scale = proc_.viewPrefs().scale; // before the limits resize us
  setOpaque(true);
  addAndMakeVisible(view_);
  setLookAndFeel(&look_); // after the view is a child: its controls take it at once
  view_.onViewRestored = [this](const ViewPrefs& v) { setScale(v.scale); };
  perf_ = PerfLog::fromEnvironment(proc_);
  if (perf_ != nullptr) {
    view_.setPerfLog(perf_.get());
    paint_start_.log = perf_.get();
    paint_start_.setPaintingIsUnclipped(true);
    paint_start_.setInterceptsMouseClicks(false, false);
    addAndMakeVisible(paint_start_);
    paint_start_.toBack();
  }
  // B5.7: resizable from 0.75 to 2 times the base size, in its proportions.
  constexpr double w = BounceView::kBaseWidth;
  constexpr double h = BounceView::kBaseHeight;
  setResizeLimits(static_cast<int>(std::lround(w * kMinViewScale)),
                  static_cast<int>(std::lround(h * kMinViewScale)),
                  static_cast<int>(std::lround(w * kMaxViewScale)),
                  static_cast<int>(std::lround(h * kMaxViewScale)));
  if (auto* c = getConstrainer()) {
    c->setFixedAspectRatio(w / h);
  }
  setResizable(true, true);
  setScale(saved_scale);
  sizing_done_ = true; // from now on a new size is the user's (or the host's): saved
}

BounceAudioProcessorEditor::~BounceAudioProcessorEditor() {
  view_.setPerfLog(nullptr);
  paint_start_.log = nullptr;
  setLookAndFeel(nullptr);
}

void BounceAudioProcessorEditor::setScale(double scale) {
  scale = std::clamp(std::isfinite(scale) ? scale : 1.0, kMinViewScale, kMaxViewScale);
  setSize(static_cast<int>(std::lround(BounceView::kBaseWidth * scale)),
          static_cast<int>(std::lround(BounceView::kBaseHeight * scale)));
}

void BounceAudioProcessorEditor::paint(juce::Graphics& g) { g.fillAll(look_.paperColour()); }

void BounceAudioProcessorEditor::paintOverChildren(juce::Graphics&) {
  if (perf_ != nullptr) {
    perf_->paintEnd();
  }
}

void BounceAudioProcessorEditor::resized() {
  // The view keeps its base size and is scaled to fit the editor (the constrainer keeps the
  // proportions; a host that sizes the window its own way gets the view fitted inside).
  const double sx = static_cast<double>(getWidth()) / BounceView::kBaseWidth;
  const double sy = static_cast<double>(getHeight()) / BounceView::kBaseHeight;
  scale_ = std::clamp(std::min(sx, sy), 0.25, 4.0);
  if (perf_ != nullptr) {
    perf_->setScale(scale_);
  }
  paint_start_.setBounds(getLocalBounds());
  view_.setBounds(0, 0, BounceView::kBaseWidth, BounceView::kBaseHeight);
  view_.setTransform(juce::AffineTransform::scale(static_cast<float>(scale_)));
  if (!sizing_done_) {
    return; // the constructor's own sizing (the limits, then the saved size)
  }
  ViewPrefs v = proc_.viewPrefs();
  const double saved = std::clamp(scale_, kMinViewScale, kMaxViewScale);
  if (!(std::abs(v.scale - saved) <= 0.0)) { // any change, bit for bit (no -Wfloat-equal)
    v.scale = saved;
    proc_.setViewPrefs(v);
  }
}

} // namespace bounce::plugin
