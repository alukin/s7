#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Compare the experimental trapezoid runtime with the frozen pendulum traces."""

import argparse
from collections import Counter
from concurrent.futures import ThreadPoolExecutor
from fractions import Fraction
import json
import math
from pathlib import Path
import sys

from flint import ctx
import mpmath as mp

RESEARCH = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(RESEARCH))

from controls import model_from
from fault import high_precision_roots
from reference import bounds, rational, scored_grid
from run import metrics, read, sha, trace_native, validate_publications, write_json


def replay(binary, original_dir, out_dir, original, matched_baseline=None):
    name = original["id"]
    diagram = original_dir / "inputs" / f"{name}.s7diagram"
    probes = diagram.with_suffix(".probes.json")
    if sha(diagram.read_bytes()) != original["input_sha256"]:
        raise ValueError(f"{name}: the original diagram changed")
    raw = out_dir / "raw" / f"{name}.jsonl"
    header, trace, terminal = trace_native(binary, diagram, probes, original["expected_publications"], raw)
    if matched_baseline is None:
        reference = [row for row in map(json.loads, (original_dir / original["raw"]).read_text().splitlines())
                     if "n" in row]
        old_status = original["status"]
        old_metrics = original.get("metrics")
    else:
        baseline_raw = out_dir / "baseline" / f"{name}.jsonl"
        old_header, reference, old_terminal = trace_native(
            matched_baseline, diagram, probes, original["expected_publications"], baseline_raw)
        if old_header["status"] == "compiled" and old_header["rate"] != [original["rate"], 1]:
            raise ValueError(f"{name}: the matched baseline used a different rate")
        old_status = old_terminal["status"]
        old_metrics = None
    boundary_keys = ("values", "step", "model_ns")
    first_difference = next((i for i, (new, old) in enumerate(zip(trace, reference))
                             if any(new[key] != old[key] for key in boundary_keys)), None)
    result = {
        "id": name,
        "method": original["method"],
        "input_sha256": original["input_sha256"],
        "raw_sha256": sha(raw.read_bytes()),
        "raw": str(raw.relative_to(out_dir)),
        "old_status": old_status,
        "new_status": terminal["status"],
        "old_publications": len(reference),
        "new_publications": len(trace),
        "first_changed_shared_publication": first_difference,
        "old_metrics": old_metrics,
        "terminal": terminal,
    }
    if header["status"] == "compiled" and header["rate"] != [original["rate"], 1]:
        raise ValueError(f"{name}: the resolved rate changed")
    if matched_baseline is not None:
        if first_difference is not None or len(trace) < len(reference):
            raise ValueError(f"{name}: a shared publication changed or was lost")
        if old_status != terminal["status"] and (old_status, terminal["status"]) != ("step_failed", "complete"):
            raise ValueError(f"{name}: unexpected status transition {old_status} -> {terminal['status']}")
    return result, trace


def measure(binary, baseline, output, jobs, matched_baseline=None):
    swept = [row for row in read(baseline / "sweep-summary.json") if row["model"]["case"] == "pendulum"]
    sensitivity = read(baseline / "c02-summary.json")
    groups = ((swept, "pendulum"), (sensitivity, "sensitivity"))
    with ThreadPoolExecutor(max_workers=jobs) as pool:
        for originals, group in groups:
            pairs = pool.map(lambda row: replay(binary, baseline, output, row, matched_baseline), originals)
            summary = []
            for original, (row, trace) in zip(originals, pairs, strict=True):
                if trace:
                    model = model_from(original.get("realized_model", original["model"]))
                    rate = original["rate"]
                    states = validate_publications(model, trace, rate, len(trace))
                    if row["new_status"] == "complete":
                        if len(trace) != original["expected_publications"]:
                            raise ValueError(f"{row['id']}: incomplete successful replay")
                        if row["old_status"] == "complete" and row["first_changed_shared_publication"] is None:
                            row["new_metrics"] = row["old_metrics"]
                        else:
                            row["new_metrics"] = metrics(model, states, scored_grid(model, rate, len(trace)), rate)
                summary.append(row)
            write_json(output / f"{group}.json", summary)
            print(group, Counter((row["old_status"], row["new_status"]) for row in summary), flush=True)


def minimal_fixture(binary, baseline_binary, output):
    diagram = RESEARCH / "fixtures" / "trapezoid_fault.s7diagram"
    probes = diagram.with_suffix(".probes.json")
    _, old_values, old_done = trace_native(baseline_binary, diagram, probes, 2,
                                         output / "raw" / "trapezoid_fault_baseline.jsonl")
    if old_values or old_done["status"] != "step_failed" or old_done["completed_step"] != 0:
        raise ValueError(f"Baseline fixture did not fail on its first transition: {old_done}")
    if old_done["after_retry_step"] != 0 or old_done["restored"] != old_done["after_retry"]:
        raise ValueError(f"Baseline fixture changed its publications or step count on retry: {old_done}")

    _, values, done = trace_native(binary, diagram, probes, 2,
                                  output / "raw" / "trapezoid_fault.jsonl")
    if done["status"] != "complete" or len(values) != 2:
        raise ValueError(f"Candidate did not publish the recovered first transition: {done}")
    base, endpoint = (tuple(float.fromhex(x) for x in row["values"][:2]) for row in values)
    roots = high_precision_roots(base, 10)
    with ctx.workprec(160):
        q0, v0 = map(rational, base)
        q1, v1 = map(rational, endpoint)
        half = rational(0.05)
        residual_bounds = [bounds(q1 - q0 - half * (v0 + v1)),
                           bounds(v1 - v0 + half * (q0.sin() + q1.sin()))]
    scales = [max(abs(Fraction(x)), abs(Fraction(y))) for x, y in zip(base, endpoint, strict=True)]
    upper = [max(map(abs, interval)) for interval in residual_bounds]
    if any(error > Fraction(8, 2**52) * scale for error, scale in zip(upper, scales, strict=True)):
        raise ValueError("Arb did not certify the existing componentwise residual tolerance")
    with mp.workdps(95):
        q0, v0 = map(mp.mpf, base)
        q1, v1 = map(mp.mpf, endpoint)
        half = mp.mpf(0.05)
        residuals = (q1 - q0 - half * (v0 + v1), v1 - v0 + half * (mp.sin(q0) + mp.sin(q1)))
        relative = 8 * mp.mpf(2)**-52
        scaled = tuple(abs(r) / max(abs(x), abs(y)) for r, x, y in
                       zip(residuals, (q0, v0), (q1, v1), strict=True))
        if any(value > relative for value in scaled):
            raise ValueError(f"Recovered endpoint violates high-precision residual test: {scaled}")
        absolute = tuple(abs(x - mp.mpf(y)) for x, y in zip((q1, v1), roots["independent_root"], strict=True))
        reference = {
            **roots,
            "base": list(map(float.hex, base)),
            "published_endpoint": list(map(float.hex, endpoint)),
            "absolute_error_to_root": [mp.nstr(x, 20) for x in absolute],
            "scaled_equation_residuals": [mp.nstr(x, 20) for x in scaled],
            "acceptance_threshold": mp.nstr(relative, 20),
            "endpoint_matches_rounded_root": list(map(float.hex, endpoint)) == roots["round_to_f64"],
            "arb_equation_residual_intervals": [[str(x) for x in interval] for interval in residual_bounds],
            "certified_endpoint_inf_norm_error_upper": str(max(upper) / (1 - Fraction(0.05))),
        }

    shifted = read(diagram)
    velocity = next(state for state in shifted["schema"]["elements"] if state["id"] == "v")
    neighbor = math.nextafter(velocity["params"]["initial_value"], 0.0)
    velocity["params"]["initial_value"] = neighbor
    nearby = output / "trapezoid_fault_neighbor.s7diagram"
    write_json(nearby, shifted)
    adjacent = {}
    for label, executable in (("baseline", baseline_binary), ("prototype", binary)):
        _, rows, terminal = trace_native(executable, nearby, probes, 2,
                                        output / "raw" / f"trapezoid_fault_neighbor_{label}.jsonl")
        if terminal["status"] != "complete" or len(rows) != 2 or float.fromhex(rows[0]["values"][1]) != neighbor:
            raise ValueError(f"The one-ULP neighbor did not publish its two expected samples: {terminal}")
        adjacent[label] = [row["values"] for row in rows]
    if adjacent["baseline"] != adjacent["prototype"]:
        raise ValueError("The prototype changed the publications of the passing neighbor")
    reference.update({"baseline_boundary": old_done, "neighbor_velocity": neighbor.hex(),
                      "neighbor_publications": adjacent["baseline"]})
    write_json(output / "minimal-fixture.json", reference)
    if not reference["endpoint_matches_rounded_root"]:
        raise ValueError("The recovered midpoint did not match the rounded independent endpoint")
    print("Minimal fixture published the residual-checked endpoint.", flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--trace", type=Path, required=True, help="trace executable linked to the candidate")
    parser.add_argument("--baseline-trace", type=Path,
                        default=RESEARCH.parent / "s7l2/build-numeric-research/s7-research-trace")
    parser.add_argument("--baseline", type=Path, default=RESEARCH / "out")
    parser.add_argument("--matched", action="store_true",
                        help="rerun all cases on --baseline-trace and enforce identical shared publications")
    parser.add_argument("--out", type=Path, required=True)
    parser.add_argument("--jobs", type=int, default=4)
    args = parser.parse_args()
    if args.jobs < 1:
        parser.error("--jobs must be positive")
    minimal_fixture(args.trace.resolve(), args.baseline_trace.resolve(), args.out)
    measure(args.trace.resolve(), args.baseline, args.out, args.jobs,
            args.baseline_trace.resolve() if args.matched else None)


if __name__ == "__main__":
    main()
