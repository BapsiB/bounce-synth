# Session 1 → extraction

The frozen comparison is [baseline.json](baseline.json) at production revision `5788a186`. Run `python3 tools/benchmark/run.py --check` from the project root before and after rewiring. It rebuilds the headless probe and compares inputs, field hashes, counts, replay and numerical summaries. Timing and provenance vary. Review changes in `build/session1/results.json` locally. Keep the baseline fixed during extraction.

- [CMakeLists.txt](CMakeLists.txt) lists the measured sources. Preserve [floating-point flags](../../config/fp-determinism.cmake), subnormal handling and expression order.
- [probe.cpp](probe.cpp) calls the vector-returning bulk APIs. The single-ball fixed array holds only 256 events. Polynomial routing depends on degree and restitution. The offline Bézier path skips vertical throws. [LivePlayback](../../src/plugin/live_playback.cpp) handles those separately and otherwise uses [rt_collision](../../src/plugin/rt_collision.cpp).
- Preserve departure tracking, event fields, ordering and the distinction between exit and settling. [RtEngine](../../src/plugin/rt_engine.cpp) primes and solves ahead, then schedules MIDI at sample resolution. One simultaneous key can represent many collisions.
- Treat the missed close pair as known behavior. A matching replay proves repeatability on this build. Correctness and performance need separate review.

All 88 core tests, 30 live tests and 4 benchmark tests (`python3 tools/benchmark/test_benchmark.py`) passed. The editor changes recorded in `production_changes` are outside the measured sources.

Verification used the root `bounce-tests` target with the plugin disabled. For the live subset, configure the benchmark with `-DDOCTEST_DIR="$PWD/build/_deps/doctest-src"` (cached v2.4.11), build target `live-tests` and run `build/session1/live-tests`. The benchmark itself has no doctest dependency.
