#!/usr/bin/env python3
"""Validate the Geo-Invert example files against the survey schema.

Checks, for every ``docs/examples/*.json``:

* the file is valid JSON and validates against
  ``docs/schemas/survey.schema.json`` (draft 2020-12, format checking on);
* station ids are unique;
* ``derived.average_mv`` equals the arithmetic mean of the station's
  ``readings[].raw_mv`` (recomputed here, not trusted);
* GPS steps between consecutive stations are compared with the median step.
  A step that deviates by more than 50% is reported as a warning, not a
  failure, because a real GPS file can legitimately contain gaps/outliers.

Requires ``jsonschema``; everything else is standard library. Run it from a
temporary virtual environment outside the repo:

    python3 -m venv /tmp/validate-sp
    /tmp/validate-sp/bin/pip install jsonschema
    /tmp/validate-sp/bin/python scripts/validate_examples.py
"""

from __future__ import annotations

import json
import statistics
import sys
from collections import Counter
from pathlib import Path

from jsonschema import Draft202012Validator, FormatChecker
from jsonschema.exceptions import SchemaError

ROOT = Path(__file__).resolve().parents[1]
SCHEMA_PATH = ROOT / "docs" / "schemas" / "survey.schema.json"
EXAMPLES_DIR = ROOT / "docs" / "examples"


def location(path) -> str:
    """Render a jsonschema error path as ``$['data']['stations'][0]``."""
    out = "$"
    for part in path:
        out += f"[{part!r}]" if isinstance(part, str) else f"[{part}]"
    return out


def gps_steps(stations):
    """Return ``(id_a, id_b, distance)`` for consecutive stations with GPS."""
    located = sorted((s for s in stations if "gps" in s), key=lambda s: s["id"])
    steps = []
    for a, b in zip(located, located[1:]):
        dx = b["gps"]["easting"] - a["gps"]["easting"]
        dy = b["gps"]["northing"] - a["gps"]["northing"]
        steps.append((a["id"], b["id"], (dx * dx + dy * dy) ** 0.5))
    return steps


def main() -> int:
    schema = json.loads(SCHEMA_PATH.read_text(encoding="utf-8"))
    try:
        Draft202012Validator.check_schema(schema)
    except SchemaError as exc:
        print(f"FAIL: invalid schema {SCHEMA_PATH.relative_to(ROOT)}: {exc.message}")
        return 1
    print(f"schema OK: {SCHEMA_PATH.relative_to(ROOT)} (draft 2020-12)")

    validator = Draft202012Validator(schema, format_checker=FormatChecker())
    examples = sorted(EXAMPLES_DIR.glob("*.json"))
    if not examples:
        print(f"FAIL: no example files found in {EXAMPLES_DIR.relative_to(ROOT)}")
        return 1

    failures = 0
    warnings = 0

    for path in examples:
        try:
            doc = json.loads(path.read_text(encoding="utf-8"))
        except json.JSONDecodeError as exc:
            print(f"FAIL {path.name}: invalid JSON: {exc}")
            failures += 1
            continue

        errors = sorted(validator.iter_errors(doc), key=lambda e: list(e.absolute_path))
        if errors:
            failures += 1
            for error in errors:
                print(f"FAIL {path.name} {location(error.absolute_path)}: {error.message}")
            continue

        stations = doc["data"]["stations"] if doc.get("method") == "sp" else []

        counts = Counter(station["id"] for station in stations)
        duplicates = sorted(station_id for station_id, count in counts.items() if count > 1)
        if duplicates:
            failures += 1
            print(f"FAIL {path.name}: duplicate station id(s): {duplicates}")
            continue

        average_errors = []
        for station in stations:
            expected = statistics.mean(r["raw_mv"] for r in station["readings"])
            actual = station["derived"]["average_mv"]
            if abs(actual - expected) > 1e-9:
                average_errors.append((station["id"], actual, expected))
        if average_errors:
            failures += 1
            for station_id, actual, expected in average_errors:
                print(
                    f"FAIL {path.name}: station {station_id} "
                    f"derived.average_mv={actual} but mean(readings)={expected}"
                )
            continue

        gps_count = sum(1 for station in stations if "gps" in station)
        print(
            f"VALID: {path.name}  stations={len(stations)} gps={gps_count} "
            f"averages_recomputed={len(stations)}"
        )

        steps = gps_steps(stations)
        if len(steps) >= 2:
            median = statistics.median(step for _, _, step in steps)
            if median > 0:
                for id_a, id_b, step in steps:
                    deviation = abs(step - median) / median
                    if deviation > 0.5:
                        warnings += 1
                        print(
                            f"WARN {path.name}: GPS step {id_a}->{id_b} = {step:.2f} m "
                            f"deviates {deviation:.0%} from median {median:.2f} m"
                        )

    if failures:
        print(f"FAILED: {failures} of {len(examples)} example(s) invalid")
        return 1

    suffix = f" ({warnings} warning(s))" if warnings else ""
    print(f"OK: {len(examples)} example(s) valid{suffix}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
