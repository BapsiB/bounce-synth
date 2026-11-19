// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// B6.1: the preset menu in the header (mock A, chosen by the user): the preset's
// name between ‹ and ›, "· edited" beside it once the setup no longer plays as the preset
// did. Click the name (or Enter / space on it) for the list: the factory presets, the user's,
// then Save, Save as…, Open a file…, Show the folder. ‹ › (or the left / right arrow keys on
// the name) step through the list without opening it. Save as… turns the name into a text
// field in place: Enter saves, Esc leaves it. Message thread only.

#include "PluginProcessor.hpp"
#include "ink_look.hpp"
#include "presets.hpp"

#include <juce_gui_basics/juce_gui_basics.h>

#include <functional>
#include <memory>
#include <vector>

namespace bounce::plugin {

// Where the user's presets live: ~/Library/Audio/Presets/Cuicui Instruments/Bounce on macOS
// (the user's choice), the application data folder elsewhere. BOUNCE_PRESET_DIR in the
// environment overrides it (tools and tests).
juce::File user_preset_folder();

class PresetBar final : public juce::Component {
public:
  PresetBar(BounceAudioProcessor& proc, const InkLookAndFeel& look);
  ~PresetBar() override;

  // Called by the view's timer: the name and the edited mark follow the processor (a host's
  // restore, an edit). Checks "edited" at most every 250 ms.
  void refresh();
  // What a load or a save says (shown on the paper by the view, in its status line).
  std::function<void(const juce::String&)> onNotice;
  // Called before a save reads the processor's setup (the view hands over a drag's edit).
  std::function<void()> onBeforeSave;

  // The menu's actions, public for tools (bounce-editor-check).
  void step(int delta);                 // ‹ (−1) or › (+1)
  bool loadEntry(const PresetEntry& e); // false: refused (the notice says why)
  void loadFile(const juce::File& f);
  void saveCurrent();                   // Save (a user preset), or Save as… for others
  void beginSaveAs();
  bool commitSaveAs(const juce::String& name); // false: kept open (empty name, or confirm)
  void cancelSaveAs();
  bool namingOpen() const { return editor_.isVisible(); }
  const juce::String& shownName() const { return name_text_; }
  bool shownEdited() const { return edited_; }
  std::vector<PresetEntry> entries() const; // the menu's list as it would open now
  int currentIndex(const std::vector<PresetEntry>& list) const; // −1: none
  void showMenu();
  juce::Component& nameButton() { return name_; }
  juce::Component& prevButton() { return prev_; }
  juce::Component& nextButton() { return next_; }

  void resized() override;

private:
  class Chevron;
  class NameButton;

  void layout();
  void notice(const juce::String& s) {
    if (onNotice) {
      onNotice(s);
    }
  }

  BounceAudioProcessor& proc_;
  const InkLookAndFeel& look_;
  std::unique_ptr<Chevron> prev_owner_, next_owner_;
  std::unique_ptr<NameButton> name_owner_;
  juce::Component& prev_;
  juce::Component& next_;
  juce::Component& name_;
  juce::TextEditor editor_;
  juce::String name_text_;
  bool edited_ = false;
  double last_edit_check_ms_ = 0.0;
  juce::File confirm_replace_; // Save as…: the file a second Enter replaces
  std::unique_ptr<juce::FileChooser> chooser_;
  juce::Component::SafePointer<PresetBar> self_{this};
};

} // namespace bounce::plugin
