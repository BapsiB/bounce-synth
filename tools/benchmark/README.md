# Bounce · engine baseline

From the repository root, run

```sh
python3 tools/benchmark/run.py --check
```

Requires Git, Python 3.9+, CMake 3.20+ and a C++20 compiler on little-endian macOS or Linux. The probe builds the engine pinned in [bounce-engine.cmake](../../config/bounce-engine.cmake), downloaded on the first run. No JUCE. Omit `--check` to measure without comparing. Both commands replay every case and write `build/session1/results.json`. The [recorded run](baseline.json) contains inputs, environment and hashes. It was re-recorded on 14 December 2026 with engine `89be144`, whose live playback uses the hybrid search. "Core" Bézier figures are the original sampled search, unchanged. See the [extraction handover](HANDOVER.md).

## Long runs

Each row covers 100,000 elastic impacts without restart or quantization. All contacts stayed in sequence, with no duplicates, near-repeats or premature exits. Positive errors mean late. Periods start at the first contact, so 10,000 periods end at hit 10,001 on a floor or 20,001 in a bowl.

| Trajectory | Peak time through 10k periods (ns) | Signed at 50k → 100k hits (ns) | Peak time (ns) | Peak interval error (ps) | Peak x error | Peak relative energy error |
|---|---:|---:|---:|---:|---:|---:|
| Vertical flat, core and live | 1.62 | +19.4 → +45.2 | 45.2 | 6.76 | 0 | 2.22e−16 |
| Moving flat, core | 7.00 | +58.2 → +375.7 | 375.7 | 15.1 | 4.58e−8 | 4.42e−11 |
| Bowl, core, g = 1 | 0 | 0 → 0 | 0 | 0 | 1.78e−15 | 1.33e−15 |
| Bowl, core, g = 2 | 3.82 | −86.6 → −150.1 | 231.7 | 11.2 | 1.00e−13 | 1.31e−13 |
| Bowl, Bézier, live, g = 2 | 3.78 | −86.7 → −150.1 | 231.7 | 11.2 | 1.05e−14 | 8.88e−15 |

**Analytical references.** For hit $k$ starting at 1, $t_k=(2k-1)T$. On a flat floor $T=\sqrt{2h/g}$ and $x_k=v_x t_k$. Only the vertical motion repeats on the moving flat. In $y=x^2/2$, start at $(0,(1+1/g)/2)$ with velocity $(1,0)$. At $T=1/\sqrt g$ the incoming velocity is normal to the surface, so it reverses. Contacts alternate at $x=\pm T$. The formulas are exact, evaluated at 60 decimal digits using the supplied binary64 inputs.

## Other trajectories and failure cases

- **Missed impact.** The gap is $(t-43/128)^2-d^2$. At $d=2^{-18}$ the first root is 0.335933685302734375 s. The roots are 7.63 µs apart. Live playback finds the first one exactly. The core's sampled search still misses both. The wider pair (62.5 ms) returned its first hit exactly. Tangency, a near miss, vertical speeds below and above the graze threshold, and a shared endpoint followed by exit all produced the expected counts.
- **High-precision estimates.** [cases.py](cases.py) repeats the calculation at 55 and 90 decimal digits. It solves the calibration parabola directly and bisects the gap on convex graphs for the other cases. The two precisions agreed within 1e−20. This checks convergence, without certifying the roots.
- **CF-E1** reached 1,000 hits with 234 ns peak time error. The off-centre Bézier reached 100,000 hits live with 2.86e−13 peak relative energy error (1.78e−13 with the sampled search). Only its first 64 hits have a reference, with 13.0 ns peak time error (27.2 ns sampled).
- **Sensitivity.** Two launches over $y=|x|/2$ differ by $2^{-40}$ in horizontal speed. At hit 64 their contact positions differ by 0.645 world units. Live, peak timing errors against their respective estimates were 87.7 and 8.73 ms despite energy errors below 6e−15 (2.98 and 5.52 ms with the sampled search). Errors stay under 1e−6 until hits 43 and 44, then grow quickly, so these figures show how far rounding is amplified and do not rank the searches. This demonstrates sensitivity over a short horizon. It does not prove chaos.

## Processing cost

On macOS 15.7.7 arm64, AppleClang 17 Release, engine `89be144`, on a machine also running other work. Mean thread CPU per hit includes event collection. Reference calculations, output and replay are excluded. Live playback also searches for the next contact.

| µs per collision | Core | Live |
|---|---:|---:|
| Vertical flat | 0.66 | 0.72 |
| Moving flat | 0.88 | — |
| Polynomial bowl, g = 2 | 2.54 | — |
| Same bowl as Bézier | 77.51 | 0.77 |
| Off-centre Bézier | 78.21 | 8.93 |

With the sampled search, live playback took 75.85 and 77.14 µs on the two Bézier rows.

Each 100-ball workload ran for 12 simulated seconds at 48 kHz. We timed `RtEngine::process` including MIDI, display and presolve. Setup and initial lookahead were outside the clock. All times below are µs per block.

| Frames | Budget | Spread max CPU | Synchronized p99 CPU | Synchronized max CPU | Max CPU during burst | Synchronized max wall |
|---|---:|---:|---:|---:|---:|---:|
| 32 | 667 | 16.5 | 3.6 | 44.5 | 44.5 | 89.3 |
| 128 | 2,667 | 21.5 | 38.7 | 58.9 | 58.9 | 69.6 |
| 512 | 10,667 | 40.0 | 77.0 | 91.0 | 91.0 | 97.4 |

Each synchronized run produced 48 blocks of 100 simultaneous impacts in ball-ID order. Same-key hits merged into 48 note-ons, all on the expected samples. The spread bowl produced 1,388 hits per run. The recorded run stayed within budget on both clocks. An earlier 32-frame trial, with the sampled search, saw one wall overrun (1,370 µs) with CPU within budget. A headless run cannot guarantee deadlines inside a host.

## Reading the results

- All replay hashes matched. The core and live Bézier event streams now come from different searches. They match bit for bit on four of the nine paired cases (separated, tangent, near-miss, joint-exit). The other five differ, and `core_metrics` records the core's errors for them. SHA-256 covers ordered fields encoded as little-endian doubles. Block hashes include hit and MIDI counts and payloads, excluding clocks.
- `build/session1/<case>.f64` stores each aligned hit as three little-endian doubles. These are signed time error, its first difference (from zero initially), and signed x error. Peak interval error excludes the first fall. Energy uses post-impact $(v_x^2+v_y^2)/2+gy$ from live state or an aligned polynomial step replay.
- Sequence checks cover counts, IDs, increasing times, repeats within 1e−9 in both time and x, expected bowl or wedge side and periodic phase slips of half a hit spacing. Beyond a short reference, counts and invariants alone cannot rule out missed hits.
