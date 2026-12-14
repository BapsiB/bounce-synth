# Bounce

**A MIDI plugin that plays the rhythm of balls bouncing on a curve.** VST3, AU and standalone.

Draw a curved floor, drop some balls. Each impact becomes a note.

**Website:** [cuicui-instruments.com/bounce](https://cuicui-instruments.com/bounce/)

![The Pendulum preset: eight balls bouncing on a stepped valley](assets/screenshots/pendulum.webp)

## The idea

Reveal patterns with a curve and gravity. Balls walk out of phase and meet again. Their trajectory are traced and reveal the figures you can hear. Some movements repeat, resonate, or drift into chaos. Bounce is an instrument for playing with those patterns.

**What makes it special: the rhythm doesn't drift.** Many physics simulations advance in small steps, and the rounding in each step pulls the rhythm off the beat. Bounce solves the flight equation for the moment of the next impact and places the note there. **Let a ball bounce on a flat floor for a year and it ends up about 0.01 seconds off the beat.** That is 8 to 46 million bounces, simulated.

The calculation lives in its own C++ library, [Bounce Engine](https://github.com/BapsiB/bounce-engine), which predicts impacts on curves and knows nothing about sound. This repository turns those impacts into an instrument: notes, tempo, presets and the interface.

![Four balls tracing symmetrical orbits in a bowl, from an edited Rain preset](assets/screenshots/rain.webp)

And pure chaos, with the Glass preset:

![Twelve balls filling a double bowl with tangled paths that never settle into a pattern](assets/screenshots/glass.webp)

## Listen

Bounce sends MIDI and makes no sound itself. These recordings use it to play other instruments.

- [Sample 1](assets/audio/sample-1.mp3?raw=true) (0:28)
- [Sample 2](assets/audio/sample-2.mp3?raw=true) (0:28)
- [Sample 3](assets/audio/sample-3.mp3?raw=true) (0:36)

## Build

You need:

- Git and CMake 3.27 or newer
- a C++20 compiler: Xcode on macOS, or Visual Studio 2022 with the **C++ Clang tools** on Windows
- read access to [Bounce Engine](https://github.com/BapsiB/bounce-engine), which is a private repository for now
- an internet connection for the first configure, which downloads the engine, JUCE and doctest

### macOS

```sh
git clone https://github.com/BapsiB/bounce-synth.git
cd bounce-synth
bash .vscode/install-plugins.sh
```

The script builds the AU and VST3 and copies them to `~/Library/Audio/Plug-Ins`, replacing any earlier copy of Bounce there. Rescan plugins in your host afterwards.

To build the standalone app instead:

```sh
cmake --preset default
cmake --build --preset default --target BouncePlugin_Standalone --parallel 4
open build/default/src/plugin/BouncePlugin_artefacts/Release/Standalone/Bounce.app
```

### Windows (untested)

Clone the repository as above, then run:

```sh
cmake -S . -B build/windows -G "Visual Studio 17 2022" -A x64 -T ClangCL
cmake --build build/windows --config Release --target BouncePlugin_VST3 BouncePlugin_Standalone --parallel
```

The results are in `build/windows/src/plugin/BouncePlugin_artefacts/Release`. Copy `VST3/Bounce.vst3` to `C:\Program Files\Common Files\VST3`.

### Use it in a host

Bounce is a MIDI effect, so it needs an instrument to play. In Logic Pro, put it in the **MIDI FX** slot of a software instrument track. In a VST3 host, route its MIDI output to an instrument.

## Develop

Build everything and run the tests:

```sh
cmake --preset default
cmake --build --preset default --parallel 4
ctest --preset default
```

- **Without the plugin:** add `-DBOUNCE_BUILD_PLUGIN=OFF` when configuring to build the core tests and research tools without JUCE.
- **With a local engine:** add `-DFETCHCONTENT_SOURCE_DIR_BOUNCE_ENGINE=/absolute/path/to/bounce-engine`. CMake warns that the build is unpinned. Go back to the commit pinned in [config/bounce-engine.cmake](config/bounce-engine.cmake) with `-UFETCHCONTENT_SOURCE_DIR_BOUNCE_ENGINE`.
- **After an engine change:** run `python3 tools/benchmark/run.py --check` to compare against the recorded results. See the [benchmark guide](tools/benchmark/README.md).
- **Windows builds on GitHub:** start the [Windows workflow](.github/workflows/windows.yml) by hand. It needs a `BOUNCE_ENGINE_TOKEN` secret, a fine-grained token with read-only Contents access to the engine repository.

## Licence

Bounce is GPLv3. Third-party code and fonts are listed in [THIRD_PARTY.md](THIRD_PARTY.md).
