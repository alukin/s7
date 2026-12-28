#!/usr/bin/env python3
# SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
# SPDX-License-Identifier: LGPL-3.0-or-later

import argparse
import json
from pathlib import Path
import subprocess
import xml.etree.ElementTree as ET


MATRIX = Path(__file__).resolve().parents[2] / "docs/F128_COVERAGE.json"
NUMERIC_MODES = {"Resampler": {"order": range(3)}}
STATES = {"pending", "gap", "verified", "fixed"}


def declared_modes(name, declaration):
    modes = {"default"}
    for parameter, spec in declaration["parameters"].items():
        choices = spec.get("options", ())
        if spec["type"] == "bool":
            choices = ("false", "true")
        elif parameter in NUMERIC_MODES.get(name, {}):
            choices = NUMERIC_MODES[name][parameter]
        modes.update(f"{parameter}={choice}" for choice in choices)
    return sorted(modes)


def refresh(old, live):
    # Existing reviews apply to the exact declaration that was reviewed.
    # Refresh puts changed declarations back in the review queue.
    result = {}
    for name, declaration in sorted(live.items()):
        previous = old.get(name, {})
        modes = previous.get("modes", {}) if previous.get("registry") == declaration else {}
        modes = modes | {mode: {"status": "pending"} for mode in declared_modes(name, declaration) if mode not in modes}
        result[name] = {"registry": declaration, "modes": modes}
    return result


def check(matrix, live, qualify, results):
    errors = []
    for name in sorted(live.keys() - matrix.keys()):
        errors.append(f"missing element {name}")
    for name in sorted(matrix.keys() - live.keys()):
        errors.append(f"removed element {name}")
    totals = dict.fromkeys(sorted(STATES), 0)
    for name in sorted(live.keys() & matrix.keys()):
        row, declaration = matrix[name], live[name]
        if row.get("registry") != declaration:
            errors.append(f"changed declaration {name}")
        modes = row.get("modes", {})
        for mode in sorted(set(declared_modes(name, declaration)) - modes.keys()):
            errors.append(f"missing mode {name}/{mode}")
        for mode, review in sorted(modes.items()):
            status = review.get("status")
            label = f"{name}/{mode}"
            if status not in STATES:
                errors.append(f"invalid review status {label}")
                continue
            totals[status] += 1
            if status == "gap" and not review.get("internal"):
                errors.append(f"undocumented gap {label}")
            if status in {"verified", "fixed"} and not all(review.get(field) for field in ("required", "internal", "tests")):
                errors.append(f"incomplete evidence {label}")
            if status == "fixed" and not review.get("contract"):
                errors.append(f"missing fixed-width contract {label}")
            if qualify and status in {"pending", "gap"}:
                errors.append(f"{status} {label}")
            if qualify and status in {"verified", "fixed"}:
                for test in review.get("tests", []):
                    if not results.get(test):
                        errors.append(f"no passing CTest result for {label}: {test}")
    return errors, totals


def main():
    parser = argparse.ArgumentParser(description="Compare the 0.3.1 F128 coverage matrix with the live core registry.")
    parser.add_argument("--registry", nargs="+", required=True, help="Inventory executable, optionally preceded by its emulator")
    parser.add_argument("--matrix", type=Path, default=MATRIX)
    parser.add_argument("--ctest-report", type=Path, action="append", default=[], help="JUnit report from the candidate build")
    action = parser.add_mutually_exclusive_group()
    action.add_argument("--refresh", action="store_true", help="Refresh declarations and queue changed entries for review")
    action.add_argument("--qualify", action="store_true", help="Fail for any mode with pending evidence or a precision gap")
    args = parser.parse_args()

    live = json.loads(subprocess.check_output(args.registry, text=True, timeout=60))
    matrix = json.loads(args.matrix.read_text(encoding="utf-8")) if args.matrix.exists() else {}
    if args.refresh:
        with args.matrix.open("w", encoding="utf-8") as destination:
            destination.write("{\n")
            rows = refresh(matrix, live)
            for index, (name, row) in enumerate(rows.items(), 1):
                print(f"  {json.dumps(name)}: {json.dumps(row, sort_keys=True)}" + ("," if index < len(rows) else ""), file=destination)
            destination.write("}\n")
        matrix = rows
    results = {}
    for report in args.ctest_report:
        for case in ET.parse(report).iter("testcase"):
            results[case.attrib["name"]] = not any(case.find(tag) is not None for tag in ("failure", "error", "skipped"))
    errors, totals = check(matrix, live, args.qualify, results)
    print(f"{len(live)} live core registrations, {sum(totals.values())} mode rows")
    print(", ".join(f"{status}: {count}" for status, count in totals.items()))
    for error in errors:
        print(error)
    return bool(errors)


if __name__ == "__main__":
    raise SystemExit(main())
