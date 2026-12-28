#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Enclose the real implicit trapezoid pendulum trajectory on a fixed grid."""

import argparse
from fractions import Fraction
import json
from pathlib import Path
import sys

from flint import acb, arb, ctx
import mpmath as mp

HERE = Path(__file__).resolve().parent
RESEARCH = HERE.parent
sys.path.insert(0, str(RESEARCH))
from models import pendulum
from reference import ball_reference, bounds, rational
from run import read, write_json


def pair_bounds(value):
    return [str(x) for x in bounds(value)]


def dyadic(value):
    mantissa, exponent = value.man_exp()
    return str(mantissa), int(exponent)


def odd_pi_band(angle, pi):
    band = ((angle + pi) / (2 * pi)).floor().unique_fmpz()
    return int(band) if band is not None else None


def trajectory(initial_speed, rate, count, precision):
    """Yield Arb centers and an outward-rounded infinity-norm radius."""
    with ctx.workprec(precision):
        q, v, radius = arb(0), rational(initial_speed), arb(0)
        a = rational(1 / rate / 2)
        contraction_gain = (1 + a) / (1 - a)
        residual_gain = 1 / (1 - a)
        a_squared = a * a
        stop = arb(2) ** (32 - precision)
        sin_q = arb(0)
        yield q, v, radius, arb(0)
        for _ in range(1, count):
            # Eliminate velocity and solve the strictly increasing scalar
            # equation (derivative >= 1-a^2) for the next angle.
            guess = (q + 2 * a * v).mid()
            constant = q + 2 * a * v - a_squared * sin_q
            for _ in range(12):
                sine, cosine = guess.sin_cos()
                correction = (guess + a_squared * sine - constant) / (1 + a_squared * cosine)
                guess = (guess - correction).mid()
                if correction.abs_upper() <= stop * (1 + guess.abs_upper()):
                    break
            else:
                raise ArithmeticError("high-precision trapezoid Newton iteration exceeded its budget")
            sin_next = guess.sin()
            next_v = (v - a * (sin_q + sin_next)).mid()
            def_q = (guess - q - a * (v + next_v)).abs_upper()
            def_v = (next_v - v + a * (sin_q + sin_next)).abs_upper()
            defect = max(def_q, def_v)
            # T(y) = y0+a(f(y0)+f(y)) has Lipschitz constant a. Account
            # for both the previous endpoint error and the new residual.
            radius = (contraction_gain * radius + residual_gain * defect).upper()
            q, v, sin_q = guess, next_v, sin_next
            yield q, v, radius, defect


def analytic_motion(model, horizon):
    with ctx.workprec(256):
        k = rational(model.initial[1]) / 2
        if k < 1:
            turn = acb(k * k).elliptic_k().real
            return {
                "expected": "libration",
                "exact_first_reversal": pair_bounds(turn),
                "expected_positive_negative_counts": [0, 0],
            }
        K = acb(1 / (k * k)).elliptic_k().real
        count = ((k * horizon + K) / (2 * K)).floor().unique_fmpz()
        if count is None:
            raise ArithmeticError("analytic crossing count is unresolved")
        return {
            "expected": "positive_rotation",
            "exact_first_crossing": pair_bounds(K / k),
            "expected_positive_negative_counts": [int(count), 0],
        }


def inspect(delta, rate, duration, precision, *, raw=None, compare_exact=False):
    model = pendulum(delta)
    first_crossing = first_reversal = None
    previous_band = 0
    ambiguous_bands = 0
    uncertified_velocities = 0
    negative_velocity = False
    positive_crossings = negative_crossings = 0
    endpoint_defect = maximum_radius = arb(0)
    score = [[arb(0), arb(0)] for _ in range(2)]
    with ctx.workprec(precision):
        reference = ball_reference(model) if compare_exact else None
        pi = arb.pi()
        half = rational(1 / rate / 2)
        step = 2 * half
        energy_excess = rational(model.initial[1]) ** 2 / 2 - 2
        modified_at_launch = step**2 * rational(model.initial[1])**4 / 48
        for n, (q, v, radius, defect) in enumerate(trajectory(model.initial[1], rate, rate * duration + 1, precision)):
            box = arb(0, radius)
            q_box, v_box = q + box, v + box
            maximum_radius = max(maximum_radius, radius)
            endpoint_defect = max(endpoint_defect, defect)
            band = odd_pi_band(q_box, pi)
            if band is None:
                ambiguous_bands += 1
            elif previous_band is not None and band != previous_band:
                change = band - previous_band
                positive_crossings += max(change, 0)
                negative_crossings += max(-change, 0)
                if first_crossing is None:
                    first_crossing = {
                        "sample_bracket": [n - 1, n],
                        "time_bracket": [str(Fraction(n - 1, rate)), str(Fraction(n, rate))],
                        "angle_before": pair_bounds(previous_angle),
                        "angle_after": pair_bounds(q_box),
                        "velocity_after": pair_bounds(v_box),
                        "pi": pair_bounds(pi),
                    }
                    if reference is not None:
                        first_crossing["analytic_angle_after"] = pair_bounds(reference(rational(Fraction(n, rate)))[0])
            previous_band = band
            previous_angle = q_box
            if v_box < 0:
                negative_velocity = True
                if first_reversal is None:
                    first_reversal = n
            elif not v_box > 0:
                uncertified_velocities += 1
            if reference is not None:
                exact = reference(rational(Fraction(n, rate)))
                for i, (estimate, expected) in enumerate(zip((q_box, v_box), exact, strict=True)):
                    difference = abs(estimate - expected)
                    score[i][0] = max(score[i][0], difference.lower())
                    score[i][1] = max(score[i][1], difference.upper())
            if raw is not None:
                raw.write(json.dumps({"n": n, "q": dyadic(q), "v": dyadic(v),
                                      "radius": dyadic(radius), "defect": dyadic(defect)}) + "\n")

        classification = "unresolved"
        if not ambiguous_bands:
            if positive_crossings and not negative_crossings and not (negative_velocity or uncertified_velocities):
                classification = "positive_rotation"
            elif negative_velocity and not (positive_crossings or negative_crossings):
                classification = "libration"
        entry = {
            "delta_label": delta, "rate": rate, "duration": duration, "bits": precision,
            "initial_velocity_hex": model.initial[1].hex(),
            "step_hex": (1 / rate).hex(),
            "exact_initial_energy_excess": pair_bounds(energy_excess),
            "leading_modified_launch_offset": pair_bounds(energy_excess + modified_at_launch),
            "certified_discrete_trajectory_radius": pair_bounds(maximum_radius)[1],
            "maximum_local_equation_defect": pair_bounds(endpoint_defect)[1],
            "observed": classification,
            "observed_positive_negative_counts": [positive_crossings, negative_crossings],
            "uncertain_band_samples": ambiguous_bands,
            "uncertain_velocity_samples": uncertified_velocities,
            "first_negative_velocity_sample": first_reversal,
            "first_crossing": first_crossing,
            **analytic_motion(model, duration),
        }
        if compare_exact:
            entry["certified_max_component_errors"] = [
                [pair_bounds(lower)[0], pair_bounds(upper)[1]] for lower, upper in score
            ]
    return entry


def independent_pilot(path, speed, rate):
    """Check saved centers with a separate simultaneous mpmath Picard solve."""
    rows = (json.loads(line) for line in path.read_text().splitlines())
    with mp.workdps(105):
        a = mp.mpf(1 / rate / 2)
        q, v = mp.mpf(0), mp.mpf(speed)
        most = mp.mpf(0)
        for row in rows:
            exact_value = lambda pair: mp.mpf(pair[0]) * mp.power(2, pair[1])
            center_q, center_v, radius = (exact_value(row[field]) for field in ("q", "v", "radius"))
            delta = max(abs(q - center_q), abs(v - center_v))
            if delta > radius + mp.mpf("1e-90"):
                raise ArithmeticError(f"mpmath trajectory escaped the certified enclosure at sample {row['n']}")
            most = max(most, delta)
            x, y = q, v
            base_sine = mp.sin(q)
            for _ in range(120):
                next_x = q + a * (v + y)
                next_y = v - a * (base_sine + mp.sin(x))
                if max(abs(next_x - x), abs(next_y - y)) < mp.mpf("1e-102"):
                    q, v = next_x, next_y
                    break
                x, y = next_x, next_y
            else:
                raise ArithmeticError("independent high-precision Picard solve did not converge")
        return {"decimal_digits": 105, "largest_center_difference": mp.nstr(most, 25)}


def run(plan_path, out):
    plan = read(plan_path)
    out.mkdir(parents=True, exist_ok=True)
    pilot = plan["pilot"]
    pilot_raw = out / "pilot-dyadic.jsonl"
    with pilot_raw.open("w") as trace:
        primary = inspect(pilot["delta"], pilot["rate"], pilot["duration"], plan["precision_bits"],
                          raw=trace, compare_exact=True)
    refined = inspect(pilot["delta"], pilot["rate"], pilot["duration"], pilot["repeat_precision_bits"],
                      compare_exact=True)
    if (primary["observed_positive_negative_counts"] != refined["observed_positive_negative_counts"]
        or primary["first_crossing"]["sample_bracket"] != refined["first_crossing"]["sample_bracket"]):
        raise ArithmeticError("repeated pilot precision did not preserve the crossing result")
    check = independent_pilot(pilot_raw, pendulum(pilot["delta"]).initial[1], pilot["rate"])
    write_json(out / "pilot.json", {"primary": primary, "refined": refined, "independent_check": check})
    print(f"Pilot: {primary['expected']} -> {primary['observed']}; "
          f"first crossing {primary['first_crossing']['sample_bracket']}", flush=True)

    matrix = []
    for group in plan["regime_grid"]:
        for rate in group["rates"]:
            for delta in group["deltas"]:
                row = inspect(delta, rate, group["duration"], plan["precision_bits"])
                matrix.append(row)
                print(delta, rate, row["observed"], row["observed_positive_negative_counts"], flush=True)
            write_json(out / "regime.json", matrix)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--plan", type=Path, default=HERE / "plan.json")
    parser.add_argument("--out", type=Path, default=RESEARCH / "out/separatrix-followup")
    parser.add_argument("--boundary-check", action="store_true", help="replay the 19 Hz confirmation")
    args = parser.parse_args()
    if args.boundary_check:
        destination = args.out / "boundary-confirmation.json"
        plan = {"delta": -0.001, "rate": 19, "duration": 30, "precision_bits": 256,
                "reason": "Fill the single untested integer rate between the preregistered 18 Hz and 20 Hz outcomes",
                "expected": "libration from the leading modified launch energy"}
        write_json(destination, {"plan": plan})
        case = inspect(plan["delta"], plan["rate"], plan["duration"], plan["precision_bits"])
        write_json(destination, {"plan": plan, "result": case})
    else:
        run(args.plan, args.out)


if __name__ == "__main__":
    main()
