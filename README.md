# Bouncing Synth

Bounce turns simulated impacts into MIDI. The synth owns setup and preset files,
editable ball placement, host transport, sample scheduling, and the editor.

## Ball controls

Click a ball to see its gravity, position, speed and time shift. Click a value
while stopped to edit it. During playback the panel shows live values. Click
empty space or press Escape to close it.

- Gravity follows Motion until you enter a value for that ball. **Use global**
  restores the link.
- Editing position or speed frees the ball from its launch line. Changing
  gravity or timing keeps it on the line.
- **Notes / beat** measures travel in pitch-zone widths per quarter-note beat
  on both axes. **Normalised** measures canvas widths (X) and heights (Y) per
  second. Switching units preserves the throw.
- **Time shift** accepts fractional beats from −16 to +16. Negative starts
  ahead and positive plays later. Vertical elastic bounces on a flat surface
  wrap around their period. Other delayed balls wait at the launch point.
  Free mode uses the tempo at launch. Tempo lock follows tempo changes.

For two balls in phase opposition, choose **Shapes → Box**, set **Balls** to
2 and leave both at rest at the same height. Select one ball and click
**Half cycle**. In Tempo mode with a two-beat fall, that sets a +2 beat shift.
One ball hits the floor as the other reaches the top.

## Clean builds

Use CMake 3.27 or newer and a C++20 toolchain. On Windows select clang-cl
with `-T ClangCL`. CMake fetches the engine from its private repository at the
commit pinned in [config/bounce-engine.cmake](config/bounce-engine.cmake), so Git
needs read access to `BapsiB/bounce-engine`.

To work on both repositories, build a local engine checkout with
`-DFETCHCONTENT_SOURCE_DIR_BOUNCE_ENGINE=/absolute/path/to/bounce-engine`. CMake
warns that the build is unpinned. Return to the pinned commit with
`-UFETCHCONTENT_SOURCE_DIR_BOUNCE_ENGINE`.

From a fresh build directory, build the available plugin formats, Standalone,
tests, and command-line tools.

```sh
cmake -S . -B build/clean -DCMAKE_BUILD_TYPE=Release
cmake --build build/clean --parallel 4
ctest --test-dir build/clean -C Release --output-on-failure
```

CMake also fetches doctest and JUCE on a fresh machine. To reuse local source
directories, set `FETCHCONTENT_SOURCE_DIR_DOCTEST` (v2.4.11) and
`FETCHCONTENT_SOURCE_DIR_JUCE` (8.0.4) during configuration.
Set `-DBOUNCE_BUILD_PLUGIN=OFF` for the core regression tests and research
tools without JUCE. SDL tools are built when `sdl2-config` is available.

The manual Windows workflow reads the engine with the `BOUNCE_ENGINE_TOKEN`
repository secret: a fine-grained token with read-only Contents access to
`BapsiB/bounce-engine`.

## Verification

Run the frozen synth replay from the repository root. This benchmark builds the
headless synth with the same pinned engine and needs no JUCE or doctest.

```sh
python3 tools/benchmark/run.py --check
```

To check a local engine, first configure
`cmake -S tools/benchmark -B build/session1 -DFETCHCONTENT_SOURCE_DIR_BOUNCE_ENGINE=/absolute/path/to/bounce-engine`.
The driver reuses that cached path. See the [benchmark and integration handover](tools/benchmark/HANDOVER.md).
