// SPDX-License-Identifier: GPL-3.0-only
#include "presets.hpp"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <sstream>
#include <system_error>

namespace bounce::plugin {

namespace {

std::string lower(std::string s) {
  std::transform(s.begin(), s.end(), s.begin(),
                 [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return s;
}

std::string stem_of(const std::filesystem::path& p) { return p.stem().string(); }

bool read_file(const std::filesystem::path& path, std::string& text, std::string& error) {
  std::ifstream f(path, std::ios::binary);
  if (!f) {
    error = "cannot open " + path.filename().string();
    return false;
  }
  std::ostringstream ss;
  ss << f.rdbuf();
  if (f.bad()) {
    error = "cannot read " + path.filename().string();
    return false;
  }
  text = ss.str();
  return true;
}

} // namespace

const std::vector<PresetEntry>& factory_presets() {
  static const std::vector<PresetEntry> list = [] {
    std::vector<PresetEntry> out;
    const auto texts = factory_preset_texts();
    for (std::size_t i = 0; i < texts.size(); ++i) {
      PresetEntry e;
      e.kind = PresetEntry::Kind::Factory;
      e.factory_index = static_cast<int>(i);
      LiveSetup s;
      SetupLoadReport r;
      if (parse_setup_json(texts[i].json, s, r) && !s.preset.name.empty()) {
        e.name = s.preset.name;
        e.about = s.preset.about;
      } else {
        e.name = std::filesystem::path(std::string(texts[i].file)).stem().string();
      }
      out.push_back(std::move(e));
    }
    // The files are named "NN Name.bounce": their order is the menu's.
    return out;
  }();
  return list;
}

std::vector<PresetEntry> user_presets(const std::filesystem::path& dir) {
  std::vector<PresetEntry> out;
  std::error_code ec;
  if (dir.empty() || !std::filesystem::is_directory(dir, ec)) {
    return out;
  }
  for (std::filesystem::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
    const auto& p = it->path();
    std::error_code fe;
    if (!it->is_regular_file(fe) || lower(p.extension().string()) != kPresetExtension ||
        p.filename().string().front() == '.') {
      continue;
    }
    PresetEntry e;
    e.kind = PresetEntry::Kind::User;
    e.name = stem_of(p); // the file's name is the preset's: renaming it in Finder renames it
    e.path = p;
    out.push_back(std::move(e));
  }
  std::sort(out.begin(), out.end(), [](const PresetEntry& a, const PresetEntry& b) {
    const auto la = lower(a.name), lb = lower(b.name);
    return la != lb ? la < lb : a.name < b.name;
  });
  return out;
}

std::vector<PresetEntry> all_presets(const std::filesystem::path& user_dir) {
  auto out = factory_presets();
  auto mine = user_presets(user_dir);
  out.insert(out.end(), mine.begin(), mine.end());
  return out;
}

bool preset_text(const PresetEntry& entry, std::string& text, std::string& error) {
  if (entry.kind == PresetEntry::Kind::Factory) {
    const auto texts = factory_preset_texts();
    if (entry.factory_index < 0 || entry.factory_index >= static_cast<int>(texts.size())) {
      error = "no such factory preset";
      return false;
    }
    text = std::string(texts[static_cast<std::size_t>(entry.factory_index)].json);
    return true;
  }
  return read_file(entry.path, text, error);
}

bool load_preset(const PresetEntry& entry, LiveSetup& setup, SetupLoadReport& report) {
  std::string text;
  std::string error;
  if (!preset_text(entry, text, error)) {
    report = {};
    report.error = error;
    return false;
  }
  LiveSetup loaded;
  if (!parse_setup_json(text, loaded, report)) {
    return false;
  }
  // A user preset is named by its file (renamed in Finder: renamed here).
  if (entry.kind == PresetEntry::Kind::User || loaded.preset.name.empty()) {
    loaded.preset.name = entry.name;
  }
  setup = std::move(loaded);
  return true;
}

bool load_preset_file(const std::filesystem::path& path, LiveSetup& setup,
                      SetupLoadReport& report) {
  PresetEntry e;
  e.kind = PresetEntry::Kind::User;
  e.name = stem_of(path);
  e.path = path;
  std::string text;
  std::string error;
  if (!read_file(path, text, error)) {
    report = {};
    report.error = error;
    return false;
  }
  LiveSetup loaded;
  if (!parse_setup_json(text, loaded, report)) {
    return false;
  }
  if (loaded.preset.name.empty()) {
    loaded.preset.name = e.name;
  }
  setup = std::move(loaded);
  return true;
}

std::string preset_file_stem(std::string_view name) {
  std::string out;
  for (const char c : name) {
    const auto u = static_cast<unsigned char>(c);
    if (u < 0x20 || u == 0x7f) {
      continue;
    }
    switch (c) {
    case '/': case '\\': case ':': case '*': case '?': case '"': case '<': case '>': case '|':
      out += ' ';
      break;
    default:
      out += c;
    }
  }
  // Trim spaces and leading dots.
  std::size_t a = 0;
  while (a < out.size() && (out[a] == ' ' || out[a] == '.')) {
    ++a;
  }
  std::size_t b = out.size();
  while (b > a && (out[b - 1] == ' ' || out[b - 1] == '.')) {
    --b;
  }
  out = out.substr(a, b - a);
  if (out.size() > 64) {
    std::size_t cut = 64;
    // not inside a UTF-8 character
    while (cut > 0 && (static_cast<unsigned char>(out[cut]) & 0xC0) == 0x80) {
      --cut;
    }
    out.resize(cut);
    while (!out.empty() && out.back() == ' ') {
      out.pop_back();
    }
  }
  return out;
}

std::filesystem::path user_preset_path(const std::filesystem::path& dir, std::string_view name) {
  return dir / (preset_file_stem(name) + kPresetExtension);
}

bool save_preset(const std::filesystem::path& path, LiveSetup setup, std::string_view name,
                 std::string& error) {
  std::error_code ec;
  std::filesystem::create_directories(path.parent_path(), ec);
  if (ec) {
    error = "cannot make the folder " + path.parent_path().string() + ": " + ec.message();
    return false;
  }
  setup.preset.name = std::string(name);
  setup.preset.order = 0; // a factory place is not carried into a user preset
  setup.preset.sum = preset_sum(setup);
  const std::string text = setup_to_json(setup);
  auto tmp = path;
  tmp += ".tmp";
  {
    std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
    if (!f) {
      error = "cannot write " + path.filename().string();
      return false;
    }
    f.write(text.data(), static_cast<std::streamsize>(text.size()));
    f.flush();
    if (!f) {
      error = "cannot write " + path.filename().string();
      std::filesystem::remove(tmp, ec);
      return false;
    }
  }
  std::filesystem::rename(tmp, path, ec);
  if (ec) {
    error = "cannot write " + path.filename().string() + ": " + ec.message();
    std::filesystem::remove(tmp, ec);
    return false;
  }
  return true;
}

std::string preset_fingerprint(LiveSetup setup) {
  setup.view = ViewPrefs{};
  setup.preset = PresetTag{};
  return setup_to_json(setup);
}

} // namespace bounce::plugin

namespace bounce::plugin {
std::uint64_t preset_sum(const LiveSetup& setup) {
  std::uint64_t h = 1469598103934665603ull;
  for (const char c : preset_fingerprint(setup)) {
    h = (h ^ static_cast<unsigned char>(c)) * 1099511628211ull;
  }
  return h == 0 ? 1 : h;
}
} // namespace bounce::plugin
