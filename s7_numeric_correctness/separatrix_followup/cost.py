#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Certify equal-accuracy candidates and measure their native S7 stepping cost."""

import argparse
from fractions import Fraction
import json
import os
from pathlib import Path
import statistics
import subprocess
import sys

from flint import arb, ctx, fmpq

from solve import HERE, RESEARCH, analytic_motion, odd_pi_band, pair_bounds
from models import document, pendulum
from reference import ball_reference, rational
from run import read, sha, ticks, write_json


def collect(binary, model, method, rate, duration, out):
    label = f"{model.variant}-{method}-{rate}hz"
    files = out / "inputs"
    diagram, probes = (files / (label + suffix) for suffix in (".s7diagram", ".probes.json"))
    doc = document(model, method, rate, duration)
    write_json(diagram, doc)
    write_json(probes, {"probes": doc["probes"]})
    count = rate * duration + 1
    raw = out / "raw" / f"{label}.jsonl"
    raw.parent.mkdir(parents=True, exist_ok=True)
    temporary = raw.with_suffix(".new")
    with temporary.open("w") as target:
        result = subprocess.run([binary, diagram, probes, str(count)], stdout=target,
                                stderr=subprocess.PIPE, text=True, timeout=180, check=False)
    temporary.replace(raw)
    record = {
        "id": label, "method": method, "rate": rate,
        "publication_count": count, "input_sha256": sha(diagram.read_bytes()),
        "diagram": str(diagram.relative_to(out)), "probes": str(probes.relative_to(out)),
        "trace": str(raw.relative_to(out)), "returncode": result.returncode,
        "stderr": result.stderr,
    }
    if model.case == "pendulum":
        record["delta"] = float(model.variant)
    return record


def publication_rows(out, record, model):
    with (out / record["trace"]).open() as file:
        header = json.loads(next(file))
        if header["status"] == "compiled":
            if header["rate"] != [record["rate"], 1]:
                raise ValueError(f"{record['id']}: unexpected clock rate {header['rate']}")
            probes = read(out / record["probes"])["probes"]
            if header["ports"] != [[p["element"], p["port"]] for p in probes]:
                raise ValueError(f"{record['id']}: probe port mismatch")
            doc = read(out / record["diagram"])
            if header["resolved_schema"] != doc["schema"]:
                raise ValueError(f"{record['id']}: resolved schema differs")
        else:
            yield header
        count = 0
        for line in file:
            row = json.loads(line)
            if "n" in row:
                if (row["n"], row["step"], row["model_ns"]) != (count, count + 1, ticks(count + 1, record["rate"])):
                    raise ValueError(f"{record['id']}: inconsistent publication at row {count}")
                if count == 0 and tuple(float.fromhex(v) for v in row["values"]) != model.initial:
                    raise ValueError(f"{record['id']}: initial publication mismatch")
                count += 1
            elif row["status"] == "complete" and count != record["publication_count"]:
                raise ValueError(f"{record['id']}: incomplete successful trace")
            yield row


def score_candidate(model, record, out, target, required_counts):
    rate = record["rate"]
    positive = negative = ambiguous = count = 0
    prior_band = 0
    failure = None
    last_publication = None
    with ctx.workprec(160):
        cutoff = rational(target)
        evaluate = ball_reference(model)
        pi = arb.pi()
        lower = upper = arb(0)
        for row in publication_rows(out, record, model):
            if "n" not in row:
                terminal = row
                continue
            count += 1
            last_publication = row
            n = row["n"]
            angle = arb(float.fromhex(row["values"][0]))
            band = odd_pi_band(angle, pi)
            if band is None:
                ambiguous += 1
            elif prior_band is not None:
                positive += max(band - prior_band, 0)
                negative += max(prior_band - band, 0)
            prior_band = band
            if failure is None:
                expected = evaluate(arb(fmpq(n, rate)))[0]
                error = abs(angle - expected)
                lower = max(lower, error.lower())
                upper = max(upper, error.upper())
                if lower > cutoff:
                    failure = n
        status = terminal["status"]
        expected_code = {"complete": 0, "validation_rejected": 3, "step_failed": 4}
        if record["returncode"] != expected_code.get(status):
            raise ValueError(f"Unexpected trace status {status!r}: {record}")
        result = dict(record, status=status, publications=count,
                      sampled_band_counts=[positive, negative], ambiguous_band_samples=ambiguous)
        if status != "complete":
            return dict(result, accuracy="unscored", failure=terminal)
        result["endpoint"] = last_publication["values"]
        result["scored_samples"] = count if failure is None else failure + 1
        result["certified_angle_error_lower_rad"] = pair_bounds(lower)[0]
        result["angle_target_witness_sample"] = failure
        if failure is None:
            result["certified_angle_error_upper_rad"] = pair_bounds(upper)[1]
        wrong_band_counts = required_counts is not None and not ambiguous and [positive, negative] != required_counts
        if failure is not None or wrong_band_counts:
            result["accuracy"] = "fail"
        elif (required_counts is not None and ambiguous) or not upper <= cutoff:
            result["accuracy"] = "inconclusive"
        else:
            result["accuracy"] = "pass"
        return result


def scan(binary, plan, out):
    out.mkdir(parents=True, exist_ok=True)
    target = Fraction(plan["max_angle_error_rad"])
    candidates, selected = [], []
    for delta in plan["deltas"]:
        required = None
        if plan["require_equal_directional_band_counts"]:
            required = analytic_motion(pendulum(delta), plan["duration"])["expected_positive_negative_counts"]
        for method, rates in (("trap", plan["direct_trapezoid_rates"]), ("gauss", plan["lifted_gauss_rates"])):
            model = pendulum(delta, lifted=method == "gauss")
            for rate in rates:
                record = collect(binary, model, method, rate, plan["duration"], out)
                score = score_candidate(model, record, out, target, required)
                candidates.append(score)
                if score["accuracy"] == "pass":
                    selected.append(score)
                write_json(out / "accuracy-scan.json", {"candidates": candidates, "selected": selected})
                print(f'{score["id"]}: {score["status"]}, {score["accuracy"]}', flush=True)
                if score["accuracy"] == "pass":
                    break
    return selected


def timing_summary(values):
    return {"min_ns": min(values), "median_ns": statistics.median(values), "max_ns": max(values)}


def measure(binary, selected, out, warmups, repetitions, cpu):
    if repetitions < 7 or warmups < 1:
        raise ValueError("Expected at least seven measurements after a warm-up")
    if cpu is not None:
        os.sched_setaffinity(0, {cpu})
    # Interleave configurations to avoid timing all runs for a method in
    # one temperature/frequency regime. Each measurement starts fresh.
    timings = {r["id"]: [] for r in selected}
    for repetition in range(repetitions):
        for candidate in (selected if repetition % 2 == 0 else reversed(selected)):
            filename = out / candidate["diagram"]
            probe_file = out / candidate["probes"]
            result = subprocess.run(
                [binary, filename, probe_file, str(candidate["publication_count"]),
                 "--benchmark", str(warmups if repetition == 0 else 0), "1"],
                capture_output=True, text=True, check=True, timeout=180,
            )
            batch = json.loads(result.stdout)
            if (batch["status"] != "benchmark_complete"
                or batch["publications"] != candidate["publication_count"]
                or len(batch["runs"]) != 1):
                raise ValueError(f"Unexpected timing output for {candidate['id']}")
            run = batch["runs"][0]
            if run["endpoint"] != candidate["endpoint"]:
                raise ValueError(f"Timing path changed the accepted endpoint for {candidate['id']}")
            timings[candidate["id"]].append(run)
    data = [
        {**record, "pinned_cpu": cpu, "warmup_runs": warmups, "repetitions": repetitions,
         "timing": timing_summary([r["stepping_ns"] for r in timings[record["id"]]]),
         "compile_timing": timing_summary([r["compile_ns"] for r in timings[record["id"]]]),
         "measurements": timings[record["id"]]}
        for record in selected
    ]
    write_json(out / "timing.json", data)
    for row in data:
        print(f'{row["id"]}: {row["timing"]["median_ns"]/1e6:.4f} ms median', flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("mode", choices=("scan", "measure"))
    parser.add_argument("--trace", type=Path, default=RESEARCH.parent / "s7l2/build-numeric-research/s7-research-trace")
    parser.add_argument("--out", type=Path, default=RESEARCH / "out/separatrix-followup/cost")
    parser.add_argument("--plan", type=Path, default=HERE / "plan.json")
    parser.add_argument("--cpu", type=int)
    args = parser.parse_args()
    plan = read(args.plan)["cost"]
    if args.mode == "scan":
        scan(args.trace.resolve(), plan, args.out)
    else:
        selected = read(args.out / "accuracy-scan.json")["selected"]
        if not selected:
            parser.error("the accuracy scan produced no eligible candidates")
        measure(args.trace.resolve(), selected, args.out, plan["warmups"], plan["repetitions"], args.cpu)


if __name__ == "__main__":
    main()
