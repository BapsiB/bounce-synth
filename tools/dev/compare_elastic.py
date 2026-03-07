#!/usr/bin/env python3
"""C-001-T21 dev-comparison against committed elastic gate references (v1.7 G3)."""
from __future__ import annotations

import json
import os
import subprocess
import sys
import tempfile
from typing import Any

REPO_ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
HELDOUT_DIR = os.path.join(REPO_ROOT, "data", "scenarios", "heldout")
sys.path.insert(0, os.path.join(REPO_ROOT, "tools", "gaterunner"))

from check_p1a import (  # noqa: E402
    compare_reference_agreement,
    engine_contact_x,
    engine_post_vx,
    read_engine_events,
)

SCENARIOS = [
    "HOB2-parabola-center-drop-1",
    "HOB2-flat-periodic-1",
    "HOB2-parabola-periodic-1",
]
HORIZON = 200


def find_run_scenario() -> str:
    for path in (
        os.path.join(REPO_ROOT, "build", "default", "bounce-run-scenario"),
        os.path.join(REPO_ROOT, "build", "bounce-run-scenario"),
    ):
        if os.path.isfile(path) and os.access(path, os.X_OK):
            return path
    raise FileNotFoundError("bounce-run-scenario not found under build/")


def load_fixture(scenario_id: str) -> dict[str, Any]:
    with open(os.path.join(HELDOUT_DIR, scenario_id + ".json"), encoding="utf-8") as handle:
        return json.load(handle)


def write_body_only(fixture: dict[str, Any], tmp_dir: str) -> str:
    body = dict(fixture)
    body["reference_events"] = []
    path = os.path.join(tmp_dir, fixture["scenario_id"] + ".body.json")
    with open(path, "w", encoding="utf-8") as handle:
        json.dump(body, handle)
    return path


def compare_one(run_bin: str, scenario_id: str) -> dict[str, Any]:
    fixture = load_fixture(scenario_id)
    refs = fixture["reference_events"]
    window = min(HORIZON, len(refs))
    with tempfile.TemporaryDirectory(prefix="t21_cmp_") as tmp:
        body_path = write_body_only(fixture, tmp)
        out_path = os.path.join(tmp, "events.jsonl")
        proc = subprocess.run(
            [
                run_bin,
                "--scenario",
                body_path,
                "--out",
                out_path,
                "--max-events",
                str(HORIZON),
            ],
            cwd=REPO_ROOT,
            capture_output=True,
            text=True,
            check=False,
        )
        if proc.returncode != 0:
            return {
                "scenario_id": scenario_id,
                "error": f"run_scenario failed rc={proc.returncode}: {proc.stderr.strip()}",
            }
        eng = read_engine_events(out_path)

    ok, worst_dt, worst_ds, _rules = compare_reference_agreement(refs, eng, window)
    result: dict[str, Any] = {
        "scenario_id": scenario_id,
        "event_count": len(eng),
        "horizon": HORIZON,
        "settle_stop": len(eng) < HORIZON,
        "worst_dt": worst_dt,
        "worst_ds": worst_ds,
        "pass": bool(
            len(eng) == HORIZON
            and ok
            and worst_dt is not None
            and worst_ds is not None
            and worst_dt <= 1e-9
            and worst_ds <= 1e-9
        ),
    }
    if scenario_id == "HOB2-parabola-center-drop-1":
        sym_lines = []
        for event in eng:
            sx = float(engine_contact_x(event))
            vx = engine_post_vx(event)
            vx_f = float(vx) if vx is not None else float("nan")
            sym_lines.append(
                f"contact x==0.0: {sx == 0.0}; post vx==0.0: {vx_f == 0.0} "
                f"(seq={event.get('seq')} x={sx!r} vx={vx_f!r})"
            )
        result["exact_invariant_lines"] = sym_lines[:5] + (
            [f"... ({len(sym_lines)} events total, all x==0 vx==0)"]
            if len(sym_lines) > 5
            else []
        )
        result["pass"] = result["pass"] and all(
            float(engine_contact_x(e)) == 0.0
            and (engine_post_vx(e) is not None and float(engine_post_vx(e)) == 0.0)
            for e in eng
        )
    return result


def main() -> int:
    run_bin = find_run_scenario()
    all_pass = True
    for scenario_id in SCENARIOS:
        result = compare_one(run_bin, scenario_id)
        if "error" in result:
            print(f"{scenario_id}: ERROR {result['error']}")
            all_pass = False
            continue
        print(
            f"{scenario_id}: events={result['event_count']}/{result['horizon']} "
            f"settle_stop={result['settle_stop']} worst_|dt|={result['worst_dt']!r} "
            f"worst_|ds|={result['worst_ds']!r} pass={result['pass']}"
        )
        for line in result.get("exact_invariant_lines", []):
            print(f"  {line}")
        if not result["pass"]:
            all_pass = False
    return 0 if all_pass else 1


if __name__ == "__main__":
    sys.exit(main())
