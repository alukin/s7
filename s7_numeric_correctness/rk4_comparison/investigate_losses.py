# SPDX-License-Identifier: GPL-3.0-or-later
"""Isolate the numerical causes of the five matched-rate S7 Gauss accuracy losses."""

import argparse
from collections import Counter
from concurrent.futures import ProcessPoolExecutor
from fractions import Fraction
import mmap
from pathlib import Path
import struct
import subprocess

from compare_methods import (
    HERE, RESEARCH, model_for, scoring_model, joint_interval, score_trace, state_digest,
)
from certificate import compare, odd_pi_band
from cost import collect, publication_rows
from flint import arb, ctx, fmpq
from observables import Maximum, reference_grid
from reference import ball_reference, bounds
from run import read, sha, write_json
from study import load_trace, verified_builds
from width import binary128


def iter_wide(path, size, count):
    layout = struct.Struct("<"+"QQ"*size)
    with path.open("rb") as file, mmap.mmap(file.fileno(), length=0, access=mmap.ACCESS_READ) as data:
        if len(data) != layout.size*count:
            raise ValueError(f"Incomplete binary128 trajectory {path}")
        for fields in layout.iter_unpack(data):
            yield tuple(binary128(fields[i], fields[i+1]) for i in range(0, len(fields), 2))


def component_difference(left, right, size):
    deltas = [Maximum() for _ in range(size)]
    for a, b in zip(left, right, strict=True):
        for maximum, x, y in zip(deltas, a, b, strict=True):
            maximum.add(arb(x)-arb(y))
    return [maximum.record() for maximum in deltas]


def energy_diagnostics(states, analytic, rate):
    def energy(point):
        v, c = arb(point[1]), arb(point[3])
        return v*v/2+1-c

    initial_energy = energy(states[0])
    windows = {2: Maximum(), 10: Maximum(), (len(states)-1)//rate: Maximum()}
    history = []
    for n, point in enumerate(states):
        drift = energy(point)-initial_energy
        for end, maximum in windows.items():
            if n <= end*rate:
                maximum.add(drift)
        if n % rate == 0:
            error = arb(point[0])-analytic[n][0]
            history.append({"time": n//rate, "energy_drift": [str(a) for a in bounds(drift)],
                            "signed_angle_error_rad": [str(a) for a in bounds(error)]})
    return {"max_abs_energy_drift_by_time": {str(end): maximum.record() for end, maximum in windows.items()},
            "history": history}


def reference(case, rate):
    base = scoring_model(case)
    duration = case["horizon"]
    if case["family"] == "duffing":
        return reference_grid(base, rate, duration), None
    evaluate = ball_reference(base)
    points = [evaluate(arb(fmpq(n, rate))) for n in range(rate*duration+1)]
    pi = arb.pi()
    bands = [odd_pi_band(point[0], pi) for point in points]
    differences = [b-a for a, b in zip(bands, bands[1:])]
    return points, [sum(max(0, difference) for difference in differences),
                    sum(max(0, -difference) for difference in differences)]


def stage_controls(plan, binary, directory, case, model, rate, count):
    paths = {}
    values = (*model.initial, *model.parameters) if case["family"] == "stuart" else model.initial
    for mode in plan["discrete_controls"]:
        path = directory/f"{mode}.bin"
        with path.open("wb") as file:
            subprocess.run([binary, case["family"], mode, str(rate), str(count),
                            *(float(value).hex() for value in values)],
                           stdout=file, check=True, timeout=180)
        paths[mode] = path
    size = len(model.initial)
    primary = list(iter_wide(paths["stored-24"], size, count))
    if primary[0] != model.initial:
        raise ArithmeticError("The control did not start from the exact F64 initial state")
    changes = {}
    for mode in paths:
        if mode != "stored-24":
            changes[mode] = component_difference(primary, iter_wide(paths[mode], size, count), size)
    return primary, changes


def iteration_histogram(root, record, model):
    iterations = Counter()
    previous = 0
    for row in publication_rows(root, record, model):
        if "n" in row:
            counter = row["gauss_newton_total"]
            if counter < previous:
                raise ArithmeticError("Newton iteration counter decreased")
            iterations[counter-previous] += 1
            previous = counter
    return dict(iterations)


def compare_rk4(case, measurement, rk4):
    if measurement["observable_issues"]:
        raise ArithmeticError("The physical score has unresolved observables")
    if case["family"]=="pendulum" and measurement["band_counts"] != measurement["reference_band_counts"]:
        return "wrong_regime"
    winner = compare(joint_interval(case, measurement), joint_interval(case, rk4["measurement"]))
    return {"a": "gauss", "b": "rk4"}.get(winner, winner)


def investigate(plan, binary, builds, out, case, rate, baseline):
    directory = out/"traces"/f'{case["id"]}-{rate}hz'
    directory.mkdir(parents=True, exist_ok=True)
    suffix = "-lifted" if case["family"]=="pendulum" else ""
    model = model_for(case, f"s7-gauss{suffix}")
    duration = case["horizon"]
    count = rate*duration+1
    rk4 = baseline[f"native-rk4{suffix}"]
    with ctx.workprec(plan["precision_bits"]):
        primary, changes = stage_controls(plan, binary, directory, case, model, rate, count)
        analytic, bands = reference(case, rate)
        ideal = score_trace(case, scoring_model(case), primary, analytic, rate, 1, bands)
        results = {}
        original = None
        for variant in plan["variants"]:
            root = directory/variant
            record = collect(builds/variant/"trace", model, "gauss", rate, duration, root)
            states, verified = load_trace(root, record, model)
            if verified["status"] != "complete" or len(states) != count:
                raise ArithmeticError(f"{case['id']} at {rate} Hz: {variant} did not complete")
            if original is None:
                original = states
                previous = baseline[f"s7-gauss{suffix}"]
                if state_digest(states) != previous["states_sha256"]:
                    raise ArithmeticError("Production replay differs from the published comparison")
            measurement = score_trace(case, scoring_model(case), states, analytic, rate, 1, bands)
            iterations = iteration_histogram(root, record, model)
            if sum(c*n for n, c in iterations.items()) != verified["terminal"]["newton_iterations"]:
                raise ArithmeticError("Inconsistent Gauss iteration telemetry")
            entry = {
                "measurement": measurement, "winner_with_rk4": compare_rk4(case, measurement, rk4),
                "trajectory_sha256": verified["trajectory_sha256"], "graph_sha256": record["input_sha256"],
                "first_changed_publication_index": next((i for i, (a, b) in enumerate(zip(original, states, strict=True))
                                                         if a != b), None),
                "stage_iterations_by_publication": iterations,
                "max_state_difference_from_discrete_control": component_difference(states, primary, len(model.initial)),
            }
            if case["family"] == "pendulum":
                entry["energy"] = energy_diagnostics(states, analytic, rate)
            results[variant] = entry
        if len({values["graph_sha256"] for values in results.values()}) != 1:
            raise ArithmeticError("A treatment changed the compared S7 graph")
        report = {
            "case": case["id"], "rate_hz": rate, "samples": count, "production_matched": True,
            "variants": results, "discrete_control": {"measurement": ideal, "max_state_differences": changes,
                                                       "winner_with_rk4": compare_rk4(case, ideal, rk4)},
            "rk4": {label: data["measurement"] for label, data in baseline.items() if label.startswith("native-rk4")},
        }
        if case["family"] == "pendulum":
            report["discrete_control"]["energy"] = energy_diagnostics(primary, analytic, rate)
    print(f'{case["id"]} at {rate} Hz: '+", ".join(f'{k} → {v["winner_with_rk4"]}' for k,v in results.items()),
          flush=True)
    return report


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--out", type=Path, default=RESEARCH/"out/rk4-comparison/losses")
    parser.add_argument("--variants", type=Path, default=RESEARCH/"out/gauss-tolerance-followup/builds")
    parser.add_argument("--build", type=Path, default=RESEARCH.parent/"s7l2/build-numeric-research")
    parser.add_argument("--jobs", type=int, default=5)
    args = parser.parse_args()
    plan = read(HERE/"loss_plan.json")
    frozen = read(HERE/"plan.json")
    cases = {case["id"]: case for case in frozen["cases"]}
    prior = read(HERE/"results/accuracy.json")
    losses = read(HERE/"results/selections.json")["same_rate"]
    targets = {(row["case"], row["rate"]) for row in losses if row["pair"] in
               (["s7-gauss", "native-rk4"], ["s7-gauss-lifted", "native-rk4-lifted"])
               and row["winner"] == row["pair"][1]}
    if targets != {(row["case"], row["rate"]) for row in plan["cases"]}:
        raise ValueError("The investigation does not match the published set of losses")
    installs = verified_builds(args.variants, read(RESEARCH/"nonlinear_accuracy_followup/plan.json"))
    actual_rounding_factors = {row["rounding_factor"] for row in installs["variants"] if row["id"] in plan["variants"]}
    if actual_rounding_factors != {plan["rounding_factor"]}:
        raise ValueError("The tolerance sweep did not hold the rounding term fixed")
    args.out.mkdir(parents=True, exist_ok=True)
    cache = dict(line.split("=", 1) for line in (args.build/"CMakeCache.txt").read_text().splitlines()
                 if line.startswith(("CMAKE_CXX_COMPILER:FILEPATH=", "CMAKE_CXX_FLAGS_RELEASE:STRING=")))
    binary = args.out.resolve()/"loss-control"
    subprocess.run([cache["CMAKE_CXX_COMPILER:FILEPATH"], "-std=c++26", *cache["CMAKE_CXX_FLAGS_RELEASE:STRING"].split(),
                    "-ffp-contract=off", HERE/"loss_control.cpp", "-o", binary], check=True)
    with ProcessPoolExecutor(max_workers=args.jobs) as pool:
        work = [pool.submit(investigate, plan, binary, args.variants, args.out, cases[row["case"]], row["rate"],
                            {original["label"]: original for original in prior
                             if original["case"] == row["case"] and original["rate"] == row["rate"]})
                for row in plan["cases"]]
        results = [item.result() for item in work]
    write_json(args.out/"losses.json", {"study_revision": installs["revision"], "control_sha256": sha(binary.read_bytes()),
                                      "rows": results})


if __name__ == "__main__":
    main()
