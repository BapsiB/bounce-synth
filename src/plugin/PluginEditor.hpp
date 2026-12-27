// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include "InkCanvas.hpp"
#include "exact_values.hpp"
#include "PluginProcessor.hpp"
#include "ink_look.hpp"
#include "ink_parts.hpp"
#include "line_edit.hpp"
#include "line_shapes.hpp"
#include "field_snap.hpp"
#include "loop_snap.hpp"
#include "note_guide.hpp"
#include "paper_room.hpp"
#include "preset_bar.hpp"
#include "perf_log.hpp"
#include "path_preview.hpp"
#include "proportion_snap.hpp"
#include "single_balls.hpp"

#include <juce_gui_basics/juce_gui_basics.h>

#include <array>
#include <functional>
#include <limits>
#include <memory>
#include <optional>
#include <vector>

namespace bounce::plugin {

// The editor's contents, laid out at one size (kBaseWidth × kBaseHeight logical px). B5.7:
// the editor (below) scales it as a whole when it is resized, so the paper's grains, the
// type and the controls keep their proportions at every size (the ink canvas draws at the
// display's density times that scale).
//
// B5.9 (D45, mock B): the header (the name, play / pause and reset, the trace switch), the
// paper full width under it, and a rack of four panels under the paper: Motion, Pitch,
// Notes, Rhythm. Every control is a part of ink_parts.hpp on
// its host parameter; no slider is left.
class BounceView : public juce::Component,
                   private juce::Timer,
                   private juce::Button::Listener {
public:
  static constexpr int kBaseWidth = 1220;
  static constexpr int kBaseHeight = 704;

  BounceView(BounceAudioProcessor&, InkLookAndFeel&);
  ~BounceView() override;

  // B5.7: a host restored a state whose view (paper, trace, size) differs: the editor
  // resizes itself to the restored scale.
  std::function<void(const ViewPrefs&)> onViewRestored;

  void paint(juce::Graphics&) override;
  // B5.2: the guides, zones and handles, over the ink canvas.
  void paintOverChildren(juce::Graphics&) override;
  void resized() override;
  void mouseMove(const juce::MouseEvent&) override;
  void mouseExit(const juce::MouseEvent&) override;
  void mouseDown(const juce::MouseEvent&) override;
  void mouseDrag(const juce::MouseEvent&) override;
  void mouseUp(const juce::MouseEvent&) override;
  // B7.8 (D58): ⌘ pressed or let go mid-drag: the drag again, without or with its snaps.
  void modifierKeysChanged(const juce::ModifierKeys&) override;
  // B7.4: on the line, a point added there; on a joint, the joint removed.
  void mouseDoubleClick(const juce::MouseEvent&) override;
  // B5.9: space plays and pauses (when Bounce, not the host, runs the balls).
  bool keyPressed(const juce::KeyPress&) override;

  // B5.2: one frame of the ink canvas (the line and the balls as they are now). Called at
  // each vertical blank of the display; public so a tool can drive it without a window.
  // `now`: seconds on a monotonic clock (B5.3: the line's grains are raked in time).
  InkCanvas::FrameStats inkFrame(double now);
  // B1.8 (D49): a drag edits the view's own copy of the setup at every event; the processor
  // gets it (a whole program staged: ≈ 6 ms with 100 balls) at most once a frame, here,
  // called at each vertical blank before inkFrame(), and at release. True when it staged.
  bool handOverSetup();
  // B6.1 (tools): preset menu and editor diagnostics.
  PresetBar& presetBar() { return *preset_bar_; }
  juce::String statusText() const;
  juce::Rectangle<int> noteNamesBand() const;
  bool setupPending() const noexcept { return setup_pending_; }
  InkCanvas& inkCanvas() noexcept { return ink_canvas_; }
  // B5.5 (bench): the Orbit trace switch, set as a click would.
  void setControlsVisible(bool visible);
  void setOrbitTrace(bool on) { trace_btn_.setToggleState(on, juce::dontSendNotification); }
  // B1.7: the cached overlay blitted only where it has ink (on; off only for the bench's A/B,
  // which paints the same pixels the slower way).
  void setOverlayClip(bool on) { overlay_clip_ = on; }
  // B5.7: reduced motion as the system asks for it (polled about once a second); a tool
  // may fix it.
  bool reducedMotion() const noexcept { return calm_; }
  void setReducedMotion(bool calm) {
    calm_ = calm;
    calm_fixed_ = true;
  }
  // B5.9: the paper's world → view coordinates (tools find the line's handles with it).
  void worldToScreen(double wx, double wy, float& sx, float& sy) const;
  // B7.6 (D56): room beyond the paper. A point of the line (or a ball line's end) that lies
  // off the paper is drawn pinned on its edge, with a mark pointing the way it lies and its
  // height (or x), and is grabbed there; a pinned point moves only once dragged 4 px, then
  // follows the hand. A drag goes no further than half the paper's height past its world
  // (drag_room()). The paper keeps its scale.
  // The world the paper shows (world units).
  PaperWorld paperWorld() const noexcept { return vp_; }
  // Where the point at world (wx, wy) is drawn and grabbed, in view coordinates.
  PinnedPoint onPaper(double wx, double wy) const;
  // B5.9 (tools): the parts' timer step, run at once (the parameters read again, every part
  // refreshed), and what the parts are showing.
  void refreshParts() { timerCallback(); }
  // B7.3 (tools): the mapping the paper's zones and note names are drawn with.
  const PitchMap& pitchShown() const { return edit_setup_.pitch; }
  // B7.2: where each note is: the keyboard along the paper's foot and its lines to the line
  // (the user's look A, note_guide.hpp). Off only for the bench's A/B. Not saved.
  void setNoteGuide(guide::Look look);
  guide::Look noteGuide() const noexcept { return guide_look_; }
  // B7.2 (tools): the guide as last drawn (canvas px).
  const guide::NoteGuide& noteGuideShown() const noexcept { return guide_; }
  // B7.2 (tools): the cached overlay's inked pixels that lie outside where it is blitted (0:
  // the area known from what is drawn covers every one of them), and its pixels that differ
  // from the same overlay drawn afresh (0: drawing only the lines' strips again left nothing
  // stale).
  int overlayInkOutside() const;
  int overlayStalePixels() const;
  // B7.11: the note zones' width. A grip on each end of the keyboard along the paper's foot
  // (side −1 left, +1 right; mirrored, so either sets W): dragged sideways, or with the
  // keyboard (the right one is on the Tab path: Left / Right, Shift for ten steps). Either
  // overrides the default fit. Snap back to the line or press Home to follow it again.
  juce::Component* zoneGrip(int side) const;
  // Sets W from the view's x of the dragged grip (snapped to the line's reach and the paper's
  // edge within 6 px) or by `steps` of 0.1 world units (keys). Tools call them as the grips do.
  void dragZoneEdge(float view_x);
  void nudgeZoneWidth(int steps);
  void setZoneWidth(double width, bool fit);
  // The grips' place: on the keyboard's ends, ±W (clamped to the paper).
  void layoutZoneGrips();
  // B7.4: adding and removing the line's points (line_edit.hpp numbers them: 0 the left end,
  // n the right end, the joints between). A double-click on the line splits the piece there
  // (within 8 px of it); a double-click on a joint, or Delete with it chosen, removes it. A
  // click on a point chooses it. On the keyboard: "The line's points" on the Tab path (after
  // the trace switch): Left / Right choose a point, Delete (Backspace) removes it, + (Insert)
  // splits the piece after it at its middle. Only while stopped (the handles are hidden while
  // playing); what cannot be done says why in the diagnostic text. Each edit is handed to the
  // processor at once. Tools call these as the mouse and the keys do; true when the line changed.
  // B7.5: the starting shapes (line_shapes.hpp), from the header's Shapes menu (left of
  // play; Enter or space opens it). Only while stopped. The shape replaces the line, fitted
  // around the balls; Steps in time also sets the ball line and the ball count. Handed to the
  // processor at once; the diagnostic text says what was made. Tools call applyShape as the menu
  // does; true when the line changed.
  void showShapesMenu();
  bool applyShape(LineShape shape, int steps);
  juce::Component& shapesButton() { return shapes_btn_; }
  bool addPointAt(float view_x, float view_y);
  bool addPointAfter(int point);
  bool removePoint(int point);
  // B7.12 (D59): two kinds of rings, drawn apart: the line's points (it passes through them),
  // round, and the pieces' handles (they bend a piece), diamonds. A handle deleted (double-click, Delete, the
  // keyboard on "The line's points") puts its piece straight: the handle to the chord's middle
  // (line_edit.hpp), every other control bit for bit. A straight piece shows no handle; a drag
  // from its middle bends it again, and a double-click there adds a point (B7.4). Tools call
  // these as the mouse and keys do; true when the line changed.
  bool straightenPiece(int piece);
  // Whether piece `piece`'s handle is drawn (and so can be clicked, chosen, deleted): not on a
  // straight piece, unless it is being dragged.
  bool middleShown(int piece) const;
  int selectedPoint() const noexcept { return selected_point_; }
  void selectPoint(int point);
  juce::Component* linePoints() const;
  // B7.7: exact values. Alt (Option) + double-click on any handle (an end, a joint, a piece's
  // middle handle, the ball line's ends), or Enter on the chosen one, opens a small box over
  // the paper with its x and y as text (exact_values.hpp: shown exactly when 4 decimals do
  // it). Tab moves between the two; Enter puts the handle there exactly (only the fields
  // edited are read: an untouched rounded value is kept as it was), Escape leaves it; a click
  // elsewhere applies too. Not a number: the box stays and the diagnostic text says so. Past the
  // drag's room: on its edge, and said. Only while stopped; handed over at once. A plain
  // double-click keeps B7.4's meaning (the user: "Alt+double-click").
  // On "The line's points", Shift + Left / Right walk every handle of the line, the pieces'
  // middle handles between the points (plain Left / Right: the points, as B7.4).
  // Tools call these as the mouse and keys do.
  bool openValues(HandleRef h);
  bool valuesOpen() const;
  juce::TextEditor* valuesField(int axis) const; // 0: x, 1: y
  // Closes the box; with `apply`, puts the handle at what the fields say. True when it
  // closed: a field that is not a number keeps it open (Enter), unless the focus left it
  // (`left`: a click elsewhere), which closes it with nothing changed.
  bool closeValues(bool apply, bool left = false);
  // A note zone's note set by hand (the user: "double click on a note (D3...) and set that
  // note manually"). A double-click on a key of the keyboard along the paper's foot opens a
  // small box over it with the zone's note: a name ("D3", "f#4", "Bb2") or a MIDI number.
  // Enter sets it (on both sides of the centre: the zone is mirrored), Escape leaves it, a
  // click elsewhere applies. An empty box, or the scale's own note, gives the zone back to
  // the scale. A name set by hand is drawn in italics and underlined, and always shown. Also
  // while playing: the next hits play it. Tools call these as the mouse does.
  // The zone of the guide's key at (view_x, view_y), else −1 (no keyboard: Classic).
  int guideKeyAt(float view_x, float view_y);
  // Opens the box for zone `zone`, over its key nearest `view_x` (NaN: the right-hand one).
  bool openZoneNote(int zone, float view_x = std::numeric_limits<float>::quiet_NaN());
  bool zoneNoteOpen() const;
  juce::TextEditor* zoneNoteField() const;
  // Closes the box; with `apply`, the zone plays what it says. Not a note: the box stays open
  // (Enter) and the diagnostic text says so, unless the focus left it (`left`).
  bool closeZoneNote(bool apply, bool left = false);
  int selectedMiddle() const noexcept { return selected_middle_; }
  void selectMiddle(int piece);
  // B7.7: the time grid. A dragged point of the line (an end, a joint, a middle handle)
  // within 4 px of a height where a ball dropped from the ball line bounces n times (n = 1 …
  // 8) per bounce of the centre's ball lands on it exactly (time_grid(), on the setup as the
  // drag started), unless a peer snap is nearer; the guide line shows it and the paper says
  // what it gives ("3 hits a bar" with Tempo, "3x the centre" in Free).
  const juce::String& timeSnapLabel() const noexcept { return time_snap_label_; }
  // B7.8 (D58): proportion helpers. A dragged point of the line lands on a few simple
  // proportions of what lies next to it (proportion_snap.hpp: a joint's two pieces 1 : 1,
  // 1 : 2, 2 : 1 wide or tall; a piece as wide or as tall as the one before or after; the
  // middle of a note zone; a middle handle centred on its piece) within 4 px, unless an exact
  // snap is nearer; one per axis. The paper draws the lengths compared (a light dimension
  // line, each length's share written on it) and says it in words beside the point.
  // Holding ⌘ (Cmd) while dragging turns every snap off: peers, zone edges, the time grid
  // and these.
  const Proportions& proportions() const noexcept { return proportions_; }
  // The words beside the dragged point now: the proportions', then the time grid's.
  juce::StringArray snapLabels() const;
  // B7.9: single balls and throws (single_balls.hpp; D60 Balls is every ball, D61 a ball
  // dragged off the ball line is single, D62 a throw is an arrow with a head, D63 the keyboard
  // and values as the line's points). Only while stopped. A ball of the ball line dragged 4 px
  // leaves it (the line's others stay where they are) and follows the hand; a single ball
  // dragged moves (snapping to the other balls' and the ball line's heights, the mirror and
  // the centre, as the line's points do; ⌘ none). Within 8 px of a ball line it sits on the
  // line, anywhere along it, and snaps into its arranged slot within 8 px of it (a ring marks
  // the slot); let go there, it is the line's again, at that spot.
  // Each ball shows its throw: an arrow from its centre, the head a handle. At rest (a ball of
  // the ball line always is) a small ring on a stem above it, its anchor (below it where the
  // paper ends), is pulled to draw the arrow out. The head dragged aims the throw (its tip:
  // where the ball would be kThrowArrowSeconds later without gravity; back onto the ball: at
  // rest), the first flight drawn dotted down to its first hit. A ball of the ball line thrown
  // so is single from then on, where it was (the line's others stay); let go back on the ball,
  // it is the line's as before. Balls too close for their anchors to be told apart show only
  // the anchor of the ball under the mouse, or chosen (throwAnchorShown()).
  // Double-click a single ball: removed (Balls one fewer);
  // its head: at rest. Alt-double-click (or Enter): x and y, or the throw's vx and vy. On the
  // keyboard: "The balls" on the Tab path (after the line's points): Left / Right choose a
  // ball, Shift the throw too; Enter types; Delete removes a single ball or stops the throw;
  // + takes the line's last ball off. Tools call these as the mouse and keys do; true when
  // the setup changed.
  bool takeBallOff(int ball, double wx, double wy);
  // Back on ball line `line` at spot `t` (0 … 1; negative: its arranged slot, where the
  // line's others leave it).
  bool returnBall(int ball, int line = 0, double t = -1.0);
  bool removeBall(int ball);
  // A double-click on the paper, off the line, its handles and the balls: a ball added there
  // (Balls one more). Within 8 px of a ball line, the line's, at that spot (in its arranged
  // slot near it, as a ball dropped there); elsewhere a single ball at rest. View coordinates.
  bool addBallAt(float view_x, float view_y);
  bool throwBall(int ball, double vx, double vy);
  // A ball line chosen by a click on one of its ends (both ends then drawn chosen); Delete
  // (Backspace) removes it with every ball on it (remove_ball_line(): the single balls stay;
  // the only line stays). Escape, or a click elsewhere, chooses none. −1: none.
  int selectedLine() const noexcept { return selected_line_; }
  void selectLine(int line);
  bool removeLine(int line);
  // Escape or Delete for the chosen ball line (whichever control has the focus); false when
  // no line is chosen or the key is another.
  bool lineKey(const juce::KeyPress& k);
  // A ball's menu (right-click on it, or Shift+F10 on the keyboard): Set… opens its panel
  // (every value of the ball: gravity, place, throw, time shift, velocity); a single ball's
  // also At rest, Back on the ball line (the nearest, in its arranged slot) and Remove. A click
  // only chooses the ball: the panel opens from Set… alone, and closes when another ball is
  // chosen, at Close or at Escape.
  juce::PopupMenu ballMenu(int ball) const;
  // What choosing item `id` of ballMenu(ball) does; true when it did something.
  bool chooseFromBallMenu(int ball, int id);
  void showBallMenu(int ball, juce::Point<int> screen_at);
  void openBallPanel(int ball);
  void closeBallPanel();
  bool ballPanelOpen() const noexcept { return ball_panel_open_; }
  int selectedBall() const noexcept { return selected_ball_; }
  bool selectedThrow() const noexcept { return selected_throw_; }
  void selectBall(int ball, bool throw_head = false);
  juce::Component* ballKeys() const;
  // Where ball `ball` is drawn (its circle's centre) and where its throw's head is (view
  // coordinates).
  juce::Point<float> ballCentre(int ball) const;
  // A throw reaching past the paper has its head on the paper's edge, where the arrow crosses
  // it, so it can be seen and grabbed; grabbed there, it moves from where it really lies.
  juce::Point<float> throwHead(int ball) const;
  // Whether that head (at rest: the anchor) is drawn and can be grabbed.
  bool throwAnchorShown(int ball) const;
  // The ball under the mouse, or whose head is (−1: none; `hoverThrow`: on its head).
  int hoverBall() const noexcept { return hover_ball_; }
  bool hoverThrow() const noexcept { return hover_throw_; }
  // The path ahead (path_preview.hpp), drawn while stopped: the chosen ball's next 10 hits,
  // dotted and fading, each hit marked and named by its note. It follows a drag of the ball
  // or of its throw, stays when the ball is let go, and stays while the drawn line is edited,
  // so a line can be shaped under a ball's path; it goes at Play, or when another thing than
  // the line is chosen: an end of a ball line dragged shows no path. A hit the ball leaves
  // square on the line shows a right-angle sign; where the path nearly rejoins itself the gap
  // is drawn in the accent; a path that closes is drawn as one solid line, and the paper says
  // how long the loop is. Nothing is snapped.
  const std::optional<PathPreview>& pathShown() const noexcept { return path_; }
  int pathBall() const noexcept { return path_ball_; }
  // What the paper says of a closed path ("a loop of 2 hits, every 8 beats"); empty when
  // the path shown is open, or none is.
  juce::String loopLabel() const;
  // The loop snap of the ball drag under way (loop_snap.hpp): found when the throw or the
  // place under the hand was drawn to a value that closes the ball's path.
  const LoopSnap& loopSnap() const noexcept { return loop_snap_; }
  // What the ball panel says beside the ball's name, and what the field being dragged caught
  // (field_snap.hpp).
  juce::String ballPanelStatus() const;
  const FieldSnap& fieldSnap() const;
  // The first flight of the path shown (`hit` false when none is shown, or it meets no line).
  FirstFlight flightShown() const;
  int flightBall() const noexcept { return path_ball_; }
  // Tools: this ball's path shown, as when it is chosen.
  void showFlight(int ball);
  // The gravity the balls will fall with when played (the Tempo lock's, when it is on).
  double playGravity() const;
  // B1.7: time each vblank frame into this log (nullptr: not timed).
  void setPerfLog(PerfLog* log) noexcept { perf_ = log; }
  const PartContext& partContext() const noexcept { return ctx_; }

private:
  void timerCallback() override;
  // B1.3: edit_setup_ takes Gravity and Balls as the parameters hold them now.
  void syncFromParameters();
  void buttonClicked(juce::Button*) override;
  // B5.7: paper and trace as `view` says, the switches to match (no notification).
  void applyView(const ViewPrefs& view);
  // B5.7: the switches' state into the processor (saved with the host's state).
  void storeView();
  // B5.7: the header, as the site's: the instrument's name, the house's, the beta mark.
  void paintHeader(juce::Graphics& g) const;
  // B5.9: the rack's panels: their titles over a hairline, the rules between them.
  void paintRack(juce::Graphics& g) const;
  // B5.9: what the parts show besides their parameters, and which apply now.
  void updateParts();

  // The ball line's ends, the line's controls, and (B7.9) a ball or a single ball's throw.
  struct HandleId {
    int line = 0;
    bool is_line_end = false;
    int line_end = -1; // 0 = P0, 1 = P1
    int segment = -1;
    int control = -1;
    int ball = -1;           // B7.9: a ball (the line's or single)
    bool throw_head = false; // B7.9: the single ball's throw (its arrow's head)
    bool valid() const {
      if (ball >= 0) {
        return true;
      }
      return is_line_end ? (line_end == 0 || line_end == 1)
                         : (segment >= 0 && control >= 0);
    }
    bool lineHandle() const { return valid() && ball < 0 && !is_line_end; }
  };

  void paintPitchZones(juce::Graphics& g) const; // B2.2
  // B7.2: the guide built again when the mapping, the line, the look or the size changed.
  void ensureGuide();
  // B7.2: the guide's keyboard (in the cached overlay), its lines and what hits light (live).
  void paintGuideKeys(juce::Graphics& g) const;
  // `still`: the lines as they stand; `lit`: what the hits light now (never into the cache).
  void paintGuideLines(juce::Graphics& g, bool still, bool lit) const;
  // B7.2: what zone z's lit keys and lines cover, in this view's coordinates.
  juce::Rectangle<int> guideZoneArea(int z) const;
  // B7.2: how lit zone z's key is now (0 … 1).
  float keyLit(int z) const;
  // B5.2: the paper's ink at `alpha` (0 … 1), for what is drawn over the canvas.
  juce::Colour overlayInk(float alpha) const;
  // B5.2: the zones and the centre guide (cached in static_overlay_).
  void paintStaticOverlay(juce::Graphics& g) const;
  // B7.2: where the cached overlay has ink, from what paintStaticOverlay() draws.
  juce::RectangleList<int> staticOverlayInk() const;
  void screenToWorld(float sx, float sy, double& wx, double& wy) const;
  HandleId hitTestHandle(float mx, float my) const;
  // B7.4: the line's point a handle stands on (−1: a middle control or the ball line's end).
  bounce::core::curve::Vec2 handlePosition(HandleId h) const;
  int pointOfHandle(HandleId h) const;
  // B7.4: after a point was added or removed: the line normalised, handed over, redrawn.
  void lineEdited();
  void lineNotice(LineEditResult why);
  // What the diagnostic text says for `ms` (an edit's reason or result).
  void say(const juce::String& text, double ms = 4000.0);
  HandleRef refOf(HandleId h) const;
  // B7.7: the line's point p (line_edit.hpp's numbering) as a handle.
  HandleRef pointRef(int p) const;
  void applyDrag(HandleId id, double wx, double wy);
  // B7.9: after a ball's edit: handed over, redrawn; the edit's result said.
  void ballsEdited();
  void ballNotice(BallEditResult why);
  void paintBalls(juce::Graphics& g) const;
  juce::Line<float> screenLine(const BallLine& line) const;
  juce::Rectangle<int> lineCountBounds(int line) const;
  std::vector<bounce::core::curve::Vec2> linePeers(int skip = -1) const;
  BallLine draggedLine() const;
  void resetBalls();
  // Where a point at world (wx, wy) is drawn as a ball's centre (the pebble rests on it).
  juce::Point<float> pebbleCentre(double wx, double wy) const;
  juce::Rectangle<int> canvasBounds() const;
  // Fixed x=0 center (decision 26) + 6-px snap thresholds.
  double curveCenterX() const;
  double snapThresholdWorldX() const;
  double snapThresholdWorldY() const;
  double maybeSnapX(double wx) const;
  ParamLink& link(const char* id);
  // A part made, kept and shown (its refresh() runs at the timer).
  template <typename T>
  T& keep(std::unique_ptr<T> part);
  Caption& caption(const juce::String& text, float height = part_type::kBody, float alpha = 0.6f);

  BounceAudioProcessor& proc_;
  InkLookAndFeel& look_; // B5.7: the editor's; its colours follow the paper
  bool calm_ = false;       // B5.7: reduced motion
  bool calm_fixed_ = false; // set by a tool: not polled
  int calm_poll_ = 0;
  // B5.2: the paper (behind every other child; clicks go through to the editor).
  InkCanvas ink_canvas_;
  std::array<ink::BallSpot, kMaxLiveBalls> spots_{};
  // While playing: the chosen ball's ring, round the ball as the last frame inked it (its
  // centre, in this view's px; none: not shown). placeRing() moves it and repaints both places.
  std::optional<juce::Point<float>> ring_;
  void placeRing(int balls);
  // B5.4: the hits pulled from the processor this frame, and those drawn.
  std::array<HitMark, kHitRing> hit_marks_{};
  std::array<ink::Strike, kHitRing> strikes_{};
  // What the overlays were last drawn for: they are repainted when it changes.
  bool overlay_playing_ = false;
  PitchMap overlay_pitch_{};
  // What static_overlay_ was drawn for; drawn again when any of it changes.
  struct StaticOverlayKey {
    PitchMap pitch{};
    ink::Paper paper = ink::Paper::White;
    int width = 0;
    int height = 0;
    double density = 0.0;
    guide::Look guide = guide::Look::Off; // B7.2: the keys
    bool operator==(const StaticOverlayKey&) const = default;
  };
  StaticOverlayKey static_overlay_key_{};
  juce::Image static_overlay_;
  // B1.9: the header's words and the rack's titles, drawn once (ink_parts.hpp, ImageCache).
  mutable ImageCache header_cache_;
  mutable std::array<ImageCache, 4> title_cache_;
  // B1.7: where static_overlay_ has ink, in this view's coordinates (B7.2: known from what
  // is drawn, staticOverlayInk(); B1.7 scanned its 64 px tiles). Only there is it blitted:
  // the rest is transparent, and blending it over the whole dirty box cost more than the
  // canvas image itself.
  juce::RectangleList<int> static_overlay_ink_;
  LiveSetup edit_setup_;
  std::uint64_t seen_setup_serial_ = 0; // processor's setupSerial() edit_setup_ came from
  bool fall_dirty_ = true;              // B5.9: the reference fall is measured again
  static constexpr PaperWorld vp_ = kDefaultPaperWorld;
  HandleId drag_{};
  bool drag_pinned_ = false; // B7.6: the handle grabbed was pinned on the edge
  bool drag_moved_ = false;  // B7.6: it has left its place (past 4 px, if pinned)
  // B7.6 (D56, the user: "it should move from where it is"): where a pinned handle really lay
  // when grabbed; the drag moves it by the mouse's motion from there, not to the mouse.
  double drag_from_x_ = 0.0, drag_from_y_ = 0.0;
  int selected_point_ = -1; // B7.4: the line's chosen point (−1: none)
  class LinePoints;
  LinePoints* line_points_ = nullptr;
  int selected_middle_ = -1; // B7.7: a piece's middle handle chosen (−1: none)
  int selected_ball_ = -1;     // line ball or single ball (−1: none)
  bool selected_throw_ = false; // B7.9: its throw (the arrow's head) rather than its place
  int selected_line_ = -1;      // a ball line chosen by a click on an end (−1: none)
  int hover_ball_ = -1;         // the ball under the mouse, stopped (−1: none)
  bool hover_throw_ = false;    // the mouse is on its throw's head, or its anchor
  // The ball and head under the mouse at `at` (none: the mouse is gone, or it plays).
  void updateHover(std::optional<juce::Point<float>> at);
  // A ball of the ball line being thrown by its anchor: the line and the spot it came off, to
  // go back to if it is let go at rest (−1: none).
  int pulled_line_ = -1;
  double pulled_t_ = 0.0;
  // The throw's head where it really lies, on the paper or off it; and how far that was from
  // the head drawn, when it was grabbed (none: it was on the paper).
  juce::Point<float> throwHeadUnpinned(int ball) const;
  juce::Point<float> throw_grab_{};
  class BallKeys;
  BallKeys* ball_keys_ = nullptr;
  class BallPanel;
  BallPanel* ball_panel_ = nullptr;
  bool ball_panel_open_ = false; // opened by the ball's menu (Set…), not by a click
  // The path ahead: the ball whose path is kept in view (−1: none), the path drawn now and the
  // numbers it was worked out from (so it is only solved again when one changed).
  int path_ball_ = -1;
  std::optional<PathPreview> path_;
  std::vector<double> path_key_;
  PitchMap path_pitch_{};
  // Solves the path again when the ball to show, the line, gravity or the notes changed.
  void refreshPath();
  // The loop snap: what the drag under way has found (kept from one mouse move to the next),
  // and what the last move was given.
  LoopSnapper loop_snapper_;
  LoopSnap loop_snap_{};
  // The dragged ball's throw (or place) drawn to a loop: `a`, `b` as the exact snaps left
  // them, `hold_a`, `hold_b` whether one holds that value. Writes the snapped values.
  void snapToLoop(int ball, bool throw_head, bool hold_a, bool hold_b, double& a, double& b);
  void paintPath(juce::Graphics& g) const;
  // Beats in a physics second, as the rack has the Tempo lock and the tempo now.
  double beatsPerPhysicsSecond() const;
  int drop_line_ = -1;
  // The dragged single ball near the drawn line: put on it, where it rolls (curve_roll.hpp).
  bool curve_snap_ = false;
  // A ball dragged onto ball line drop_line_: the spot it goes back to, and its arranged slot's
  // spot (drawn; `drop_in_slot_`: snapped onto it).
  double drop_t_ = 0.5;
  double drop_slot_t_ = 0.5;
  bool drop_in_slot_ = false;
  bool drawing_line_ = false; // preview only, committed on release
  BallLine draft_line_{};
  class PointValues;
  PointValues* point_values_ = nullptr; // B7.7
  class ZoneNoteBox;
  ZoneNoteBox* zone_note_box_ = nullptr; // a zone's note set by hand
  // B7.7: the setup as the drag started (its time grid), the grid at the point, what it gives.
  LiveSetup drag_start_;
  std::vector<TimeStep> time_grid_;
  juce::String time_snap_label_;
  // B7.8: the proportions landed on (none: not found), and the drag as the mouse last gave
  // it, so that ⌘ pressed or let go without moving runs it again.
  Proportions proportions_{};
  struct DragInput {
    juce::Point<float> at;
    juce::Point<float> down;
    int distance = 0; // px from the press
    bool valid = false;
  };
  DragInput last_drag_{};
  void dragTo(const DragInput& in, bool free);
  // B7.9: a ball's drag (taken off the line, moved, thrown).
  void ballDragTo(const DragInput& in, bool free);
  // B7.8: the screen points whose places a proportion compares (its ticks' anchors).
  std::vector<juce::Point<float>> proportionAnchors(const ProportionSnap& s) const;
  // A single ball's place is being dragged (not its throw).
  bool ballPlaceDragged() const;
  // The dragged ball's panel lies left of it (−1), right (+1), or is not shown (0).
  int ballPanelSide() const;
  // Where the proportions are drawn from: the dragged ball, or the dragged handle of the line.
  bounce::core::curve::Vec2 proportionPoint() const;
  void paintProportion(juce::Graphics& g, const ProportionSnap& s) const;
  bool setup_pending_ = false; // B1.8: edit_setup_ changed by a drag, not yet handed over
  bool snapped_last_drag_ = false;
  // Optional light feedback while a curve peer snap is active (C-004-T4).
  bool peer_snap_active_ = false;
  bool peer_snap_show_y_ = false;
  bool peer_snap_show_x_ = false;
  double peer_snap_guide_y_ = 0.0;
  double peer_snap_guide_x_ = 0.0;
  // B7.2: the note guide, what it was built for, its lines ready to fill, and when each
  // zone's key was last struck (the editor's frame clock).
  guide::Look guide_look_ = guide::Look::Keys;
  guide::NoteGuide guide_;
  struct GuideKey {
    PitchMap pitch{};
    std::vector<bounce::core::curve::CompiledBezierSegment> line;
    guide::Look look = guide::Look::Off;
    int width = 0;
    int height = 0;
    bool valid = false;
  };
  GuideKey guide_key_;
  std::uint64_t guide_serial_ = 0; // counts the guide's builds
  // B7.2: the guide's still lines are in static_overlay_ for the guide build numbered here (0:
  // none, while a handle is dragged: they move with it, drawn at each paint). When that
  // changes, only where the old lines were and the new ones go is cleared and drawn again
  // (a second image for them cost more at every paint than it saved, L-77).
  std::uint64_t overlay_lines_serial_ = 0;
  juce::RectangleList<int> overlay_lines_ink_; // where they are, in this view's coordinates
  juce::RectangleList<int> guideLinesInk() const;
  void redrawOverlayLines(std::uint64_t serial, double k);
  std::array<juce::RectangleList<float>, 2> guide_rules_; // Keys: plain lines, octave lines
  static constexpr int kMaxStruckZones = 64; // more zones than the widest Range has keys
  std::array<double, kMaxStruckZones> key_struck_{};
  double guide_now_ = 0.0;
  bool overlay_clip_ = true; // B1.7
  // B5.9: what the parts show (hits, tempo, the mapping) and their parameters.
  PartContext ctx_;
  NoteShape notes_{};
  std::vector<std::unique_ptr<ParamLink>> links_;
  std::vector<std::unique_ptr<juce::Component>> owned_;
  std::vector<InkPart*> parts_;

  // The header: play / pause, reset; the trace switch (B5.5, saved with the setup's view).
  GlyphButton play_btn_;
  GlyphButton reset_btn_;
  InkToggle soft_btn_{"Soft ink"};
  struct ControlsTab : juce::Button {
    explicit ControlsTab(InkLookAndFeel& style) : juce::Button("Controls"), look(style) {}
    InkLookAndFeel& look;
    void paintButton(juce::Graphics&, bool, bool) override;
  } controls_btn_{look_};
  int rack_offset_ = 0, slide_from_ = 0;
  double slide_start_ = 0;
  bool rack_open_ = true;
  void slideControls(double now);
  void showRackParts(bool visible);
  bool controls_visible_ = true;
  GlyphButton trace_btn_;
  GlyphButton shapes_btn_; // B7.5: left of play
  // B6.1: the preset menu, between reset and the trace switch; what it says on loading or
  // saving shows in the diagnostic text for a few seconds.
  std::unique_ptr<PresetBar> preset_bar_;
  juce::String notice_;
  double notice_until_ms_ = 0.0;
  // Motion.
  class LineCount;
  juce::AudioParameterInt local_count_{{"lineCount", 1}, "Line balls", 0, kMaxLiveBalls, 1};
  ParamLink count_link_;
  std::unique_ptr<LineCount> line_count_;
  juce::TextButton reset_balls_btn_{"Reset balls"};
  DragNumber* balls_num_ = nullptr;
  Caption* balls_caption_ = nullptr;
  BallRings* rings_ = nullptr;
  WordChoice* time_words_ = nullptr; // Free / Tempo (the Tempo lock)
  Caption* g_caption_ = nullptr;
  DragNumber* gravity_num_ = nullptr;
  WordChoice* fall_words_ = nullptr;
  DragNumber* tempo_num_ = nullptr;
  Caption* bpm_caption_ = nullptr;
  FallDrawing* fall_draw_ = nullptr;
  // Pitch.
  WordChoice* source_words_ = nullptr;
  Caption* range_text_ = nullptr;
  WordChoice* scale_words_ = nullptr;
  KeysDrawing* keys_ = nullptr;
  class ZoneGrip;
  std::array<ZoneGrip*, 2> grips_{};
  // Notes.
  WordChoice* length_words_ = nullptr;
  DragNumber* length_num_ = nullptr;
  DragNumber* air_num_ = nullptr;
  Caption* legato_caption_ = nullptr;
  LengthDrawing* length_draw_ = nullptr;
  VelocityDrawing* vel_draw_ = nullptr;
  std::array<Caption*, 3> vel_captions_{};
  DragNumber* vmin_num_ = nullptr;
  DragNumber* vmax_num_ = nullptr;
  DragNumber* vcurve_num_ = nullptr;
  // Rhythm.
  Caption* grid_caption_ = nullptr;
  WordChoice* grid_words_ = nullptr;
  InkToggle triplets_btn_{"triplets"};
  GridDrawing* grid_draw_ = nullptr;
  Caption* swing_caption_ = nullptr;
  DragNumber* swing_num_ = nullptr;
  // Bar restarts are available only in a host.
  Caption* restart_caption_ = nullptr;
  WordChoice* restart_words_ = nullptr;
  Caption* bars_caption_ = nullptr;
  // B5.2: last, so it stops calling inkFrame() before anything else goes.
  juce::VBlankAttachment vblank_;
  PerfLog* perf_ = nullptr; // B1.7: the editor's, when BOUNCE_PERF_LOG is set

  JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(BounceView)
};

// The plugin's editor: the view, scaled to the editor's size (B5.7: resizable from 0.75 to
// 2 times the base size, at the base size's proportions; the size is saved with the setup's
// view), in the ink LookAndFeel, with the tooltips.
class BounceAudioProcessorEditor : public juce::AudioProcessorEditor {
public:
  explicit BounceAudioProcessorEditor(BounceAudioProcessor&);
  ~BounceAudioProcessorEditor() override;

  void paint(juce::Graphics&) override;
  void paintOverChildren(juce::Graphics&) override;
  void resized() override;
  // B5.9: keys no control took (space plays and pauses) go to the view.
  bool keyPressed(const juce::KeyPress& k) override { return view_.keyPressed(k); }

  BounceView& view() noexcept { return view_; }
  InkLookAndFeel& look() noexcept { return look_; }
  // The view's scale now (1: the base size).
  double viewScale() const noexcept { return scale_; }

  // For tools (ink bench): the view's own.
  InkCanvas::FrameStats inkFrame(double now) { return view_.inkFrame(now); }
  InkCanvas& inkCanvas() noexcept { return view_.inkCanvas(); }
  void setOrbitTrace(bool on) { view_.setOrbitTrace(on); }
  void setOverlayClip(bool on) { view_.setOverlayClip(on); }

private:
  void setScale(double scale);

  BounceAudioProcessor& proc_;
  InkLookAndFeel look_; // before the view: it outlives every control that uses it
  BounceView view_;
  juce::TooltipWindow tooltips_{this, 700};
  double scale_ = 1.0;
  bool sizing_done_ = false;
  std::unique_ptr<PerfLog> perf_; // B1.7: only when BOUNCE_PERF_LOG is set
  // B1.7: the editor's first child, painted unclipped before anything else on every paint
  // (the opaque view would make JUCE skip the editor's own paint): starts the paint's timing.
  struct PaintStart final : juce::Component {
    PerfLog* log = nullptr;
    void paint(juce::Graphics&) override {
      if (log != nullptr) {
        log->paintBegin();
      }
    }
  };
  PaintStart paint_start_;

  JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(BounceAudioProcessorEditor)
};

} // namespace bounce::plugin
