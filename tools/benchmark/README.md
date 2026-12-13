# Bounce · Session 1 baseline

From the repository root, run

```sh
python3 tools/benchmark/run.py --check
```

Requires Git, Python 3.9+, CMake 3.20+ and a C++20 compiler on little-endian macOS or Linux. The probe uses the local engine checkout described in the [synth build instructions](../../README.md). No downloads or JUCE. Omit `--check` to measure without comparing. Both commands replay every case and write `build/session1/results.json`. A match includes the known missed impact below. The [recorded run](baseline.json) contains inputs, environment and hashes. See the [extraction handover](HANDOVER.md).

## Long runs

Each row covers 100,000 elastic impacts without restart or quantization. All contacts stayed in sequence, with no duplicates, near-repeats or premature exits. Positive errors mean late. Periods start at the first contact, so 10,000 periods end at hit 10,001 on a floor or 20,001 in a bowl.

| Trajectory | Peak time through 10k periods (ns) | Signed at 50k → 100k hits (ns) | Peak time (ns) | Peak interval error (ps) | Peak x error | Peak relative energy error |
|---|---:|---:|---:|---:|---:|---:|
| Vertical flat, core and live | 1.62 | +19.4 → +45.2 | 45.2 | 6.76 | 0 | 2.22e−16 |
| Moving flat, core | 7.00 | +58.2 → +375.7 | 375.7 | 15.1 | 4.58e−8 | 4.42e−11 |
| Bowl, core, g = 1 | 0 | 0 → 0 | 0 | 0 | 1.78e−15 | 1.33e−15 |
| Bowl, core, g = 2 | 3.82 | −86.6 → −150.1 | 231.7 | 11.2 | 1.00e−13 | 1.31e−13 |
| Bowl, Bézier, g = 2 | 3.78 | −86.7 → −150.1 | 231.7 | 11.2 | 1.77e−14 | 1.95e−14 |

**Analytical references.** For hit $k$ starting at 1, $t_k=(2k-1)T$. On a flat floor $T=\sqrt{2h/g}$ and $x_k=v_x t_k$. Only the vertical motion repeats on the moving flat. In $y=x^2/2$, start at $(0,(1+1/g)/2)$ with velocity $(1,0)$. At $T=1/\sqrt g$ the incoming velocity is normal to the surface, so it reverses. Contacts alternate at $x=\pm T$. The formulas are exact, evaluated at 60 decimal digits using the supplied binary64 inputs.

## Other trajectories and failure cases

- **Missed impact.** The gap is $(t-43/128)^2-d^2$. At $d=2^{-18}$ the first root is 0.335933685302734375 s. Both Bézier paths emitted zero hits. The roots are 7.63 µs apart. The wider pair (62.5 ms) returned its first hit exactly. Tangency, a near miss, vertical speeds below and above the graze threshold, and a shared endpoint followed by exit all produced the expected counts.
- **High-precision estimates.** [cases.py](cases.py) repeats the calculation at 55 and 90 decimal digits. It solves the calibration parabola directly and bisects the gap on convex graphs for the other cases. The two precisions agreed within 1e−20. This checks convergence, without certifying the roots.
- **CF-E1** reached 1,000 hits with 234 ns peak time error. The off-centre Bézier reached 100,000 hits with 1.78e−13 peak relative energy error. Only its first 64 hits have a reference, with 27.2 ns peak time error.
- **Sensitivity.** Two launches over $y=|x|/2$ differ by $2^{-40}$ in horizontal speed. At hit 64 their contact positions differ by 0.645 world units. Peak timing errors against their respective estimates were 2.98 and 5.52 ms despite energy errors below 6e−15. This demonstrates sensitivity over a short horizon. It does not prove chaos.

## Processing cost

On macOS 15.7.7 arm64, AppleClang 17 Release, revision `5788a186`. Mean thread CPU per hit includes event collection. Reference calculations, output and replay are excluded. Live playback also searches for the next contact.

| µs per collision | Core | Live |
|---|---:|---:|
| Vertical flat | 0.70 | 0.72 |
| Moving flat | 0.89 | — |
| Polynomial bowl, g = 2 | 2.60 | — |
| Same bowl as Bézier | 77.70 | 75.85 |
| Off-centre Bézier | 78.54 | 77.14 |

Each 100-ball workload ran for 12 simulated seconds at 48 kHz. We timed `RtEngine::process` including MIDI, display and presolve. Setup and initial lookahead were outside the clock. All times below are µs per block.

| Frames | Budget | Spread max CPU | Synchronized p99 CPU | Synchronized max CPU | Max CPU during burst | Synchronized max wall |
|---|---:|---:|---:|---:|---:|---:|
| 32 | 667 | 183 | 164 | 229 | 211 | 266 |
| 128 | 2,667 | 684 | 811 | 887 | 887 | 887 |
| 512 | 10,667 | 1,340 | 3,320 | 3,492 | 3,458 | 3,507 |

Each synchronized run produced 48 blocks of 100 simultaneous impacts in ball-ID order. Same-key hits merged into 48 note-ons, all on the expected samples. The spread bowl produced 1,388 hits per run. The recorded run stayed within budget on both clocks. An earlier 32-frame trial saw one wall overrun (1,370 µs) with CPU within budget. A headless run cannot guarantee deadlines inside a host.

## Reading the results

- All replay hashes matched. The core and live Bézier event streams matched on all nine paired cases. SHA-256 covers ordered fields encoded as little-endian doubles. Block hashes include hit and MIDI counts and payloads, excluding clocks.
- `build/session1/<case>.f64` stores each aligned hit as three little-endian doubles. These are signed time error, its first difference (from zero initially), and signed x error. Peak interval error excludes the first fall. Energy uses post-impact $(v_x^2+v_y^2)/2+gy$ from live state or an aligned polynomial step replay.
- Sequence checks cover counts, IDs, increasing times, repeats within 1e−9 in both time and x, expected bowl or wedge side and periodic phase slips of half a hit spacing. Beyond a short reference, counts and invariants alone cannot rule out missed hits.
