# SPDX-License-Identifier: GPL-3.0-or-later
"""Sampled absolute-error certificates. All endpoint reductions are exact."""
from fractions import Fraction

from flint import __FLINT_VERSION__, __version__, arb, ctx

from reference import ball_reference, bounds, rational


def absolute_error(y, interval):
    lo, hi = interval
    if lo > hi:
        raise ValueError("reversed reference enclosure")
    return max(0, lo-y, y-hi), max(abs(y-lo), abs(y-hi))


def verdict(interval, target):
    lo, hi = interval
    return "pass" if hi <= target else "fail" if lo > target else "inconclusive"


def compare(a, b):
    return "a" if a[1] < b[0] else "b" if b[1] < a[0] else "inconclusive"


def positive_ratio(numerator, denominator):
    if denominator[0] <= 0:
        raise ValueError("denominator interval contains zero or negative values")
    return numerator[0]/denominator[1], numerator[1]/denominator[0]


def odd_pi_band(angle, pi):
    index = ((angle+pi)/(2*pi)).floor().unique_fmpz()
    if index is None:
        raise ArithmeticError("odd-pi sampled band cannot be resolved")
    return int(index)


def certify(model, trace, rate, publications, target, reference_width=Fraction("1e-30")):
    if len(trace) != publications or any(row["n"] != n for n, row in enumerate(trace)):
        raise ValueError("certificate requires a complete ordered publication trace")
    failure = None
    for precision in (160, 256, 384):
        try:
            with ctx.workprec(precision):
                evaluate = ball_reference(model)
                maxima = [[Fraction(0), Fraction(0)] for _ in model.initial]
                indices = [[0, 0] for _ in model.initial]
                width = Fraction(0)
                pi = arb.pi()
                prior_band = None
                crossings = [[0, 0], [0, 0]]
                for n, row in enumerate(trace):
                    if row["step"] != n+1:
                        raise ValueError("unexpected runtime step")
                    expected = evaluate(rational(Fraction(n, rate)))
                    if model.case == "pendulum":
                        current = (odd_pi_band(rational(Fraction(float.fromhex(row["values"][0]))), pi),
                                   odd_pi_band(expected[0], pi))
                        if prior_band is not None:
                            for i,(a,b) in enumerate(zip(prior_band,current,strict=True)):
                                crossings[i][0] += max(b-a,0)
                                crossings[i][1] += max(a-b,0)
                        prior_band = current
                    for i, (raw, ball) in enumerate(zip(row["values"], expected, strict=True)):
                        enclosure = bounds(ball)
                        width = max(width, enclosure[1]-enclosure[0])
                        error = absolute_error(Fraction(float.fromhex(raw)), enclosure)
                        for side, endpoint in enumerate(error):
                            if endpoint > maxima[i][side]:
                                maxima[i][side], indices[i][side] = endpoint, n
                if width > reference_width:
                    raise ArithmeticError("reference enclosure exceeds the budget")
                overall = [max(values[i] for values in maxima) for i in range(2)]
                result = verdict(maxima[0], target)
                if result == "inconclusive" and precision < 384:
                    continue
                return {
                    "python_flint": __version__, "flint": __FLINT_VERSION__, "bits": precision,
                    "rounding": "Arb outward enclosures; exact rational absolute-error reduction",
                    "grid": {"rate": rate, "count": publications, "physical_time": "n/rate"},
                    "reference_max_width": str(width), "reference_width_budget": str(reference_width),
                    "component_error_intervals": [[str(x) for x in pair] for pair in maxima],
                    "component_bound_sample_indices": indices,
                    "overall_error_interval": [str(x) for x in overall],
                    "target": str(target), "target_component": 0, "classification": result,
                    "sampled_odd_pi_band_changes": (
                        {"recorded_positive_negative":crossings[0],
                         "reference_positive_negative":crossings[1]}
                        if model.case == "pendulum" else None),
                }
        except ArithmeticError as exc:
            failure = exc
    raise ArithmeticError("reference remained inconclusive within precision budget") from failure
