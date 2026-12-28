# SPDX-License-Identifier: GPL-3.0-or-later
"""Native-operation replay of the componentwise trapezoid acceptance test."""
import math
import sys

import mpmath as mp


RELATIVE = 8*sys.float_info.epsilon


def advance(base, rate):
    q, v = base
    h = 1/rate
    half = h/2
    f = (v, -math.sin(q))
    old = tuple(y+h*slope for y, slope in zip(base, f, strict=True))
    records = []
    for index in range(1, 65):
        current = (old[1], -math.sin(old[0]))
        candidates = tuple(y+(a+b)*half for y, a, b in zip(base, f, current, strict=True))
        checks = []
        residual = []
        scale = []
        ulps = []
        for y, a, b in zip(base, candidates, old, strict=True):
            maximum = max(abs(y), abs(a), abs(b))
            scale.append(maximum)
            defect = abs(a/maximum-b/maximum) if maximum > 1 else abs(a-b)
            checks.append(defect <= (RELATIVE if maximum > 1 else max(math.ulp(0.), RELATIVE*maximum)))
            residual.append(defect if maximum > 1 else defect/maximum if maximum else 0.)
            ulps.append((a-b)/math.ulp(b))
        records.append({"iteration": index, "trial": list(map(float.hex, old)),
                        "candidate": list(map(float.hex, candidates)),
                        "derivative": list(map(float.hex, current)),
                        "scale": scale, "tolerance": [RELATIVE*s for s in scale],
                        "passes": checks, "delta_ulps": ulps, "relative_residual": residual})
        if all(checks):
            return candidates, records
        old = candidates
    return None, records


def high_precision_roots(base, rate):
    with mp.workdps(95):
        q, v = map(mp.mpf, base)
        half = mp.mpf(1/rate/2)
        fixed = (q, v)
        for _ in range(90):
            x, y = fixed
            fixed = q + half*(v+y), v - half*(mp.sin(q)+mp.sin(x))

        def residual(x, y):
            return x-q-half*(v+y), y-v+half*(mp.sin(q)+mp.sin(x))

        found = mp.findroot(residual, (q, v), tol=mp.mpf("1e-85"))
        return {"fixed_point": [mp.nstr(value, 75) for value in fixed],
                "independent_root": [mp.nstr(value, 75) for value in found],
                "root_agreement": mp.nstr(max(abs(a-b) for a,b in zip(fixed, found, strict=True)), 8),
                "round_to_f64": [float(value).hex() for value in found]}


def regrouped(base, rate):
    """Only compare formulas in the external replay."""
    q, v = base
    h = 1/rate/2
    qbase, vbase = q+h*v, v-h*math.sin(q)
    x, y = q, v
    for _ in range(30):
        x, y = qbase+h*y, vbase-h*math.sin(x)
    return [x.hex(), y.hex()]


def diagnose(rows, final, rate):
    base = tuple(float.fromhex(value) for value in rows[0]["values"])
    for index, row in enumerate(rows):
        if base != tuple(float.fromhex(value) for value in row["values"]):
            raise ArithmeticError(f"scalar and graph recurrence diverge at sample {index}")
        base, _ = advance(base, rate)
        if base is None:
            raise ArithmeticError(f"scalar replay fails before the graph at sample {index}")
    candidate, records = advance(base, rate)
    if candidate is not None:
        raise ArithmeticError("scalar replay accepted the rejected graph transition")
    if final["restored"] != rows[-1]["values"] or final["after_retry"] != rows[-1]["values"]:
        raise ArithmeticError("published outputs changed following rejection")
    if final["after_retry_step"] != final["completed_step"] or final["retry_error"] != final["error"]:
        raise ArithmeticError("retry did not repeat the same failure boundary")
    return {"base": list(map(float.hex, base)), "last_eight_trials": records[-8:],
            "cycle_is_two": records[-1]["trial"] == records[-3]["trial"] != records[-2]["trial"],
            "real_contraction_bound": 1/rate/2, "native_accepted": False,
            "regrouped_last_iterate": regrouped(base, rate), **high_precision_roots(base, rate)}
