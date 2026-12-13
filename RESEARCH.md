# How Bounce calculates and tests a bounce

Bounce predicts the next impact and uses its time to trigger a MIDI note. Between impacts, it calculates the ball’s position directly from its flight equation. The screen can refresh at any rate without changing the predicted rhythm.

## 1. Calculating the next bounce

The model treats each ball as a point. Starting at $(x_0,y_0)$ with velocity $(v_x,v_y)$ under constant gravity $g$, its position after $t$ seconds is

$$
x(t)=x_0+v_x t,\qquad y(t)=y_0+v_y t-\tfrac12gt^2.
$$

On a flat floor at height zero, setting $y(t)=0$ gives a quadratic equation. For a drop from rest at height $h$, the first hit occurs at $T=\sqrt{2h/g}$. With perfectly elastic bounces, the ball takes another $T$ to rise and $T$ to fall. The hits occur at $T,3T,5T,\ldots$

### A drawn floor

Each quadratic Bézier segment has two endpoints $A,C$ and a handle $B$. The parameter $u$ runs from 0 to 1 along the segment.

$$
(X(u),Y(u))=(1-u)^2A+2(1-u)uB+u^2C.
$$

A collision occurs when the ball and a point on the curve occupy the same position. If $v_x\ne0$, the horizontal coordinate gives the time. Substituting it into the vertical equation gives

$$
t=\frac{X(u)-x_0}{v_x},\qquad Y(u)=y_0+v_y t-\tfrac12gt^2.
$$

Squaring $t$ can produce a term in $u^4$, so there can be up to four isolated intersections. When the handle is horizontally centred, $X(u)$ is linear and the equation is at most quadratic.

![The ball leaves the bowl at u = 0.25 and returns at u = 0.75. Only the second intersection produces a new note.](assets/research/bezier-flight.svg)

The external engine’s live Bézier solver (`src/live/rt_collision.cpp` in the engine checkout) first searches in time. When the gap between ball and floor changes sign, it halves the interval repeatedly, then uses up to three Newton steps to refine the impact time. If that search finds no hit, it searches along each Bézier segment using the equation above. It keeps the earliest valid future contact.

At impact, the component of velocity parallel to the floor stays unchanged. The perpendicular component reverses and is multiplied by the restitution coefficient $e$. For a unit surface normal $\mathbf n$ and incoming velocity $\mathbf v$, the outgoing velocity is

$$
\mathbf v'=\mathbf v-(1+e)(\mathbf v\cdot\mathbf n)\mathbf n.
$$

At $e=1$ the ideal bounce preserves speed. The new flight starts at the contact point with velocity $\mathbf v'$.

## 2. Edge cases and limits

| Case | What the engine does |
|---|---|
| Vertical drop | With $v_x=0$, the ball stays at one horizontal coordinate. [Playback](src/plugin/live_playback.cpp) finds the floor height there and solves the vertical quadratic directly. |
| Double bounce | The point the ball just left also solves the intersection equation. Rounding can put it a tiny distance into the future. The solver tracks the departure point and rejects hits too close to it in time or position. |
| Grazing contact | A normal impact speed below approximately $10^{-9}$ world units per second counts as a graze and produces no bounce. |
| Multiple segments | The fallback compares candidate times across segments. If two times are identical, the lower segment index wins. |
| No further hit | Playback continues the free flight and stops searching for contacts. This lets a ball fly past the end of a finite curve. |

**A difficult shape can still produce a missed bounce.** Two crossings may lie between successive checks, leaving the gap with the same sign at both ends. Both searches use finite samples. If both miss the hit, playback treats the ball as having left the curve.

## 3. Measuring precision

First check that the starting conditions match, then compare the number and order of impacts. Otherwise a run that stops early can appear accurate simply because all the missing notes were excluded.

* **Exact references.** For selected [simple cases](tools/refsim/tier1_fixtures.py), the expected times and positions are known exactly and verified with rational arithmetic.
* **High-precision references.** For more complex paths, a [Python simulator](tools/refsim/tier2_refsim.py) repeats the calculation with more digits. It shares some algorithms with the engine, so both can make the same mistake.

For each hit, subtract the reference time from the engine time. The largest absolute difference measures the worst error during the run. To assess drift, follow the signed difference over successive hits. A constant delay and a growing delay can have the same maximum.

| Test | Observed result |
|---|---|
| [Flat floor and parabolic bowl](tools/dev/experiments/verify_t22_horizon.py), 1,000 hits each, 55-digit reference | Maximum timing error of 61 picoseconds on the flat floor and 234 nanoseconds in the bowl |
| [Elastic motion on one higher-degree polynomial](tests/test_t18_invariants.cpp), 2,000 hits | Maximum relative energy change of $9.32\times10^{-10}$ |
| [Live and offline Bézier searches](tests/plugin/test_rt_collision.cpp) | Identical results in 12,036 comparisons. This checks implementation agreement. |
| [Tempo-locked centre drop](tests/plugin/test_tempo.cpp), 120 BPM, 48 kHz, one-beat fall | All 600 notes landed on the expected sample over ten simulated minutes. |

In a [separate comparison](https://github.com/BapsiB/bouncing-synth/blob/a7e20dd2/outbox/OUT_121_P1A-REGATE-R3.md), eight scenes produced 200 impacts each in the expected order. Five met the original limits of 1 ns in time and $10^{-9}$ world units in horizontal position. After seeing the results, the project [relaxed both limits tenfold](https://github.com/BapsiB/bouncing-synth/blob/f5a0806c/docs/00_STATE.md). All eight passed on the same data. The worst timing error was 3.88 ns.

These tests cover specific trajectories and durations. **They do not establish zero drift indefinitely.**

## 4. Next experiments

1. **Test long-term drift.** Run known periodic orbits for 10,000 periods without restarts or quantization. Record every timing error and the first change in the repeating sequence.
2. **Verify difficult intersections independently.** Use certified root isolation on selected polynomial cases to count real roots and bound their locations, especially near tangencies.
3. **Compare solvers.** Test Ferrari’s method and a numerically stable quartic solver against the current search. Compare missed hits, accumulated timing error and worst-case processing time per audio block.

## 5. Mathematical references

* Daniel Jaud, [Gravitational billiards bouncing inside general domains](https://arxiv.org/abs/2211.03788). Ballistic motion and reflection from curved boundaries.
* Marcus N. Bannerman et al., [Stable algorithm for event detection in event-driven particle dynamics](https://arxiv.org/abs/1211.6718). Section 5 examines how rounding can cause a bouncing ball to miss its next impact.
* George E. Collins and Alkiviadis G. Akritas, [Polynomial real root isolation using Descartes’ rule of signs](https://faculty.e-ce.uth.gr/akritas/publications.htm), 1976, publication 1. Isolating real roots of a polynomial.
* [Quartic Equation](https://mathworld.wolfram.com/QuarticEquation.html), Wolfram MathWorld. Derivation of Ferrari’s method.
* A. G. Orellana and C. De Michele, [Algorithm 1010: Boosting Efficiency in Solving Quartic Equations with No Compromise in Accuracy](https://doi.org/10.1145/3386241), 2020. Numerical stability and performance of quartic solvers.
