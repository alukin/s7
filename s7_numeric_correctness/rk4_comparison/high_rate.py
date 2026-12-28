# SPDX-License-Identifier: GPL-3.0-or-later
"""Separate truncation and F64 implementation errors at high integration rates."""

import argparse
from concurrent.futures import ProcessPoolExecutor
from pathlib import Path
import subprocess
import sys

from flint import acb, arb, ctx, fmpq

HERE = Path(__file__).resolve().parent
RESEARCH = HERE.parent
sys.path[:0] = [str(RESEARCH), str(RESEARCH/"nonlinear_accuracy_followup"),
                str(RESEARCH/"separatrix_followup")]

from controls import native
from cost import collect
from models import Model
from observables import Maximum
from run import read, sha, write_json
from study import load_trace, verified_builds


def amplification(method, z):
    if method == "native-rk4":
        return 1+z*(1+z*(acb(fmpq(1, 2))+z*(acb(fmpq(1, 6))+z/24)))
    if method.startswith("s7-gauss"):
        diagonal = 1+z*z/12
        return (diagonal+z/2)/(diagonal-z/2)
    raise ValueError(f"Unknown method {method}")


def f64_complex(point):
    x, y = point
    return acb(float(x), float(y))


def score(rate, count, methods, samples, as_complex=f64_complex, *, diagnostics=False):
    z = acb(0, arb(fmpq(1, rate)))
    analytic_step = z.exp()
    gauss_step = amplification("s7-gauss", z)
    rk4_step = amplification("native-rk4", z)
    analytic = gauss = rk4 = acb(1)
    exact_error = {name: Maximum() for name in ("gauss", "rk4")}
    physical_error = {name: Maximum() for name in samples}
    implementation_error = {name: Maximum() for name in samples}
    phase_error = {name: Maximum() for name in samples} if diagnostics else {}
    norm_drift = {name: Maximum() for name in samples} if diagnostics else {}
    for n in range(count):
        exact_error["gauss"].add(abs(gauss-analytic))
        exact_error["rk4"].add(abs(rk4-analytic))
        for name, points in samples.items():
            measured = as_complex(points[n])
            physical_error[name].add(abs(measured-analytic))
            discrete = rk4 if name.startswith("native-rk4") else gauss
            implementation_error[name].add(abs(measured-discrete))
            if diagnostics:
                phase_error[name].add((measured * analytic.conjugate()).arg())
                norm_drift[name].add(measured.real**2 + measured.imag**2 - 1)
        if n+1 < count:
            analytic *= analytic_step
            gauss *= gauss_step
            rk4 *= rk4_step
    if not analytic.overlaps((z*(count-1)).exp()):
        raise ArithmeticError("The propagated analytic enclosure disagrees with direct evaluation")
    if not gauss.overlaps(gauss_step**(count-1)) or not rk4.overlaps(rk4_step**(count-1)):
        raise ArithmeticError("The propagated discrete enclosure disagrees with direct evaluation")
    result = {
        "exact_discrete_error": {name: bound.record() for name, bound in exact_error.items()},
        "physical_error": {name: physical_error[name].record() for name in methods if name in samples},
        "implementation_error": {name: implementation_error[name].record() for name in methods if name in samples},
    }
    if diagnostics:
        result["phase_error_rad"] = {name: maximum.record() for name, maximum in phase_error.items()}
        result["squared_norm_drift"] = {name: maximum.record() for name, maximum in norm_drift.items()}
    return result


def sweep_rate(plan, controls, builds, out, rate):
    model = Model("harmonic", "harmonic", (1., 0.))
    duration = plan["duration"]
    count = duration*rate+1
    traces, records = {}, {}
    for method in plan["methods"]:
        folder = out/"traces"/method
        folder.mkdir(parents=True, exist_ok=True)
        if method == "native-rk4":
            record, points = native(controls, model, "rk4", rate, count, folder/f"{rate}.txt")
        else:
            variant = "production" if method == "s7-gauss" else "tolerance-1e-15"
            binary = builds/variant/"trace"
            record = collect(binary, model, "gauss", rate, duration, folder)
            points, record = load_trace(folder, record, model)
        records[method] = record
        if record["status"] == "complete":
            if len(points) != count:
                raise ValueError(f"{method}: incomplete trace at {rate} Hz")
            traces[method] = points
    with ctx.workprec(plan["precision_bits"]):
        error = score(rate, count, plan["methods"], traces)
    print(f"{rate} Hz: {len(traces)} of {len(plan['methods'])} completed", flush=True)
    return {"rate_hz": rate, "samples": count, "records": records, **error}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build", type=Path, default=RESEARCH.parent/"s7l2/build-numeric-research")
    parser.add_argument("--variants", type=Path, default=RESEARCH/"out/gauss-tolerance-followup/builds")
    parser.add_argument("--out", type=Path, default=RESEARCH/"out/rk4-comparison/high-rate")
    parser.add_argument("--jobs", type=int, default=4)
    args = parser.parse_args()
    plan = read(HERE/"high_rate_plan.json")
    variants = verified_builds(args.variants, read(RESEARCH/"nonlinear_accuracy_followup/plan.json"))
    build_cache = dict(line.split("=", 1) for line in (args.build/"CMakeCache.txt").read_text().splitlines()
                       if line.startswith(("CMAKE_CXX_COMPILER:FILEPATH=", "CMAKE_CXX_FLAGS_RELEASE:STRING=")))
    args.out.mkdir(parents=True, exist_ok=True)
    controls = args.out.resolve()/"harmonic-control"
    flags = build_cache["CMAKE_CXX_FLAGS_RELEASE:STRING"].split()
    compiler = build_cache["CMAKE_CXX_COMPILER:FILEPATH"]
    subprocess.run([compiler, "-std=c++26", *flags, RESEARCH/"control.cpp", "-o", controls], check=True)
    with ProcessPoolExecutor(max_workers=args.jobs) as pool:
        tasks = [pool.submit(sweep_rate, plan, controls, args.variants, args.out, rate) for rate in plan["rates_hz"]]
        rows = [task.result() for task in tasks]
    write_json(args.out/"high-rate.json", {
        "trace_sha256": variants["trace_sha256"], "control_sha256": sha(controls.read_bytes()),
        "variant_hashes": {row["id"]: row["library_sha256"] for row in variants["variants"]
                           if row["id"] in {"production", "tolerance-1e-15"}},
        "rows": rows,
    })


if __name__ == "__main__":
    main()
