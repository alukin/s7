# SPDX-License-Identifier: GPL-3.0-or-later
"""Compare deployed S7 methods and independent native controls against analytic solutions."""

import argparse
from concurrent.futures import ProcessPoolExecutor
from fractions import Fraction
import hashlib
import json
import math
import os
from pathlib import Path
import struct
import subprocess
import sys

from flint import arb, ctx, fmpq

HERE = Path(__file__).resolve().parent
RESEARCH = HERE.parent
sys.path[:0] = [str(RESEARCH), str(RESEARCH/"nonlinear_accuracy_followup"), str(RESEARCH/"separatrix_followup")]

from certificate import compare, odd_pi_band, verdict
from controls import native, native_command
from cost import collect, timing_summary
from models import Model, pendulum
from observables import Duffing, Maximum, Stuart, reference_grid
from reference import ball_reference
from run import read, sha, write_json
from study import load_trace


def model_for(case, method):
    if case["family"] == "pendulum":
        return pendulum(case["delta"], lifted=method.endswith("-lifted"))
    parameters = (float(case["a"]), math.tau) if case["family"] == "stuart" else ()
    return Model(case["family"], case["id"], tuple(map(float, case["initial"])), parameters)


def method_name(label):
    return label.split("-")[1]


def scoring_model(case):
    return model_for(case, "native-rk4-direct")


def pendulum_scores(states, reference, stride, expected_bands):
    angle_error, velocity_error = Maximum(), Maximum()
    pi = arb.pi()
    counts = [0, 0]
    previous = None
    for n, point in enumerate(states):
        angle, velocity = map(arb, point[:2])
        q, v = reference[n*stride]
        angle_error.add(angle-q)
        velocity_error.add(velocity-v)
        band = odd_pi_band(angle, pi)
        if previous is not None:
            counts[0] += max(0, band-previous)
            counts[1] += max(0, previous-band)
        previous = band
    return {"angle_rad": angle_error.record(), "velocity": velocity_error.record(),
            "reference_band_counts": expected_bands, "band_counts": counts, "observable_issues": []}


def controlling(case):
    return {
        "duffing": ("amplitude_normalized_position", "phase_rad"),
        "stuart": ("radius", "phase_rad"),
        "pendulum": ("angle_rad",),
    }[case["family"]]


def joint_interval(case, measurement):
    confidence = [tuple(map(Fraction, measurement[key]["interval"])) for key in controlling(case)]
    return tuple(max(values) for values in zip(*confidence, strict=True))


def classification(case, measurement):
    if measurement is None:
        return dict.fromkeys(case["targets"], "incomplete")
    if measurement["observable_issues"]:
        return dict.fromkeys(case["targets"], "inconclusive")
    if case["family"] == "pendulum" and measurement["band_counts"] != measurement["reference_band_counts"]:
        return dict.fromkeys(case["targets"], "wrong_regime")
    interval = joint_interval(case, measurement)
    return {target: verdict(interval, Fraction(target)) for target in case["targets"]}


def score_trace(case, model, states, reference, rate, stride, expected):
    if case["family"] == "pendulum":
        return pendulum_scores(states, reference, stride, expected)
    if case["family"] == "duffing":
        scorer = Duffing(model, reference, rate, stride, case["horizon"])
    else:
        scorer = Stuart(model, reference, rate, stride, 8)
    for n, point in enumerate(states):
        scorer.push(n, tuple(map(arb, point)))
    return scorer.report()


def state_digest(states):
    digest = hashlib.sha256()
    for sample in states:
        digest.update(struct.pack(f">{len(sample)}d", *sample))
    return digest.hexdigest()


def capture(build, out, case, rate, label):
    model = model_for(case, label)
    method = method_name(label)
    horizon = case["horizon"]
    count = rate*horizon+1
    folder = out/"traces"/case["id"]/label
    folder.mkdir(parents=True, exist_ok=True)
    if label.startswith("s7-"):
        record = collect(build/"s7-research-trace", model, method, rate, horizon, folder)
        states, record = load_trace(folder, record, model)
    else:
        record, states = native(build/"s7-research-control", model, method, rate, count, folder/f"{rate}.txt")
    job = {"label": label, "case": case["id"], "rate": rate, "horizon": horizon, "publication_count": count,
           "status": record["status"], "publications": record["publications"],
           "record": record, "endpoint": None}
    if record["status"] != "complete":
        return job, None
    if len(states) != count:
        raise ValueError("Successful simulation has an incomplete trace")
    job["endpoint"] = [float(value).hex() for value in states[-1]]
    job["states_sha256"] = state_digest(states)
    return job, states


def scan_case(plan, case, build, out):
    labels = plan["methods"]["pendulum" if case["family"] == "pendulum" else "polynomial"]
    base = scoring_model(case)
    highest = max(plan["rates_hz"])
    results = []
    with ctx.workprec(plan["precision_bits"]):
        if case["family"] == "pendulum":
            evaluate = ball_reference(base)
            reference = [evaluate(arb(fmpq(n, highest))) for n in range(highest*case["horizon"]+1)]
            pi = arb.pi()
            ref_bands = [odd_pi_band(row[0], pi) for row in reference]
        else:
            reference = reference_grid(base, highest, case["horizon"])
        for rate in plan["rates_hz"]:
            stride, remainder = divmod(highest, rate)
            if remainder:
                raise ValueError("The finest reference grid must contain each requested grid")
            expected = None
            if case["family"] == "pendulum":
                bands = ref_bands[::stride]
                jumps = [b-a for a, b in zip(bands, bands[1:])]
                expected = [sum(max(0, jump) for jump in jumps), sum(max(0, -jump) for jump in jumps)]
            known = {}
            for label in labels:
                row, states = capture(build, out, case, rate, label)
                measurement = None
                if states is not None:
                    digest = row["states_sha256"]
                    if digest not in known:
                        known[digest] = score_trace(case, base, states, reference, rate, stride, expected)
                    measurement = known[digest]
                row["measurement"] = measurement
                row["classification"] = classification(case, measurement)
                results.append(row)
    print(f'{case["id"]}: {len(results)} runs, {sum(r["status"] == "complete" for r in results)} complete', flush=True)
    return results


def scans(plan, build, out, jobs):
    with ProcessPoolExecutor(max_workers=jobs) as pool:
        work = [pool.submit(scan_case, plan, case, build, out) for case in plan["cases"]]
        rows = [entry for task in work for entry in task.result()]
    write_json(out/"accuracy.json", rows)


def run_key(row):
    return row["case"], row["rate"], row["label"]


def benchmark_one(build, out, row, case, repetitions, warmups):
    folder = out/"traces"/row["case"]/row["label"]
    if row["label"].startswith("s7-"):
        record = row["record"]
        args = [build/"s7-research-trace", folder/record["diagram"], folder/record["probes"],
                str(row["publication_count"]), "--benchmark", str(warmups), str(repetitions)]
        data = json.loads(subprocess.check_output(args, text=True, timeout=180))
        if data["status"] != "benchmark_complete" or data["publications"] != row["publication_count"]:
            raise RuntimeError("Unexpected S7 benchmark status")
        runs = data["runs"]
        original = row["record"]["terminal"]
        for run in runs:
            run["endpoint"] = [float.fromhex(hex_value).hex() for hex_value in run["endpoint"]]
            if run["derivative_vectors"] != original["derivative_vectors"] or run["newton_iterations"] != original["newton_iterations"]:
                raise ValueError("Timed S7 work differs from the scored run")
    else:
        model = model_for(case, row["label"])
        args = native_command(build/"s7-research-control", model, method_name(row["label"]),
                              row["rate"], row["publication_count"])
        args += ["--benchmark", str(warmups), str(repetitions)]
        output = subprocess.check_output(args, text=True, timeout=180)
        runs = []
        for line in output.splitlines():
            status, nsec, derivatives, solves, *states = line.split()
            size = len(model.initial)
            if status != "bench" or len(states) != 2*size:
                raise RuntimeError("Unexpected native benchmark status or endpoint shape")
            run = {"stepping_ns": int(nsec), "derivative_vectors": int(derivatives), "linear_solves": int(solves),
                   "endpoint": [float.fromhex(value).hex() for value in states[:size]]}
            if run["derivative_vectors"] != row["record"]["derivative_vectors"] or run["linear_solves"] != row["record"]["linear_solves"]:
                raise ValueError("Timed native work differs from the scored run")
            runs.append(run)
    if len(runs) != repetitions or any(run["endpoint"] != row["endpoint"] for run in runs):
        raise ArithmeticError(f"The benchmark changed the observed endpoint for {run_key(row)}")
    return runs


def timings(plan, build, out, cpu):
    os.sched_setaffinity(0, {cpu})
    cases = {r["id"]: r for r in plan["cases"]}
    rows = [r for r in read(out/"accuracy.json") if r["status"] == "complete"]
    samples = {run_key(row): [] for row in rows}
    timing = plan["timing"]
    for group, repetitions, warmups in ((rows, 4, timing["first_pass_warmups"]),
                                         (reversed(rows), timing["repetitions"]-4, timing["reverse_pass_warmups"])):
        for row in group:
            samples[run_key(row)].extend(benchmark_one(build, out, row, cases[row["case"]], repetitions, warmups))
    results = [{"case": case, "rate": rate, "label": label, "cpu": cpu, "runs": runs,
                "stepping_time": timing_summary([r["stepping_ns"] for r in runs])}
               for (case, rate, label), runs in samples.items()]
    write_json(out/"timing.json", results)
    print(f"Timed {len(results)} completed configurations.", flush=True)


def ranked_error(case, left, right):
    if not left["measurement"] or not right["measurement"]:
        return "incomplete"
    a, b = left["measurement"], right["measurement"]
    if a["observable_issues"] or b["observable_issues"]:
        return "inconclusive"
    if case["family"] == "pendulum":
        a_ok = a["band_counts"] == a["reference_band_counts"]
        b_ok = b["band_counts"] == b["reference_band_counts"]
        if a_ok != b_ok:
            return left["label"] if a_ok else right["label"]
        if not a_ok:
            return "both_wrong_regime"
    order = compare(joint_interval(case, a), joint_interval(case, b))
    return {"a": left["label"], "b": right["label"]}.get(order, order)


def selections(plan, out):
    rows = read(out/"accuracy.json")
    costs = {run_key(row): row["stepping_time"] for row in read(out/"timing.json")}
    comparisons, targets = [], []
    for case in plan["cases"]:
        group = [r for r in rows if r["case"] == case["id"]]
        for rate in plan["rates_hz"]:
            by_method = {r["label"]: r for r in group if r["rate"] == rate}
            controls = [("s7-gauss", "native-rk4"), ("s7-gauss", "native-gauss"), ("s7-trap", "native-trap")]
            if case["family"] == "pendulum":
                controls = [("s7-gauss-lifted", "native-rk4-lifted"), ("s7-gauss-lifted", "native-rk4-direct"),
                            ("s7-gauss-lifted", "native-gauss-lifted"), ("native-gauss-direct", "native-rk4-direct"),
                            ("s7-trap-direct", "native-trap-direct")]
            for a, b in controls:
                left, right = by_method[a], by_method[b]
                comparisons.append({"case": case["id"], "rate": rate, "pair": [a, b],
                                    "winner": ranked_error(case, left, right),
                                    "bit_identical": "states_sha256" in left and left["states_sha256"] == right.get("states_sha256")})
        for target in case["targets"]:
            eligible = [r for r in group if r["classification"][target]=="pass" and run_key(r) in costs]
            entries = {}
            for label in dict.fromkeys(r["label"] for r in group):
                options = [r for r in eligible if r["label"] == label]
                if options:
                    row = min(options, key=lambda r: costs[run_key(r)]["median_ns"])
                    entries[label] = {"rate": row["rate"], "first_passing_rate": min(r["rate"] for r in options),
                                      "stepping_time": costs[run_key(row)],
                                      "joint_error_interval": list(map(str, joint_interval(case, row["measurement"])))}
            targets.append({"case": case["id"], "target": target, "entries": entries})
    write_json(out/"selections.json", {"same_rate": comparisons, "targets": targets})


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("mode", choices=("scan", "measure", "select"))
    parser.add_argument("--out", type=Path, default=RESEARCH/"out/rk4-comparison")
    parser.add_argument("--build", type=Path, default=RESEARCH.parent/"s7l2/build-numeric-research")
    parser.add_argument("--jobs", type=int, default=6)
    parser.add_argument("--cpu", type=int)
    args = parser.parse_args()
    plan, build = read(HERE/"plan.json"), args.build.resolve()
    if args.mode == "scan":
        revision = subprocess.check_output(["git", "rev-parse", "HEAD"], cwd=RESEARCH, text=True).strip()
        if plan["revision"] != revision:
            raise ValueError("The checkout revision differs from the comparison plan")
        scans(plan, build, args.out, args.jobs)
        binaries = {name: sha((build/name).read_bytes()) for name in ("s7-research-trace", "s7-research-control")}
        binaries["libs7core.so.0"] = sha((build/"s7core/libs7core.so.0").read_bytes())
        write_json(args.out/"builds.json", {"revision": revision, "sha256": binaries})
    elif args.mode == "measure":
        timings(plan, build, args.out, plan["timing"]["cpu"] if args.cpu is None else args.cpu)
    else:
        selections(plan, args.out)


if __name__ == "__main__":
    main()
