# SPDX-License-Identifier: GPL-3.0-or-later
"""Rescore unchanged S7 trajectories at different observation rates."""

import argparse
from concurrent.futures import ProcessPoolExecutor
from fractions import Fraction
import json
from pathlib import Path
import sys

from flint import arb, ctx, fmpq

HERE = Path(__file__).resolve().parent
RESEARCH = HERE.parent
sys.path.insert(0, str(RESEARCH / "nonlinear_accuracy_followup"))

from study import case_id, cases, load_trace
from observables import Duffing, Maximum, reference_grid
from models import Model
from reference import ball_reference, rational
from run import read, write_json
from solve import odd_pi_band


def maximum(values):
    result = Maximum()
    for value in values:
        result.add(value)
    return result.record()


def upper(record):
    return Fraction(record["interval"][1])


def principal(previous, current):
    x, y = previous
    u, v = current
    return arb.atan2(x*v-y*u, x*u+y*v)


def dense_stuart(samples, model, reference, rate):
    radius_error, angles = [], []
    angle = arb(0)
    previous = None
    for sample, expected_radius in zip(samples, reference, strict=True):
        x, y = sample
        radius = (x*x+y*y).sqrt()
        if not radius > 0:
            raise ArithmeticError("Dense Stuart radius is unresolved")
        radius_error.append(radius-expected_radius)
        if previous is not None:
            delta = principal(previous, sample)
            if not delta.abs_upper() < arb(fmpq(9, 10))*arb.pi():
                raise ArithmeticError("Dense Stuart phase increment exceeds the margin")
            angle += delta
        angles.append(angle)
        previous = sample
    omega_per_sample = rational(model.parameters[1])/rate
    phase_error = [angle - n*omega_per_sample for n, angle in enumerate(angles)]
    return radius_error, angles, phase_error


def score_stuart(samples, dense, rate, observation, transient_end, offset_scan):
    radius_error, angles, phase_error = dense
    stride = rate // observation
    margin = arb(fmpq(9, 10))*arb.pi()
    period = 2*arb.pi()
    windows = {key: (Maximum(), Maximum()) for key in ("overall", "transient", "late")}
    apparent, shift = Maximum(), arb(0)
    signed_missed = aliased = above_margin = principal_above_margin = 0
    for n in range(0, len(samples), stride):
        if n:
            dense_increment = angles[n]-angles[n-stride]
            coarse_increment = principal(samples[n-stride], samples[n])
            turns = ((dense_increment-coarse_increment)/period+arb(fmpq(1, 2))).floor().unique_fmpz()
            if turns is None:
                raise ArithmeticError("The skipped winding count is unresolved")
            signed_missed += int(turns)
            aliased += bool(turns)
            above_margin += not dense_increment.abs_upper() < margin
            principal_above_margin += not coarse_increment.abs_upper() < margin
            shift += coarse_increment-dense_increment
        apparent.add(phase_error[n]+shift)
        for key in ("overall", "transient" if n < transient_end*rate else "late"):
            radial, phase = windows[key]
            radial.add(radius_error[n])
            phase.add(phase_error[n])
    result = {
        "windows": {key: {"radius": radial.record(), "dense_unwrapped_phase_rad": phase.record()}
                    for key, (radial, phase) in windows.items()},
        "principal_only_phase_rad": apparent.record(),
        "interval_count": (len(samples)-1)//stride,
        "aliased_intervals": aliased,
        "signed_missed_turns": signed_missed,
        "intervals_exceeding_dense_margin": above_margin,
        "intervals_exceeding_principal_margin": principal_above_margin,
    }
    if offset_scan:
        offsets = [maximum(radius_error[offset::stride]) for offset in range(stride)]
        least = min(range(stride), key=lambda offset: upper(offsets[offset]))
        most = max(range(stride), key=lambda offset: upper(offsets[offset]))
        result["radius_offset_extremes"] = {
            "min_lower": str(min(Fraction(row["interval"][0]) for row in offsets)),
            "min_upper": str(min(map(upper, offsets))),
            "max_lower": str(max(Fraction(row["interval"][0]) for row in offsets)),
            "max_upper": str(max(map(upper, offsets))),
            "smallest_upper_offset_steps": least, "largest_upper_offset_steps": most,
            "offset_count": len(offsets),
        }
    return result


def score_source(source, model, plan, record):
    with ctx.workprec(plan["precision_bits"]):
        rate, duration = record["rate"], record["duration"]
        root = source / "traces" / record["variant"] / record["case"]
        samples, verified = load_trace(root, record, model)
        if verified["status"] != "complete" or verified["trajectory_sha256"] != record["trajectory_sha256"]:
            raise ValueError("The source trajectory differs from the published sweep")
        if len(samples) != rate*duration+1:
            raise ValueError("The source publications cover the wrong interval")
        samples = [tuple(map(arb, row)) for row in samples]
        reference = reference_grid(model, rate, duration)
        if model.case == "stuart":
            dense = dense_stuart(samples, model, reference, rate)
            transient_end = 8 / Fraction(model.parameters[0])
        observations = []
        for observation in plan["observation_rates_hz"]:
            if rate % observation:
                continue
            stride = rate//observation
            if model.case == "duffing":
                scorer = Duffing(model, reference, observation, stride, duration)
                for n, point in enumerate(samples[::stride]):
                    scorer.push(n, point)
                measurement = scorer.report()
            else:
                measurement = score_stuart(
                    samples, dense, rate, observation, transient_end,
                    rate == max(plan["integration_rates_hz"]))
            observations.append({"rate_hz": observation, "measurement": measurement})
        return {"case": record["case"], "integration_rate_hz": rate, "duration": duration,
                "source_sha256": record["trajectory_sha256"], "observations": observations}


def dyadic(pair):
    significand, exponent = pair
    return arb(int(significand)) * arb(2)**exponent


def pendulum(pilot, folder, precision):
    audit = read(folder / pilot["audit"])["primary"]
    rate, duration = audit["rate"], audit["duration"]
    model = Model("pendulum", audit["delta_label"], (0., float.fromhex(audit["initial_velocity_hex"])))
    with ctx.workprec(precision):
        exact = ball_reference(model)
        pi = arb.pi()
        errors, bands = [], []
        with (folder / pilot["source"]).open() as source:
            for n, line in enumerate(source):
                row = json.loads(line)
                if row["n"] != n:
                    raise ValueError("The pilot sample indices are inconsistent")
                angle = dyadic(row["q"]) + arb(0, dyadic(row["radius"]).upper())
                errors.append(angle-exact(arb(fmpq(n, rate)))[0])
                bands.append(odd_pi_band(angle, pi))
        if len(bands) != rate*duration+1 or None in bands:
            raise ValueError("The source pilot has incomplete or unresolved bands")
        results = []
        for observation in pilot["observation_rates_hz"]:
            stride, remainder = divmod(rate, observation)
            if remainder:
                raise ValueError("The pendulum observation rate must divide the integration rate")
            observed = bands[::stride]
            jumps = [later-earlier for earlier, later in zip(observed, observed[1:])]
            first = next((n for n, band in enumerate(observed) if band != observed[0]), None)
            results.append({
                "rate_hz": observation, "angle_error_rad": maximum(errors[::stride]),
                "positive_band_changes": sum(max(0, jump) for jump in jumps),
                "negative_band_changes": sum(max(0, -jump) for jump in jumps),
                "first_detected_time": str(Fraction(first, observation)) if first is not None else None,
            })
        baseline = results[-1]
        if [baseline["positive_band_changes"], baseline["negative_band_changes"]] != audit["observed_positive_negative_counts"]:
            raise ArithmeticError("The dense pilot band counts differ from the saved audit")
        return {"integration_rate_hz": rate, "expected_band_counts": audit["expected_positive_negative_counts"],
                "observations": results}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--source", type=Path, default=RESEARCH/"out/nonlinear-accuracy-followup")
    parser.add_argument("--raw", type=Path, default=RESEARCH/"out")
    parser.add_argument("--output", type=Path, default=HERE/"results.json")
    parser.add_argument("--jobs", type=int, default=4)
    args = parser.parse_args()
    plan = read(HERE/"plan.json")
    initial = read(RESEARCH/"nonlinear_accuracy_followup/plan.json")
    models = {case_id(model): model for model, _ in cases(initial)}
    source_manifest = read(RESEARCH/"nonlinear_accuracy_followup/results/accuracy.json")
    sources = [row for row in source_manifest["rows"]
               if row["case"] in plan["cases"] and row["rate"] in plan["integration_rates_hz"]
               and row["variant"] == plan["source_tolerance"]]
    expected = {(case, rate) for case in plan["cases"] for rate in plan["integration_rates_hz"]}
    if len(sources) != len(expected) or {(row["case"], row["rate"]) for row in sources} != expected:
        raise ValueError("The original sweep does not cover the declared source matrix")
    with ProcessPoolExecutor(max_workers=args.jobs) as pool:
        work = [pool.submit(score_source, args.source, models[row["case"]], plan, row) for row in sources]
        pilot = pendulum(plan["pendulum"], args.raw, plan["precision_bits"])
        results = [item.result() for item in work]
    write_json(args.output, {"oscillators": results, "pendulum": pilot})


if __name__ == "__main__":
    main()
