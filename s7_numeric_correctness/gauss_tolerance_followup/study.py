#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Measure accuracy and work with fixed F64 Gauss graphs and varied tolerances."""

import argparse
from collections import Counter
from fractions import Fraction
import gzip
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys

from flint import arb, ctx, fmpq
import numpy as np

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent / "separatrix_followup"))

from cost import collect, publication_rows, timing_summary
from precision import MaximumError
from solve import analytic_motion, odd_pi_band, rational
from stage_reference import filename
from models import pendulum
from reference import ball_reference
from run import read, write_json


def read_reference(path):
    with gzip.open(path, "rt", encoding="utf-8") as trace:
        for index, line in enumerate(trace):
            row, q, v, s, c = line.rstrip("\n").split("\t")
            if int(row) != index:
                raise ValueError(f"Nonconsecutive discrete reference sample in {path}")
            yield arb(q), arb(v), arb(s), arb(c)


def reference_difference(first, second):
    with ctx.workprec(256):
        comparisons = [MaximumError() for _ in range(4)]
        for left, right in zip(read_reference(first), read_reference(second), strict=True):
            for i, (a, b) in enumerate(zip(left, right, strict=True)):
                comparisons[i].add(a, b)
        return [float(result.upper) for result in comparisons]


def analytic_angles(delta, rate, duration):
    with ctx.workprec(160):
        evaluate = ball_reference(pendulum(delta))
        return [evaluate(arb(fmpq(n, rate)))[0] for n in range(duration * rate + 1)]


def score(root, record, model, analytic, discrete, plan):
    analytic_error = MaximumError()
    discrete_error = MaximumError()
    trajectory = hashlib.sha256()
    iterations = Counter()
    normalized_residuals = []
    previous_newton = previous_band = positive_bands = negative_bands = unresolved = 0
    endpoint = None
    exact_regime = analytic_motion(model, plan["duration"])
    with ctx.workprec(160):
        pi = arb.pi()
        target = rational(Fraction(plan["angle_accuracy_target_rad"]))
        for observed in publication_rows(root, record, model):
            if "n" not in observed:
                terminal = observed
                continue
            n = observed["n"]
            values = observed["values"]
            endpoint = values
            trajectory.update((":".join(values) + "\n").encode())
            angle = arb(float.fromhex(values[0]))
            analytic_error.add(angle, analytic[n])
            discrete_error.add(angle, discrete[n])
            cumulative = observed["gauss_newton_total"]
            if cumulative < previous_newton:
                raise ValueError("Newton counter decreased in a single trace")
            iterations[cumulative - previous_newton] += 1
            previous_newton = cumulative
            normalized_residuals.append(observed["gauss_residual"])
            band = odd_pi_band(angle, pi)
            if band is None:
                unresolved += 1
            elif previous_band is not None:
                positive_bands += max(band - previous_band, 0)
                negative_bands += max(previous_band - band, 0)
            previous_band = band
        status = terminal["status"]
        expected_codes = {"complete": 0, "step_failed": 4, "validation_rejected": 3}
        if record["returncode"] != expected_codes.get(status):
            raise RuntimeError(f"Unexpected trace status {status!r}: {record}")
        counts = [positive_bands, negative_bands]
        expected_counts = exact_regime["expected_positive_negative_counts"]
        classification = "unscored"
        if status == "complete":
            if unresolved:
                classification = "inconclusive"
            elif counts != expected_counts or analytic_error.lower > target:
                classification = "fail"
            elif analytic_error.upper <= target:
                classification = "pass"
            else:
                classification = "inconclusive"
        observed_count = analytic_error.count
        values = {
            **record, "status": status, "classification": classification,
            "newton_iterations": previous_newton,
            "publications": observed_count, "endpoint": endpoint,
            "steps_by_newton_iterations": dict(iterations),
            "zero_newton_fraction": iterations[0] / observed_count if observed_count else None,
            "sampled_band_counts": counts,
            "expected_sampled_band_counts": expected_counts,
            "ambiguous_band_samples": unresolved,
            "trajectory_sha256": trajectory.hexdigest(),
            "terminal": terminal,
        }
        if observed_count:
            values.update(
                analytic_angle_error=analytic_error.record(record["rate"]),
                discrete_angle_error_estimate_rad=float(discrete_error.upper),
                max_normalized_residual=max(normalized_residuals),
                median_normalized_residual=float(np.median(normalized_residuals)),
            )
        if status == "complete" and terminal["newton_iterations"] != previous_newton:
            raise ValueError("Terminal Newton counter differs from the last sampled counter")
    return values


def scan(plan, builds, references, out):
    rows, controls, reference_checks = [], [], []
    for delta in plan["deltas"]:
        for rate in plan["rates"]:
            model = pendulum(delta, lifted=True)
            duration = plan["duration"]
            primary = references / filename(delta, rate, 55, True)
            with ctx.workprec(160):
                discrete = [point[0] for point in read_reference(primary)]
            analytic = analytic_angles(delta, rate, duration)
            if len(discrete) != len(analytic):
                raise ValueError(f"Reference length mismatch at {rate} Hz")
            if rate == max(plan["rates"]):
                refined = references / filename(delta, rate, 75, True)
                check = {"delta": delta, "rate": rate,
                         "step_hex": (1 / rate).hex(),
                         "max_state_difference_55_vs_75_digits": reference_difference(primary, refined)}
                if delta == plan["deltas"][0]:
                    exact = references / filename(delta, rate, 55, False)
                    check["max_state_difference_stored_vs_exact_tableau"] = reference_difference(primary, exact)
                reference_checks.append(check)
            original_root = out / "original-build"
            original = collect(builds / "original-build/trace", model, "gauss", rate, duration, original_root)
            control = score(original_root, original, model, analytic, discrete, plan)
            for variant in plan["variants"]:
                name = variant["id"]
                variant_root = out / name
                run = collect(builds / name / "trace", model, "gauss", rate, duration, variant_root)
                result = score(variant_root, run, model, analytic, discrete, plan)
                if result["input_sha256"] != control["input_sha256"]:
                    raise ArithmeticError(f"The diagram changed between solver variants at {delta:+g}, {rate} Hz")
                if name == "production":
                    match = (result["trajectory_sha256"] == control["trajectory_sha256"]
                             and result["newton_iterations"] == control["newton_iterations"]
                             and result["status"] == control["status"])
                    if not match:
                        raise ArithmeticError(f"Recompiled production control diverged at {delta:+g}, {rate} Hz")
                    controls.append({"rate": rate, "delta": delta, "bit_identical": match,
                                     "trajectory_sha256": control["trajectory_sha256"]})
                rows.append({**result, "variant": name})
                print(f'{delta:+g} {rate} Hz {name}: {result["status"]}, {result.get("discrete_angle_error_estimate_rad")}',
                      flush=True)
            write_json(out / "accuracy.json", {"rows": rows, "original_build_checks": controls,
                                               "reference_checks": reference_checks})


def measure(plan, builds, out, cpu):
    rows = [row for row in read(out / "accuracy.json")["rows"] if row["status"] == "complete"]
    if cpu is not None:
        os.sched_setaffinity(0, {cpu})
    config = plan["timing"]
    repetitions, warmups = config["repetitions"], config["warmups"]
    if repetitions < 7 or warmups < 1:
        raise ValueError("Timing requires at least seven repetitions and one warm-up")
    runs = { (row["variant"], row["delta"], row["rate"]): [] for row in rows}
    for repetition in range(repetitions):
        for row in rows if repetition % 2 == 0 else reversed(rows):
            variant_root = out / row["variant"]
            measured = json.loads(subprocess.check_output([
                builds / row["variant"] / "trace", variant_root / row["diagram"],
                variant_root / row["probes"], str(row["publication_count"]), "--benchmark",
                str(warmups if repetition == 0 else 0), "1"
            ], text=True, timeout=180))
            if (measured["status"] != "benchmark_complete" or len(measured["runs"]) != 1
                or measured["publications"] != row["publication_count"]):
                raise RuntimeError("Unexpected benchmark transcript")
            run = measured["runs"][0]
            if run["endpoint"] != row["endpoint"] or run["newton_iterations"] != row["newton_iterations"]:
                raise ArithmeticError("Timed run disagrees with the scored endpoint or Newton count")
            runs[(row["variant"], row["delta"], row["rate"])].append(run)
    timetables = []
    for key, durations in runs.items():
        name, delta, rate = key
        row = {"variant": name, "delta": delta, "rate": rate,
               "pinned_cpu": cpu, "warmups": warmups, "repetitions": repetitions,
               "stepping_time": timing_summary([r["stepping_ns"] for r in durations]), "runs": durations}
        timetables.append(row)
        print(f'{delta:+g} {rate} Hz {name}: {row["stepping_time"]["median_ns"]/1e6:.4f} ms', flush=True)
    write_json(out / "timing.json", timetables)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("mode", choices=("scan", "measure"))
    parser.add_argument("--plan", type=Path, default=HERE / "plan.json")
    parser.add_argument("--out", type=Path, default=HERE.parent / "out/gauss-tolerance-followup")
    parser.add_argument("--cpu", type=int)
    args = parser.parse_args()
    plan = read(args.plan)
    out = args.out.resolve()
    if args.mode == "scan":
        scan(plan, out / "builds", out / "reference", out)
    else:
        measure(plan, out / "builds", out, args.cpu if args.cpu is not None else plan["timing"]["cpu"])


if __name__ == "__main__":
    main()
