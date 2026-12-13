#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")/.."

cmake --preset default
cmake --build --preset default --target BouncePlugin_AU BouncePlugin_VST3 --parallel 4

artifacts=build/default/src/plugin/BouncePlugin_artefacts/Release
plugins="$HOME/Library/Audio/Plug-Ins"
mkdir -p "$plugins/Components" "$plugins/VST3"
ditto "$artifacts/AU/Bounce.component" "$plugins/Components/Bounce.component"
ditto "$artifacts/VST3/Bounce.vst3" "$plugins/VST3/Bounce.vst3"
echo "Installed Bounce AU and VST3 in $plugins"
