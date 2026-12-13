# Bouncing Synth

Bounce turns simulated impacts into MIDI. The synth owns setup and preset files,
editable ball placement, host transport, sample scheduling, and the editor.

## Clean builds

Use CMake 3.27 or newer and a C++20 toolchain. On Windows select clang-cl
with `-T ClangCL`. Keep the local `bounce-engine` checkout beside this repository.
Session 3 was verified with engine commit
`20911e6792c1da06ee88df9a502bf2443ff9739f`. Confirm the revision with
`git -C ../bounce-engine rev-parse HEAD`. A checkout at another location can
be selected at configure time with `-DBOUNCE_ENGINE_SOURCE_DIR=/absolute/path/to/bounce-engine`.

From a fresh build directory, build the available plugin formats, Standalone,
tests, and command-line tools.

```sh
cmake -S . -B build/clean -DCMAKE_BUILD_TYPE=Release
cmake --build build/clean --parallel 4
ctest --test-dir build/clean -C Release --output-on-failure
```

CMake fetches doctest and JUCE on a fresh machine. To reuse local source
directories, set `FETCHCONTENT_SOURCE_DIR_DOCTEST` (v2.4.11) and
`FETCHCONTENT_SOURCE_DIR_JUCE` (8.0.4) during configuration.
Set `-DBOUNCE_BUILD_PLUGIN=OFF` for the core regression tests and research
tools without JUCE. SDL tools are built when `sdl2-config` is available.

The engine currently lives in a repository with no remote. A fresh hosted
runner needs that checkout supplied before configuration. The manual Windows
workflow currently checks out only this repository.

## Verification

Run the frozen synth replay from the repository root. This benchmark builds the
headless synth with the same external engine and needs no JUCE or doctest.

```sh
python3 tools/benchmark/run.py --check
```

For a non-sibling checkout, first configure
`cmake -S tools/benchmark -B build/session1 -DBOUNCE_ENGINE_SOURCE_DIR=/absolute/path/to/bounce-engine`.
The driver reuses that cached path. See the [benchmark and integration handover](tools/benchmark/HANDOVER.md).
