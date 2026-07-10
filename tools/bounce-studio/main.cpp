// SPDX-License-Identifier: GPL-3.0-only
#include "studio.hpp"

#include <cstring>
#include <iostream>
#include <string>

namespace {

void print_usage() {
  std::cerr << "usage: bounce-studio [--demo] [--copy-path path]\n"
               "  (no flags)   interactive SDL editor MVP\n"
               "  --demo       scripted drag→play→copy evidence run (L-21)\n"
               "  --copy-path  JSON output path (default: /tmp/bounce-studio-setup.json)\n";
}

} // namespace

int main(int argc, char** argv) {
  bool demo = false;
  std::string copy_path = "/tmp/bounce-studio-setup.json";

  for (int i = 1; i < argc; ++i) {
    const std::string arg = argv[i];
    if (arg == "--demo") {
      demo = true;
      continue;
    }
    if (arg == "--copy-path" && i + 1 < argc) {
      copy_path = argv[++i];
      continue;
    }
    if (arg == "--help" || arg == "-h") {
      print_usage();
      return 0;
    }
    print_usage();
    return 1;
  }

  if (demo) {
    return bounce_studio::run_demo(copy_path);
  }

  const auto setup = bounce_studio::make_default_setup();
  return bounce_studio::run_studio(setup, copy_path);
}
