#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Distinguish timestep error from finite-arithmetic effects across rates."""

import argparse
from fractions import Fraction
from pathlib import Path

from flint import arb, ctx, fmpq

from cost import collect, publication_rows
from solve import HERE, RESEARCH, pair_bounds, trajectory
from models import pendulum
from reference import ball_reference
from run import read, write_json


class MaximumError:
    def __init__(self):
        self.lower = arb(0)
        self.upper = arb(0)
        self.count = 0

    def add(self, a, b):
        defect = abs(a - b)
        self.lower = max(self.lower, defect.lower())
        self.upper = max(self.upper, defect.upper())
        self.count += 1

    def record(self, rate):
        return {"samples_compared": self.count,
                "through_time": str(Fraction(self.count - 1, rate)),
                "interval_rad": [pair_bounds(self.lower)[0], pair_bounds(self.upper)[1]]}


def characterize(binary, plan, out, method, rate):
    duration, early, digits = (plan[k] for k in ("duration", "early_duration", "precision_bits"))
    model = pendulum(plan["delta"], lifted=method == "gauss")
    record = collect(binary, model, method, rate, duration, out)
    publications = publication_rows(out, record, model)
    row = next(publications)
    periods = {"short": early, "full": duration}
    rows = {name: MaximumError() for name in
            ("real_trapezoid_short", "real_trapezoid_full", "s7_short", "s7_full", "arithmetic_short", "arithmetic_full")}
    with ctx.workprec(digits):
        evaluate = ball_reference(pendulum(plan["delta"]))
        if method == "trap":
            sequence = trajectory(model.initial[1], rate, rate * duration + 1, digits)
        else:
            sequence = (None for _ in range(rate * duration + 1))
        for n, discrete in enumerate(sequence):
            if discrete is None and "status" in row:
                break
            exact = evaluate(arb(fmpq(n, rate)))[0]
            real_angle = discrete[0] + arb(0, discrete[2]) if discrete is not None else None
            observed = arb(float.fromhex(row["values"][0])) if "n" in row else None
            for window, horizon in periods.items():
                if n > horizon * rate:
                    continue
                if real_angle is not None:
                    rows[f"real_trapezoid_{window}"].add(real_angle, exact)
                if observed is not None:
                    rows[f"s7_{window}"].add(observed, exact)
                    if real_angle is not None:
                        rows[f"arithmetic_{window}"].add(observed, real_angle)
            if observed is not None:
                row = next(publications)
        status = row["status"]
        expected = {"complete": 0, "step_failed": 4, "validation_rejected": 3}
        if record["returncode"] != expected.get(status):
            raise ValueError(f'Unexpected trace status for {record["id"]}: {row}')
        for remaining in publications:
            if "n" in remaining:
                raise ValueError("unscored trailing trace samples")
        return {**record, "terminal": row, "status": status,
                "errors": {name: error.record(rate) for name, error in rows.items() if error.count}}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--trace", type=Path, default=RESEARCH.parent / "s7l2/build-numeric-research/s7-research-trace")
    parser.add_argument("--plan", type=Path, default=HERE / "precision-plan.json")
    parser.add_argument("--out", type=Path, default=RESEARCH / "out/separatrix-followup/precision")
    args = parser.parse_args()
    plan = read(args.plan)
    data = []
    for method, rates in (("trap", plan["direct_trapezoid_rates"]), ("gauss", plan["lifted_gauss_rates"])):
        for rate in rates:
            row = characterize(args.trace.resolve(), plan, args.out, method, rate)
            data.append(row)
            write_json(args.out / "precision.json", data)
            q_error = row["errors"].get("s7_full")
            show = (f"{float(Fraction(q_error['interval_rad'][1])):.7g} rad"
                    if q_error is not None else "no finite error measure")
            print(f"{method} {rate} Hz, {row['status']}: {show}", flush=True)


if __name__ == "__main__":
    main()
