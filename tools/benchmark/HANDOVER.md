# Session 1 → extraction

*Historical note. The extraction is done. The baseline described here was re-recorded on 14 December 2026 for the hybrid search, see the [README](README.md).*

The frozen comparison is [baseline.json](baseline.json) at production revision `5788a186`. Run `python3 tools/benchmark/run.py --check` from the project root before and after rewiring. It rebuilds the headless probe and compares inputs, field hashes, counts, replay and numerical summaries. Timing and provenance vary. Review changes in `build/session1/results.json` locally. Keep the baseline fixed during extraction.

- [CMakeLists.txt](CMakeLists.txt) lists the measured sources. Preserve [floating-point flags](../../config/fp-determinism.cmake), subnormal handling and expression order.
- [probe.cpp](probe.cpp) calls the vector-returning bulk APIs. The single-ball fixed array holds only 256 events. Polynomial routing depends on degree and restitution. The offline Bézier path skips vertical throws. The live playback in the engine checkout handles them separately and otherwise uses its real-time Bézier search.
- Preserve departure tracking, event fields, ordering and the distinction between exit and settling. [RtEngine](../../src/plugin/rt_engine.cpp) primes and solves ahead, then schedules MIDI at sample resolution. One simultaneous key can represent many collisions.
- Treat the missed close pair as known behavior. A matching replay proves repeatability on this build. Correctness and performance need separate review.

All 88 core tests, 30 live tests and 4 benchmark tests (`python3 tools/benchmark/test_benchmark.py`) passed. The editor changes recorded in `production_changes` are outside the measured sources.

Verification used the root `bounce-tests` target with the plugin disabled. For the live subset, configure the benchmark with `-DDOCTEST_DIR="$PWD/build/_deps/doctest-src"` (cached v2.4.11), build target `live-tests` and run `build/session1/live-tests`. The benchmark itself has no doctest dependency.

## Session 3 integration

The synth and the standalone benchmark link the same `bounce::engine` target
at the pinned commit `fd1eee32d64de76aaf606be58c553714337ac389`.
The [clean build instructions](../../README.md) cover the pin
and the CMake override. The synth still owns setup and preset data, launch layout,
MIDI, host transport, and the sample clock. Playback translates ordered launches
into fixed storage for restarts. Restarting at time zero with the same gravity
and ball count keeps primed contacts. The engine provides physics, preview,
diagnostics, and the floating-point environment guard.

On macOS 15.7.7 arm64 with AppleClang 17 Release, the full frozen check matched
17 trajectories and six process-block workloads. It matched ordered event
fields, combined hit/MIDI hashes, and all 48 expected note-on samples in each
synchronized run. The Session 1 baseline SHA-256 is
`7fb43e164d6f323360c4c6077e3ef22fab557175c321e41f3102cefb501306ff`.
Both Bézier paths still miss the 7.63 µs root pair. Timing is excluded from
baseline equality.

The clean Release build produced VST3, AU and Standalone bundles and both SDL
tools. The compile database shows nine engine translation units from the sibling
checkout with `-ffp-contract=off` and `-fno-fast-math`. The probe, plugin tests
and each bundle link the external archive and contain its live playback symbols.
Scenario tools and core tests also link the archive through `bounce-scenario`.

All 88 core cases, 156 plugin cases, 30 headless live cases and four Python
benchmark tests passed. The SDL Bézier self-test, plugin smoke test, real
processor real-time trap and editor regression also passed. The smoke and
processor tests passed their allocation, lock and I/O checks. The editor test
needed access to JUCE's temporary preset directory under the user's Library
and a visible macOS window. It passed after a rerun outside the sandbox.

A separate run of the six block workloads after the build matched the frozen
data again. It measured zero CPU deadline overruns and one wall-clock overrun
(755 µs against a 667 µs budget in the synchronized 32-frame workload).
DAW loading and routing, interactive Standalone audio-device behavior and other
platforms remain unverified. The hosted Windows workflow needs the local
dependency made available on its runner.
