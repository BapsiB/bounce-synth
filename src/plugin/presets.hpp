// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// B6.1: presets. A preset is a setup file (the host state's JSON, live_playback.hpp, with its
// "preset" block naming it), with the extension ".bounce" (the user's choice).
// The factory presets are built into the binary from assets/presets/*.bounce (written by
// tools/presets/make_presets.py); the user's live in one folder the caller names (the
// editor: ~/Library/Audio/Presets/Cuicui Instruments/Bounce on macOS, the user's choice).
// JUCE-free and message-thread only: nothing here is called from processBlock.

#include "live_playback.hpp"

#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace bounce::plugin {

inline constexpr const char* kPresetExtension = ".bounce";

// One factory preset's file, as built in (generated from assets/presets at configure time).
struct FactoryPresetText {
  std::string_view file; // its file name, e.g. "01 Pendulum.bounce"
  std::string_view json;
};
std::span<const FactoryPresetText> factory_preset_texts();

struct PresetEntry {
  enum class Kind { Factory, User };
  Kind kind = Kind::Factory;
  std::string name;  // shown in the menu
  std::string about; // a short line on what it does (factory presets; user ones may have one)
  int factory_index = -1;     // into factory_preset_texts()
  std::filesystem::path path; // user presets: the file
  bool operator==(const PresetEntry&) const = default;
};

// The factory presets, in their order. Their text is parsed once (names and abouts).
const std::vector<PresetEntry>& factory_presets();
// The *.bounce files directly in `dir`, by name (case ignored). A file that is not a setup is
// listed all the same (its name from the file), so loading it can say what is wrong. An
// unreadable or missing folder gives none.
std::vector<PresetEntry> user_presets(const std::filesystem::path& dir);
// Factory presets, then the user's.
std::vector<PresetEntry> all_presets(const std::filesystem::path& user_dir);

// Reads the preset's text: false + error when the file cannot be read.
bool preset_text(const PresetEntry& entry, std::string& text, std::string& error);
// Reads and parses it as a setup (parse_setup_json: as far as it can, with the report's notes).
// On a refusal `setup` is left as it is. A preset with no name in its file takes the entry's.
bool load_preset(const PresetEntry& entry, LiveSetup& setup, SetupLoadReport& report);
// A file anywhere (Open a file…): the same, its name from the file when it has none.
bool load_preset_file(const std::filesystem::path& path, LiveSetup& setup,
                      SetupLoadReport& report);

// A name made safe as a file name: no path separators, no characters macOS or Windows refuse,
// no control characters, no leading dots or spaces, at most 64 bytes (cut on a character).
// Empty when nothing is left.
std::string preset_file_stem(std::string_view name);
// Where a user preset of this name lives in `dir`.
std::filesystem::path user_preset_path(const std::filesystem::path& dir, std::string_view name);
// Writes `setup` named `name` (its "preset" block) to `path`, creating the folder; through a
// temporary file renamed over the old one, so a failed write leaves the old file whole.
bool save_preset(const std::filesystem::path& path, LiveSetup setup, std::string_view name,
                 std::string& error);

// The setup as a preset compares: its JSON without the view (the editor's size and trace)
// and without the preset block. Two setups that play the same give the same text.
std::string preset_fingerprint(LiveSetup setup);
// Its FNV-1a hash (never 0), for PresetTag::sum.
std::uint64_t preset_sum(const LiveSetup& setup);

} // namespace bounce::plugin
