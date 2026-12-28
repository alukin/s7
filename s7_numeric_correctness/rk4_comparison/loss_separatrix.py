# SPDX-License-Identifier: GPL-3.0-or-later
"""Measure the pendulum's numerical saddle-gap drift and its analytic sensitivity."""

import argparse
from concurrent.futures import ProcessPoolExecutor
from dataclasses import replace
import json
from pathlib import Path

from flint import arb, ctx, fmpq

from investigate_losses import HERE, RESEARCH, read, write_json
from models import pendulum
from observables import Maximum
from reference import ball_reference, bounds


def offset(point):
    _, v, s, c = point
    radius = (s*s+c*c).sqrt()
    return v*v/2-c-radius


def replay(root, case, rate, variant, delta, checkpoint):
    folder = root/"traces"/f"{case}-{rate}hz"/variant/"raw"
    paths = list(folder.glob("*.jsonl"))
    if len(paths) != 1:
        raise ValueError(f"Expected one trace in {folder}")
    with ctx.workprec(192):
        points = []
        with paths[0].open() as file:
            next(file)
            for line in file:
                row = json.loads(line)
                if "n" not in row:
                    if row["status"] != "complete":
                        raise ArithmeticError("The source pendulum trajectory is incomplete")
                    continue
                if row["n"] != len(points):
                    raise ValueError("The source pendulum sample index is inconsistent")
                points.append(tuple(arb(float.fromhex(value)) for value in row["values"]))
        original = pendulum(delta)
        exact = ball_reference(original)
        zero = offset(points[0])
        drift = offset(points[rate*checkpoint])-zero
        # Hold the nominal bottom launch and normalised restoring strength
        # fixed. Substitute just the inferred saddle gap at the checkpoint.
        adjusted_v = (4+2*(zero+drift)).sqrt()
        lo, hi = bounds(adjusted_v)
        perturbed = ball_reference(replace(original, initial=(0, (lo+hi)/2)))
        gap_error, angle_error, predicted_error, remainder = (Maximum() for _ in range(4))
        for n, point in enumerate(points):
            t = arb(fmpq(n, rate))
            analytic = exact(t)[0]
            predicted = perturbed(t)[0]
            gap_error.add(offset(point)-zero)
            angle_error.add(point[0]-analytic)
            predicted_error.add(predicted-analytic)
            remainder.add(point[0]-predicted)
        return {"case": case, "rate_hz": rate, "variant": variant, "checkpoint": checkpoint,
                "checkpoint_gap_drift": list(map(str, bounds(drift))), "max_gap_drift": gap_error.record(),
                "actual_angle_error": angle_error.record(), "predicted_angle_error": predicted_error.record(),
                "angle_difference_after_gap_substitution": remainder.record()}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--out", type=Path, default=RESEARCH/"out/rk4-comparison/losses")
    args = parser.parse_args()
    plan = read(HERE/"loss_plan.json")
    launches = {case["id"]:case["delta"] for case in read(HERE/"plan.json")["cases"] if "delta" in case}
    tasks = [(row["case"], row["rate"], variant)
             for row in plan["cases"] if row["case"] in launches
             for variant in (("production",) if row["rate"]==320 else ("production", "floor-1"))]
    with ProcessPoolExecutor(max_workers=4) as pool:
        pending = [pool.submit(replay,args.out,case,rate,variant,launches[case],2)
                   for case,rate,variant in tasks]
        results = [future.result() for future in pending]
    write_json(args.out/"saddle-sensitivity.json", {"rows":results})


if __name__ == "__main__":
    main()
