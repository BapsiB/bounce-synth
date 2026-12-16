// SPDX-License-Identifier: GPL-3.0-only
#include "preset_bar.hpp"

#include <algorithm>
#include <cstdlib>

namespace bounce::plugin {

namespace {
constexpr float kNameSize = 17.0f;
constexpr float kEditedSize = 12.5f;
constexpr int kChevronW = 22;
constexpr int kMaxNameW = 300;
constexpr int kMenuSave = 10000;
constexpr int kMenuSaveAs = 10001;
constexpr int kMenuOpen = 10002;
constexpr int kMenuFolder = 10003;

juce::String utf8(const std::string& s) { return juce::String::fromUTF8(s.c_str()); }
const juce::String kDot = juce::String::fromUTF8("\xc2\xb7");
const juce::String kLq = juce::String::fromUTF8("\xe2\x80\x9c");
const juce::String kRq = juce::String::fromUTF8("\xe2\x80\x9d");
juce::String quoted(const juce::String& s) { return kLq + s + kRq; }

juce::Font name_font() {
  return InkLookAndFeel::type(kNameSize, juce::Font::italic);
}
} // namespace

juce::File user_preset_folder() {
  if (const char* env = std::getenv("BOUNCE_PRESET_DIR"); env != nullptr && *env != '\0') {
    return juce::File(juce::String::fromUTF8(env));
  }
#if JUCE_MAC
  return juce::File::getSpecialLocation(juce::File::userHomeDirectory)
      .getChildFile("Library/Audio/Presets/Cuicui Instruments/Bounce");
#else
  return juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory)
      .getChildFile("Cuicui Instruments/Bounce/Presets");
#endif
}

// ‹ or ›: a small chevron in faint ink, the accent under the pointer, the focus ring.
class PresetBar::Chevron final : public juce::Button {
public:
  Chevron(const InkLookAndFeel& look, bool forward)
      : juce::Button(forward ? "Next preset" : "Previous preset"), look_(look),
        forward_(forward) {
    setTitle(getName());
    setTooltip(forward ? "Next preset" : "Previous preset");
    setWantsKeyboardFocus(true);
    setMouseClickGrabsKeyboardFocus(false); // the ring is the keyboard's, not the mouse's
    setPaintingIsUnclipped(true);
  }
  void paintButton(juce::Graphics& g, bool highlighted, bool down) override {
    const auto r = getLocalBounds().toFloat();
    if (hasKeyboardFocus(false)) {
      g.setColour(look_.accentColour());
      g.drawRoundedRectangle(r.reduced(1.0f), 4.0f, 2.0f);
    }
    g.setColour(highlighted || down ? look_.accentColour() : look_.inkColour(0.55f));
    const float cx = r.getCentreX(), cy = r.getCentreY(), s = 4.0f;
    juce::Path p;
    const float d = forward_ ? 1.0f : -1.0f;
    p.startNewSubPath(cx - d * s * 0.5f, cy - s);
    p.lineTo(cx + d * s * 0.5f, cy);
    p.lineTo(cx - d * s * 0.5f, cy + s);
    g.strokePath(p, juce::PathStrokeType(1.4f, juce::PathStrokeType::curved,
                                         juce::PathStrokeType::rounded));
  }

private:
  const InkLookAndFeel& look_;
  bool forward_;
};

// The name, in italic over a dotted rule, and "· edited" after it in small faint type.
class PresetBar::NameButton final : public juce::Button {
public:
  NameButton(PresetBar& bar, const InkLookAndFeel& look)
      : juce::Button("Preset"), bar_(bar), look_(look) {
    setTitle("Preset");
    setTooltip("Presets: choose, save, open (Enter); left and right arrows step through them");
    setWantsKeyboardFocus(true);
    setMouseClickGrabsKeyboardFocus(false); // the ring is the keyboard's, not the mouse's
    setPaintingIsUnclipped(true);
  }
  int idealWidth() const {
    const auto f = InkLookAndFeel::forText(name_font(), bar_.name_text_);
    int w = static_cast<int>(std::ceil(juce::GlyphArrangement::getStringWidth(f, bar_.name_text_)));
    w = std::min(w, kMaxNameW);
    if (bar_.edited_) {
      const auto e = InkLookAndFeel::type(kEditedSize);
      w += 6 + static_cast<int>(std::ceil(
                   juce::GlyphArrangement::getStringWidth(e, kDot + " edited")));
    }
    return w + 8;
  }
  void paintButton(juce::Graphics& g, bool highlighted, bool down) override {
    const auto r = getLocalBounds().toFloat();
    if (hasKeyboardFocus(false)) {
      g.setColour(look_.accentColour());
      g.drawRoundedRectangle(r.reduced(1.0f), 4.0f, 2.0f);
    }
    const auto f = InkLookAndFeel::forText(name_font(), bar_.name_text_);
    const float nw = std::min<float>(juce::GlyphArrangement::getStringWidth(f, bar_.name_text_),
                                     static_cast<float>(kMaxNameW));
    const float base = std::round(r.getCentreY() + 0.5f * (f.getAscent() - f.getDescent()));
    g.setColour(highlighted || down ? look_.accentColour() : look_.inkColour());
    g.setFont(f);
    g.drawText(bar_.name_text_, juce::Rectangle<float>(4.0f, 0.0f, nw, r.getHeight()),
               juce::Justification::centredLeft, true);
    // The dotted rule, as the numbers' (DragNumber) under the text.
    g.setColour(look_.inkColour(0.45f));
    for (float x = 4.0f; x < 4.0f + nw; x += 3.0f) {
      g.fillRect(juce::Rectangle<float>(x, base + 4.0f, 1.2f, 1.0f));
    }
    if (bar_.edited_) {
      const auto e = InkLookAndFeel::forText(InkLookAndFeel::type(kEditedSize), kDot + " edited");
      g.setFont(e);
      g.setColour(look_.inkColour(0.5f));
      g.drawText(kDot + " edited", juce::Rectangle<float>(4.0f + nw + 6.0f, 0.0f, 80.0f,
                                                          r.getHeight()),
                 juce::Justification::centredLeft, false);
    }
  }
  bool keyPressed(const juce::KeyPress& k) override {
    if (k == juce::KeyPress::leftKey) {
      bar_.step(-1);
      return true;
    }
    if (k == juce::KeyPress::rightKey) {
      bar_.step(+1);
      return true;
    }
    if (k == juce::KeyPress::returnKey || k == juce::KeyPress::spaceKey) {
      bar_.showMenu();
      return true;
    }
    return juce::Button::keyPressed(k);
  }

private:
  PresetBar& bar_;
  const InkLookAndFeel& look_;
};

PresetBar::PresetBar(BounceAudioProcessor& proc, const InkLookAndFeel& look)
    : proc_(proc), look_(look), prev_owner_(std::make_unique<Chevron>(look, false)),
      next_owner_(std::make_unique<Chevron>(look, true)),
      name_owner_(std::make_unique<NameButton>(*this, look)), prev_(*prev_owner_),
      next_(*next_owner_), name_(*name_owner_) {
  setTitle("Presets");
  setFocusContainerType(juce::Component::FocusContainerType::none);
  setPaintingIsUnclipped(true);
  int order = 1; // ‹, the name, › (the view places the bar after Reset)
  for (juce::Component* c : {&prev_, &name_, &next_}) {
    addAndMakeVisible(c);
    c->setExplicitFocusOrder(order++);
  }
  prev_owner_->onClick = [this] { step(-1); };
  next_owner_->onClick = [this] { step(+1); };
  name_owner_->onClick = [this] { showMenu(); };

  editor_.setFont(name_font());
  editor_.setTitle("Preset name");
  editor_.setJustification(juce::Justification::centredLeft);
  editor_.setIndents(4, 0);
  editor_.setColour(juce::TextEditor::backgroundColourId, look_.paperColour());
  editor_.setColour(juce::TextEditor::textColourId, look_.inkColour());
  editor_.setColour(juce::TextEditor::highlightColourId, look_.accentColour().withAlpha(0.25f));
  editor_.setColour(juce::TextEditor::outlineColourId, look_.inkColour(0.6f));
  editor_.setColour(juce::TextEditor::focusedOutlineColourId, look_.accentColour());
  editor_.setInputRestrictions(64);
  editor_.onReturnKey = [this] { commitSaveAs(editor_.getText()); };
  editor_.onEscapeKey = [this] { cancelSaveAs(); };
  editor_.onFocusLost = [this] {
    if (editor_.isVisible()) {
      cancelSaveAs();
    }
  };
  addChildComponent(editor_);
  refresh();
}

PresetBar::~PresetBar() = default;

std::vector<PresetEntry> PresetBar::entries() const {
  return all_presets(user_preset_folder().getFullPathName().toStdString());
}

int PresetBar::currentIndex(const std::vector<PresetEntry>& list) const {
  const auto tag = proc_.presetTag();
  if (tag.name.empty()) {
    return -1;
  }
  // A factory preset keeps its place (order); a user preset is its name.
  int user = -1;
  for (std::size_t i = 0; i < list.size(); ++i) {
    if (list[i].name != tag.name) {
      continue;
    }
    if (list[i].kind == PresetEntry::Kind::Factory && tag.order > 0) {
      return static_cast<int>(i);
    }
    if (list[i].kind == PresetEntry::Kind::User && user < 0) {
      user = static_cast<int>(i);
    }
  }
  if (user >= 0) {
    return user;
  }
  for (std::size_t i = 0; i < list.size(); ++i) {
    if (list[i].name == tag.name) {
      return static_cast<int>(i);
    }
  }
  return -1;
}

void PresetBar::refresh() {
  const auto tag = proc_.presetTag();
  const juce::String name = tag.name.empty() ? juce::String("No preset") : utf8(tag.name);
  const double now = juce::Time::getMillisecondCounterHiRes();
  bool edited = edited_;
  if (name != name_text_ || now - last_edit_check_ms_ >= 250.0) {
    edited = proc_.presetEdited();
    last_edit_check_ms_ = now;
  }
  if (name != name_text_ || edited != edited_) {
    name_text_ = name;
    edited_ = edited;
    name_.setTitle("Preset: " + name_text_ + (edited_ ? ", edited" : ""));
    layout();
    name_.repaint();
  }
}

void PresetBar::resized() { layout(); }

void PresetBar::layout() {
  const int h = getHeight();
  const int nw = name_owner_->idealWidth();
  prev_.setBounds(0, 0, kChevronW, h);
  name_.setBounds(kChevronW + 2, 0, nw, h);
  next_.setBounds(kChevronW + 4 + nw, 0, kChevronW, h);
  editor_.setBounds(kChevronW + 2, 2, std::min(kMaxNameW, getWidth() - 2 * kChevronW - 8),
                    h - 4);
}

void PresetBar::step(int delta) {
  const auto list = entries();
  if (list.empty()) {
    return;
  }
  const int n = static_cast<int>(list.size());
  const int cur = currentIndex(list);
  const int i = cur < 0 ? (delta > 0 ? 0 : n - 1) : ((cur + delta) % n + n) % n;
  loadEntry(list[static_cast<std::size_t>(i)]);
}

bool PresetBar::loadEntry(const PresetEntry& e) {
  LiveSetup setup;
  SetupLoadReport report;
  if (!load_preset(e, setup, report)) {
    notice("could not open " + quoted(utf8(e.name)) + ": " + utf8(report.error));
    return false;
  }
  proc_.loadPreset(std::move(setup));
  if (report.notes.empty()) {
    notice(quoted(utf8(e.name)) + (e.about.empty() ? juce::String() : ": " + utf8(e.about)));
  } else {
    notice(quoted(utf8(e.name)) + " opened as far as it could: " + juce::String(report.notes.size()) +
           (report.notes.size() == 1 ? " setting" : " settings") + " kept the default (" +
           utf8(report.notes.front()) + (report.notes.size() > 1 ? utf8(", …") : juce::String()) + ")");
  }
  refresh();
  return true;
}

void PresetBar::loadFile(const juce::File& f) {
  LiveSetup setup;
  SetupLoadReport report;
  if (!load_preset_file(f.getFullPathName().toStdString(), setup, report)) {
    notice("could not open " + quoted(f.getFileName()) + ": " + utf8(report.error));
    return;
  }
  const auto name = utf8(setup.preset.name);
  proc_.loadPreset(std::move(setup));
  if (report.notes.empty()) {
    notice(quoted(name) + " opened");
  } else {
    notice(quoted(name) + " opened as far as it could: " + juce::String(report.notes.size()) +
           (report.notes.size() == 1 ? " setting" : " settings") + " kept the default (" +
           utf8(report.notes.front()) + (report.notes.size() > 1 ? utf8(", …") : juce::String()) + ")");
  }
  refresh();
}

void PresetBar::saveCurrent() {
  const auto list = entries();
  const int cur = currentIndex(list);
  if (cur < 0 || list[static_cast<std::size_t>(cur)].kind != PresetEntry::Kind::User) {
    beginSaveAs(); // a factory preset is never written over
    return;
  }
  const auto& e = list[static_cast<std::size_t>(cur)];
  if (onBeforeSave) {
    onBeforeSave();
  }
  std::string error;
  if (!save_preset(e.path, proc_.getSetup(), e.name, error)) {
    notice("could not save: " + utf8(error));
    return;
  }
  PresetTag tag;
  tag.name = e.name;
  proc_.setPresetTag(tag);
  notice("saved " + quoted(utf8(e.name)));
  refresh();
}

void PresetBar::beginSaveAs() {
  const auto tag = proc_.presetTag();
  const bool factory = tag.order > 0 || tag.name.empty();
  editor_.setText(factory ? (tag.name.empty() ? juce::String("My preset")
                                              : utf8(tag.name) + " (mine)")
                          : utf8(tag.name),
                  false);
  confirm_replace_ = juce::File();
  name_.setVisible(false);
  editor_.setVisible(true);
  editor_.selectAll();
  editor_.grabKeyboardFocus();
  notice("name the preset, then Enter (Esc: leave it)");
}

bool PresetBar::commitSaveAs(const juce::String& text) {
  const std::string stem = preset_file_stem(text.toStdString());
  if (stem.empty()) {
    notice("a preset needs a name");
    return false;
  }
  const auto dir = user_preset_folder();
  const auto path = user_preset_path(dir.getFullPathName().toStdString(), stem);
  const juce::File file(juce::String::fromUTF8(path.string().c_str()));
  if (file.existsAsFile() && file != confirm_replace_) {
    confirm_replace_ = file;
    notice(quoted(utf8(stem)) + " exists: Enter again to replace it");
    return false;
  }
  if (onBeforeSave) {
    onBeforeSave();
  }
  std::string error;
  if (!save_preset(path, proc_.getSetup(), stem, error)) {
    notice("could not save: " + utf8(error));
    return false;
  }
  PresetTag tag;
  tag.name = stem;
  proc_.setPresetTag(tag);
  editor_.setVisible(false);
  name_.setVisible(true);
  notice("saved " + quoted(utf8(stem)) + " in " + dir.getFullPathName());
  refresh();
  return true;
}

void PresetBar::cancelSaveAs() {
  editor_.setVisible(false);
  name_.setVisible(true);
  confirm_replace_ = juce::File();
}

void PresetBar::showMenu() {
  const auto list = entries();
  const int cur = currentIndex(list);
  juce::PopupMenu menu;
  menu.setLookAndFeel(&getLookAndFeel());
  menu.addSectionHeader("Factory");
  bool any_user = false;
  for (std::size_t i = 0; i < list.size(); ++i) {
    const auto& e = list[i];
    if (e.kind == PresetEntry::Kind::User && !any_user) {
      menu.addSectionHeader("Yours");
      any_user = true;
    }
    juce::PopupMenu::Item item(utf8(e.name));
    item.itemID = static_cast<int>(i) + 1;
    item.isTicked = static_cast<int>(i) == cur;
    item.shortcutKeyDescription = utf8(e.about);
    menu.addItem(item);
  }
  if (!any_user) {
    menu.addSectionHeader("Yours");
    menu.addItem(juce::PopupMenu::Item(utf8("none yet: Save as… adds one")).setEnabled(false));
  }
  menu.addSeparator();
  const bool user_current =
      cur >= 0 && list[static_cast<std::size_t>(cur)].kind == PresetEntry::Kind::User;
  menu.addItem(juce::PopupMenu::Item("Save").setID(kMenuSave).setEnabled(user_current));
  menu.addItem(juce::PopupMenu::Item(utf8("Save as…")).setID(kMenuSaveAs));
  menu.addItem(juce::PopupMenu::Item(utf8("Open a file…")).setID(kMenuOpen));
  menu.addItem(juce::PopupMenu::Item("Show the folder").setID(kMenuFolder));

  auto safe = self_;
  menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&name_).withMinimumWidth(260),
                     [safe, list](int id) {
                       if (safe == nullptr || id == 0) {
                         return;
                       }
                       auto& bar = *safe;
                       if (id >= 1 && id <= static_cast<int>(list.size())) {
                         bar.loadEntry(list[static_cast<std::size_t>(id - 1)]);
                       } else if (id == kMenuSave) {
                         bar.saveCurrent();
                       } else if (id == kMenuSaveAs) {
                         bar.beginSaveAs();
                       } else if (id == kMenuOpen) {
                         bar.chooser_ = std::make_unique<juce::FileChooser>(
                             "Open a Bounce preset", user_preset_folder(), "*.bounce;*.json");
                         bar.chooser_->launchAsync(
                             juce::FileBrowserComponent::openMode |
                                 juce::FileBrowserComponent::canSelectFiles,
                             [safe](const juce::FileChooser& fc) {
                               if (safe != nullptr && fc.getResult() != juce::File()) {
                                 safe->loadFile(fc.getResult());
                               }
                             });
                       } else if (id == kMenuFolder) {
                         const auto dir = user_preset_folder();
                         dir.createDirectory();
                         dir.revealToUser();
                       }
                     });
}

} // namespace bounce::plugin
