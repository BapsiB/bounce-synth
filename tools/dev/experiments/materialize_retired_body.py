#!/usr/bin/env python3
"""Materialize deterministic development-only bodies from retired numerics fixtures."""

from __future__ import annotations

import copy
import hashlib
import json
from pathlib import Path
from typing import Any


REPO_ROOT = Path(__file__).resolve().parents[3]
SPECS = (
    (
        "data/scenarios/heldout_retired_numerics/HOB2-flat-periodic-1.json",
        "tools/dev/experiments/HOB2-flat-periodic-1-body.json",
        "cb84515efa55e78cc4de3ef2a183491735ecfde1ead49b5637c83fc0dceb0451",
    ),
    (
        "data/scenarios/heldout_retired_numerics/HOB2-parabola-periodic-1.json",
        "tools/dev/experiments/HOB2-parabola-periodic-1-body.json",
        "449f246712d9a804eb71d15dfb14e946f0a385e72a4313d44c6cd7d4500a581d",
    ),
)


def full_sha256(path: Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


def body_from(document: dict[str, Any]) -> dict[str, Any]:
    return {
        "curve": document["curve"],
        "initial_state": document["initial_state"],
        "physics": document["physics"],
    }


def body_sha256(document: dict[str, Any]) -> str:
    encoded = json.dumps(
        body_from(document),
        sort_keys=True,
        separators=(",", ":"),
        ensure_ascii=False,
    ).encode("utf-8")
    return hashlib.sha256(encoded).hexdigest()


def materialize(source_rel: str, output_rel: str, required_sha256: str) -> None:
    source_path = REPO_ROOT / source_rel
    output_path = REPO_ROOT / output_rel
    source_sha256 = full_sha256(source_path)
    if source_sha256 != required_sha256:
        raise RuntimeError(
            f"source SHA-256 mismatch for {source_rel}: "
            f"expected {required_sha256}, got {source_sha256}"
        )

    with source_path.open(encoding="utf-8") as handle:
        source = json.load(handle)
    source_body_sha256 = body_sha256(source)
    source_reference_count = len(source["reference_events"])

    derivative = copy.deepcopy(source)
    derivative["reference_events"] = []
    with output_path.open("w", encoding="utf-8") as handle:
        json.dump(
            derivative,
            handle,
            indent=2,
            ensure_ascii=False,
            sort_keys=True,
        )
        handle.write("\n")

    with output_path.open(encoding="utf-8") as handle:
        reloaded = json.load(handle)
    output_body_sha256 = body_sha256(reloaded)
    if output_body_sha256 != source_body_sha256:
        raise RuntimeError(f"body SHA-256 mismatch for {output_rel}")
    if reloaded.get("reference_events") != []:
        raise RuntimeError(f"reference_events is not empty for {output_rel}")
    for key, value in source.items():
        if key != "reference_events" and reloaded.get(key) != value:
            raise RuntimeError(f"top-level value changed for {output_rel}: {key}")
    if set(reloaded) != set(source):
        raise RuntimeError(f"top-level keys changed for {output_rel}")

    print(
        json.dumps(
            {
                "source_path": source_rel,
                "output_path": output_rel,
                "source_sha256": source_sha256,
                "output_sha256": full_sha256(output_path),
                "source_reference_count": source_reference_count,
                "output_reference_count": len(reloaded["reference_events"]),
                "source_body_sha256": source_body_sha256,
                "output_body_sha256": output_body_sha256,
            },
            ensure_ascii=False,
            sort_keys=True,
            separators=(",", ":"),
        )
    )


def main() -> int:
    for spec in SPECS:
        materialize(*spec)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
