# ACCESS_RECONCILIATION — off-log held-out execution annex

```
doc_id:  ACCESS_RECONCILIATION
status:  ACTIVE — append-only; PM-authored per PREREG v1.6 F3 (PACKET 86)
```

Enumerates engine executions of held-out fixtures that produced no ACCESS_LOG.jsonl
line (the runner appends at completion only; the listed direct invocations were
packet-mandated — JRN-C001-128 D1). Counts are lower bounds where the source OUT did
not paste per-invocation output. No reference stream was read in any listed event
(v1.6 F1 class ii).

| # | source | scenario_id(s) | invocation | ended | count ≥ |
|---|---|---|---|---|---|
| 1 | OUT_84 / JRN-C001-123 | HOB-flat-periodic-1 | I-004 study P1-A run | aborted (hang) | 1 |
| 2 | OUT_84 / JRN-C001-123 | HOB-flat-periodic-1 | direct probe --max-events ≤42 | completed | 1 |
| 3 | OUT_84 / JRN-C001-123 | HOB-flat-periodic-1 | direct probe --max-events ≥43 | aborted | 1 |
| 4 | OUT_84 / JRN-C001-123 | HOB-flat-periodic-2 | direct probe @200 | aborted | 1 |
| 5 | OUT_84 / JRN-C001-123 | HOB-flat-periodic-3 | direct probe @200 | aborted | 1 |
| 6 | OUT_84 / JRN-C001-123 | HOB-poly-settle-3 | direct probe @200 | aborted | 1 |
| 7 | OUT_85 TR step 6 | HOB-flat-periodic-1 | pre-fix @42, 15s cap | completed | 1 |
| 8 | OUT_85 TR step 6 | HOB-flat-periodic-1 | pre-fix @43 → SIGALRM exit 142 | aborted | 1 |
| 9 | OUT_85 TR step 6 | HOB-flat-periodic-1/2/3, HOB-poly-settle-3 | pre-fix reconfirm @200 | aborted | 4 |
| 10 | OUT_85 TR step 7 | four hang fixtures + HOB-parabola-D4scene-1 | post-fix proof @200 | completed | 5 |
| 11 | OUT_85 TR step 7 | HOB-flat-periodic-1 | post-fix boundary @42, @43 | completed | 2 |
| 12 | OUT_85 DEVIATIONS | HOB-parabola-D4scene-1 | capacity-only load-proof (events=0; channel not stated; ACCESS_LOG total delta was +1, so counted off-log) | completed | 1 |

Totals (lower bounds): completed 10 · aborted 10.
The one on-log execution of the T19 era (DIAG-T19, HOB-parabola-D4scene-1, events=5,
ACCESS_LOG 93→94) is NOT listed here — it is in the log.
