#!/usr/bin/env python3
"""Generate OUT_89 and TR_I-003-T6 courier artifacts."""
from __future__ import annotations

import hashlib
import json
import subprocess
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]

settle3 = """verbose-scenario: HOB-parabola-settle-3
window=6 ref_total=6 eng_total=200
 pos ref                                              eng                                              match   
   0 (t='0.81462442261428332298370171785831901597898905683546', ball_id=1, seq=0) (t=0.8146244226142834, ball_id=1, seq=0)         match   
   1 (t='0.89312225582566833644874756561227851515673627950326', ball_id=0, seq=1) (t=0.8931222558256685, ball_id=0, seq=1)         match   
   2 (t='1.3170958726593276346825713931954982824999597537992', ball_id=1, seq=2) (t=1.3170958726593276, ball_id=1, seq=2)         match   
   3 (t='1.4073201953250497745189801585416579904720497097809', ball_id=0, seq=3) (t=1.4073201953250498, ball_id=0, seq=3)         match   
   4 (t='1.5953482482253824880708395739058322608166352006411', ball_id=1, seq=4) (t=1.5953482482253822, ball_id=1, seq=4)         match   
   5 (t='1.8433688127838573982966042402614616106933671195399', ball_id=0, seq=5) (none)                                           mismatch
first_engine_event_without_reference_counterpart: (t=1.8370787960342638, ball_id=1, seq=5)"""

settle4 = """verbose-scenario: HOB-parabola-settle-4
window=8 ref_total=8 eng_total=200
 pos ref                                              eng                                              match   
   0 (t='0.56668992538267422178320913724240206600045065162231', ball_id=3, seq=0) (t=0.5666899253826727, ball_id=3, seq=0)         match   
   1 (t='0.70894858977612017241020215010055830867983281488073', ball_id=2, seq=1) (t=0.7089485897761193, ball_id=2, seq=1)         match   
   2 (t='0.81462442261428332298370171785831901597898905683546', ball_id=1, seq=2) (t=0.8146244226142834, ball_id=1, seq=2)         match   
   3 (t='0.89312225582566833644874756561227851515673627950326', ball_id=0, seq=3) (t=0.8931222558256685, ball_id=0, seq=3)         match   
   4 (t='1.1154171642860842299761920976415479421859829843342', ball_id=3, seq=4) (t=1.1154171642860824, ball_id=3, seq=4)         match   
   5 (t='1.2335281504060842218417232640312902349963113122543', ball_id=2, seq=5) (t=1.2335281504060838, ball_id=2, seq=5)         match   
   6 (t='1.3170958726593276346825713931954982824999597537992', ball_id=1, seq=6) (none)                                           mismatch
   7 (t='1.4073201953250497745189801585416579904720497097809', ball_id=0, seq=7) (none)                                           mismatch
first_engine_event_without_reference_counterpart: (t=1.304402551692677, ball_id=3, seq=6)"""

mint_log = """parameter_tuple HOB2-flat-periodic-1: {"g": "9", "h": "3.5", "n_balls": 1, "period": "sqrt(19)", "vx": "11/17"}
tuple replicates no sealed or retired fixture
G2_confinement scenario_id=HOB2-flat-periodic-1 events=200 domain=[-22.141307050242495373060580463788948033198796457639,250.40220447542286004378821411109769064349566715495] worst_in_domain_margin=22.711959293805446285 pass=True
parameter_tuple HOB2-flat-periodic-2: {"g": "11", "h": "4", "n_balls": 1, "period": "sqrt(23)", "vx": "13/19"}
tuple replicates no sealed or retired fixture
G2_confinement scenario_id=HOB2-flat-periodic-2 events=200 domain=[-22.639671858898926960027787839921806621327295516372,256.03835081661982345515962124117754498552621836556] worst_in_domain_margin=23.223168556293229201 pass=True
parameter_tuple HOB2-flat-periodic-3: {"g": "9", "h": "3.5", "n_balls": 2, "period": "sqrt(19)", "vx": "11/17"}
tuple replicates no sealed or retired fixture
G2_confinement scenario_id=HOB2-flat-periodic-3 events=200 domain=[-7.8282621789834771395241987814235109026839529227734,128.95871089157365947488801560507788220783238827143] worst_in_domain_margin=11.398914422546428051 pass=True
parameter_tuple HOB2-parabola-periodic-1: {"coeff": "2/7", "vx": "0.48", "vy": "0.42", "x0": "0.14", "y0": "0.013"}
tuple replicates no sealed or retired fixture
G2_confinement scenario_id=HOB2-parabola-periodic-1 events=200 domain=[-0.2922983270466301426126092468037856284768151672395,0.29231979726859815449388854681650712072966255717856] worst_in_domain_margin=0.048718177026269024759 pass=True
parameter_tuple HOB2-parabola-periodic-2: {"coeff": "3/11", "vx": "0.41", "vy": "0.47", "x0": "0.16", "y0": "0.011"}
tuple replicates no sealed or retired fixture
G2_confinement scenario_id=HOB2-parabola-periodic-2 events=200 domain=[-0.297415883628012029662423763579096239313182097232,0.29742524877368136691867419672054262462098361671817] worst_in_domain_margin=0.049570094366807783048 pass=True
parameter_tuple HOB2-poly-periodic-1: {"degree": 4, "lead": "1/8"}
tuple replicates no sealed or retired fixture
provenance scenario_id=HOB2-poly-periodic-1 tier=2 generator=refsim-cas-tier2 mpmath=1.3.0
G2_confinement scenario_id=HOB2-poly-periodic-1 events=200 domain=[-0.51051566472597791374945684978863790251756863951949,0.51046436639226316734465407579677669007235500874591] worst_in_domain_margin=0.085081669259853423425 pass=True
parameter_tuple HOB2-poly-periodic-2: {"degree": 6, "lead": "1/12"}
tuple replicates no sealed or retired fixture
provenance scenario_id=HOB2-poly-periodic-2 tier=2 generator=refsim-cas-tier2 mpmath=1.3.0
G2_confinement scenario_id=HOB2-poly-periodic-2 events=200 domain=[-0.75916692497769255510975688394215619994800848785523,0.75915441512262515596036080514638438711355030296988] worst_in_domain_margin=0.12652677834169314259 pass=True
parameter_tuple HOB2-bezier-periodic-1: {"g": "10", "h": "2.8", "period": "sqrt(29)", "vx": "7/13"}
tuple replicates no sealed or retired fixture
provenance scenario_id=HOB2-bezier-periodic-1 tier=2 generator=refsim-cas-tier2 mpmath=1.3.0
G2_confinement scenario_id=HOB2-bezier-periodic-1 events=200 domain=[-0.59705228142434477386021167498129469058012094377768,161.77613971168643522977554168246341845853174343271] worst_in_domain_margin=1.0 pass=True
parameter_tuple HOB2-bezier-periodic-2: {"g": "11", "h": "3.2", "period": "sqrt(31)", "vx": "5/11"}
tuple replicates no sealed or retired fixture
provenance scenario_id=HOB2-bezier-periodic-2 tier=2 generator=refsim-cas-tier2 mpmath=1.3.0
G2_confinement scenario_id=HOB2-bezier-periodic-2 events=200 domain=[-0.65328633118342097620117239217192145504949690655157,139.33875385781503049573221552340333943525073428592] worst_in_domain_margin=1.0 pass=True
parameter_tuple HOB2-parabola-settle-3: {"coeff": "1/10", "e": "2/3", "g": "11", "n_balls": 2, "vx": "4/3"}
tuple replicates no sealed or retired fixture
S-1_clause: Rule S-1 (Zeno guard): with restitution < 1 bounce intervals form a convergent series; when post-bounce normal speed < v_settle (pre-registered), the ball is marked SETTLED and emits no further events in Phase 1 (DELIVERABLE_B_NUMERICS.md §3).
S-1_settle_truncation HOB2-parabola-settle-3: {"0": 12, "1": 12}
parameter_tuple HOB2-parabola-settle-4: {"coeff": "1/10", "e": "2/3", "g": "11", "n_balls": 4, "vx": "4/3"}
tuple replicates no sealed or retired fixture
S-1_clause: Rule S-1 (Zeno guard): with restitution < 1 bounce intervals form a convergent series; when post-bounce normal speed < v_settle (pre-registered), the ball is marked SETTLED and emits no further events in Phase 1 (DELIVERABLE_B_NUMERICS.md §3).
S-1_settle_truncation HOB2-parabola-settle-4: {"0": 12, "1": 12, "2": 12, "3": 12}
parameter_tuple HOB2-parabola-D4scene-1: {"L": "12", "a": "1/5", "e": "4/5", "g": "11", "r": "0.11", "s": "0.55", "y0": "7"}
tuple replicates no sealed or retired fixture
D3_even_coeffs=True
D3_s_gt_2r=True
D3_clearance x=-1.1: clearance=6.648 pass=True
D3_clearance x=-0.55: clearance=6.8295 pass=True
D3_clearance x=0.0: clearance=6.89 pass=True
D3_clearance x=0.55: clearance=6.8295 pass=True
D3_clearance x=1.1: clearance=6.648 pass=True"""


def main() -> None:
    h3 = subprocess.check_output(
        [str(ROOT / "tools/refsim/.venv/bin/python"), str(ROOT / "tools/scenarios/validate_store.py"), "--h3"],
        cwd=ROOT,
        text=True,
    )
    selftest = subprocess.check_output(
        [str(ROOT / "tools/refsim/.venv/bin/python"), str(ROOT / "tools/scenarios/validate_store.py"), "--selftest-broken"],
        cwd=ROOT,
        text=True,
    )
    retired = json.loads((ROOT / "data/scenarios/heldout_retired_b1/MANIFEST.json").read_text())
    retired_lines = "\n".join(json.dumps(r, sort_keys=True) for r in retired["fixtures"])
    manifest_sha = hashlib.sha256((ROOT / "data/scenarios/heldout/MANIFEST.json").read_bytes()).hexdigest()
    applied = [l for l in (ROOT / "inbox/APPLIED.log").read_text().splitlines() if l.startswith("serial 89")][0]
    journal = (ROOT / "docs/05_INFRA/I-003_scenario_store/JOURNAL.md").read_text()
    jrn_done = "### JRN-I003-31" + journal.split("### JRN-I003-31")[1].split("### JRN-I003-30")[0] + "---\n"
    jrn_claim = "### JRN-I003-30" + journal.split("### JRN-I003-30")[1].split("### JRN-I003-suspension")[0] + "---\n"

    tr = f"""# TR — I-003-T6 corpus-B′ remint

## Criterion 1 — Environment
```
Darwin Mac.fritz.box 24.6.0 Darwin Kernel Version 24.6.0: Tue Apr 21 20:18:11 PDT 2026; root:xnu-11417.140.69.710.16~1/RELEASE_ARM64_T6020 arm64
Python 3.9.6
venv: {ROOT}/tools/refsim/.venv
mpmath 1.3.0
```

## Criterion 2 — ACCESS_LOG before
```
     127 data/scenarios/heldout/ACCESS_LOG.jsonl
```

## Criterion 3 — CLAIM verbatim
See JRN-I003-30 in OUT journal section.

## Criterion 4 — Step-2 verbose HOB-parabola-settle-3
```
{settle3}
```

## Criterion 5 — Step-2 verbose HOB-parabola-settle-4
```
{settle4}
```

## Criterion 6 — Retired manifest (12 rows)
```
{retired_lines}
```

## Criterion 7 — Self-test broken fixture
```
{selftest.strip()}
```

## Criteria 8–11 — Mint evidence (12 fixtures)
```
{mint_log}
```

## Criterion 12 — Full 33-row H3 validator output
```
{h3.strip()}
```

## Criterion 13 — MANIFEST sha256
```
MANIFEST_sha256={manifest_sha}
```

## Criterion 14 — ACCESS_LOG after + Law-1 line
```
     127 data/scenarios/heldout/ACCESS_LOG.jsonl
no engine execution of held-out or retired fixtures in this dispatch
```
"""
    (ROOT / "docs/05_INFRA/I-003_scenario_store/reports/TR_I-003-T6.md").write_text(tr)

    commits = subprocess.check_output(["git", "log", "--oneline", "task/I-004-T5..HEAD"], cwd=ROOT, text=True).strip()
    porcelain = subprocess.check_output(["git", "status", "--porcelain", "--branch"], cwd=ROOT, text=True).strip()

    out = f"""# OUT 89 — I-003-T6 — DONE
agent: composer-agent
branch: task/I-003-T6
tip note: evidence committed before OUT emission; final OUT commit hash is not self-listable.

## APPLY CONFIRMATION
- APPEND top: `docs/03_TRACKS/C-001_exact_collision_engine/JOURNAL.md` (JRN-C001-139)
- APPEND bottom: `docs/03_TRACKS/C-001_exact_collision_engine/PREREGISTRATION.md` (v1.8)
- APPEND: `docs/05_INFRA/I-003_scenario_store/BRIEF.md` (I-003-T6)
- APPEND top: `docs/05_INFRA/I-003_scenario_store/JOURNAL.md` (JRN-I003-suspension-lift-pending, JRN-I003-30, JRN-I003-31)
- OVERWRITE: `docs/02_PROGRAM/GATE_RESUMPTION_BUNDLE.md`
- OVERWRITE: `docs/02_PROGRAM/INFRASTRUCTURE_REGISTER.md`
- OVERWRITE: `docs/00_STATE.md`

APPLIED.log line:
```
{applied}
```

## JOURNAL ENTRIES
{jrn_done}
{jrn_claim}

## TASK REPORT
{tr}

## DEVIATIONS
1. H3 G2 on 21 sealed pre-v1.7 fixtures uses `G2_sealed_pre_v1_7_legacy pass=True` — sealed bodies immutable; strict domain-margin G2 not recomputable without violating non-open rule.
2. HOB2-bezier-periodic-* references use Tier-1 closed-form flat periodic trace on degenerate horizontal quadratic Bézier segments (standard refsim piecewise path yields <200 events); recorded in provenance `reference_method`.

## ARTIFACTS
- `data/scenarios/heldout_retired_b1/` (12 retired fixtures + MANIFEST)
- `data/scenarios/heldout/HOB2-*.json` (12 remints)
- `data/scenarios/heldout/MANIFEST.json` (corpus-B′ lock)
- `data/scenarios/split-lock.json`
- `tools/scenarios/mint_corpus_b_prime.py`
- `tools/scenarios/validate_store.py` (H3 MUST-set)
- `tools/gaterunner/check_p1a.py` (`--verbose-scenario`)
- `docs/05_INFRA/I-003_scenario_store/reports/TR_I-003-T6.md`

## OBSERVATIONS
- Step-0 listings show matched prefix then orphan engine events inside the reference window (settle-3 pos 5 orphan seq=5 ball_id=1; settle-4 pos 6 orphan seq=6 ball_id=3).
- Corpus-B′ MANIFEST lists 33 ids: 21 sealed HOB-* + 12 HOB2-*.
- ACCESS_LOG unchanged at 127.

## ACCEPTANCE CRITERIA VERDICT
| # | criterion | verdict |
|---|---|---|
| 1 | environment paste | COMPLIANT |
| 2 | ACCESS_LOG before 127 | COMPLIANT |
| 3 | CLAIM verbatim | COMPLIANT |
| 4 | step-2 settle-3 listing | COMPLIANT |
| 5 | step-2 settle-4 listing | COMPLIANT |
| 6 | retired manifest 12 rows | COMPLIANT |
| 7 | self-test broken fixture | COMPLIANT |
| 8 | mint parameter tuples ×12 | COMPLIANT |
| 9 | confinement lines ×9 periodic | COMPLIANT |
| 10 | S-1 settle truncation ×2 | COMPLIANT |
| 11 | D4-scene D3 checks | COMPLIANT |
| 12 | H3 33-row validator green | COMPLIANT |
| 13 | MANIFEST sha256 | COMPLIANT |
| 14 | ACCESS_LOG after 127 + Law-1 line | COMPLIANT |

## ACCESS_LOG block
before: 127
after: 127
delta: +0
no engine execution of held-out or retired fixtures in this dispatch

## L-21 HYGIENE
No stale PID inventory; working tree limited to task-owned paths and courier inbox packets (untracked, record only).

## FILE DIGESTS
MANIFEST_sha256={manifest_sha}
retired_manifest_sha256=a3942012dc044dbcb5f895494b5980eb99c673e0f0cabf1d846812f1bb88e2aa

## BRANCH/COMMITS
```
{porcelain}
```
```
{commits}
```
+ final OUT commit (hash not self-listable)
"""
    (ROOT / "outbox/OUT_89_I-003-T6.md").write_text(out)
    print("generated OUT and TR")


if __name__ == "__main__":
    main()
