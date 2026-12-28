#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Run the headless nonlinear research through production S7 and write replayable evidence."""
import argparse
from dataclasses import asdict, replace
from fractions import Fraction
import hashlib
import itertools
import json
import math
import os
from pathlib import Path
import re
import subprocess
import sys

import numpy as np

from certificate import certify
from fault import diagnose
from models import INTEGRATORS, Model, document, pendulum
from reference import crosscheck, period, scored_grid


ROOT = Path(__file__).resolve().parent
REPO = Path(os.environ["S7_RESEARCH_REPO"]).resolve() if "S7_RESEARCH_REPO" in os.environ else next(
    parent for parent in ROOT.parents if (parent/"s7l2/CMakeLists.txt").is_file())
PLAN = json.loads((ROOT/"frozen-plan.json").read_text())


def write_json(path, data):
    path.parent.mkdir(parents=True, exist_ok=True)
    temporary = path.with_suffix(path.suffix+".new")
    temporary.write_text(json.dumps(data, indent=2, sort_keys=True, allow_nan=False)+"\n")
    temporary.replace(path)


def read(path):
    return json.loads(path.read_text())


def sha(data):
    return hashlib.sha256(data).hexdigest()


def schema_sha(schema):
    return sha(json.dumps(schema, sort_keys=True, separators=(",", ":")).encode())


def ticks(n, rate):
    return (2*n*10**9+rate)//(2*rate)


def trace_native(binary, file, sidecar, count, raw):
    raw.parent.mkdir(parents=True, exist_ok=True)
    temporary = raw.with_suffix(".new")
    with temporary.open("w") as output:
        result = subprocess.run([binary, file, sidecar, str(count)], stdout=output,
                                stderr=subprocess.PIPE, text=True, timeout=180, check=False)
    temporary.replace(raw)
    lines = [json.loads(line) for line in raw.read_text().splitlines()]
    if not lines:
        raise RuntimeError(f"{file}: no diagnostic (exit {result.returncode}): {result.stderr}")
    final = lines[-1]
    expected = {0: "complete", 3: "validation_rejected", 4: "step_failed", 5: "harness_error"}
    if expected.get(result.returncode) != final.get("status"):
        raise RuntimeError(f"{file}: inconsistent trace exit {result.returncode}: {final}")
    if final["status"] == "harness_error":
        raise RuntimeError(f"{file}: {final['error']}")
    return lines[0], lines[1:-1], final


def validate_publications(model, rows, rate, requested):
    if requested != len(rows):
        raise ValueError("incomplete or oversized publication trace")
    for n, row in enumerate(rows):
        if (row["n"], row["step"], row["model_ns"]) != (n, n+1, ticks(n+1, rate)):
            raise ValueError(f"publication index/stamp mismatch at row {n}")
    z = np.array([[float.fromhex(x) for x in row["values"]] for row in rows])
    if not len(z) or not np.array_equal(z[0], model.initial):
        raise ValueError("first publication differs from the declared initial state")
    if not np.isfinite(z).all():
        raise ValueError("nonfinite observed state")
    return z


def crossings(values, direction):
    if direction > 0:
        return np.flatnonzero((values[:-1] < 0) & (values[1:] >= 0))
    return np.flatnonzero((values[:-1] > 0) & (values[1:] <= 0))


def time_crossing(values, idx, rate):
    return float((idx-values[idx]/(values[idx+1]-values[idx]))/rate)


def metrics(model, y, ref, rate):
    error = abs(y-ref)
    worst = np.argmax(error, axis=0)
    stats = {"max_abs": error[worst, range(y.shape[1])].tolist(),
             "max_sample": worst.tolist(),
             "max_time": (worst/rate).tolist(),
             "amplitude_error": abs(np.max(abs(y), axis=0)-np.max(abs(ref), axis=0)).tolist()}
    if model.case == "pendulum":
        physical = y[:, 1]**2/2+1-np.cos(y[:, 0])
        exact = ref[:, 1]**2/2+1-np.cos(ref[:, 0])
        # A band-number change counts an odd multiple of pi crossed. Retain
        # positive and negative counts separately, also for very large jumps.
        band = np.floor((y[:, 0]+np.pi)/(2*np.pi))
        change = np.diff(band)
        stats.update({
            "crossings_positive": int(np.maximum(change, 0).sum()),
            "crossings_negative": int(np.maximum(-change, 0).sum()),
            "net_completed_rotations": math.trunc((y[-1, 0]-y[0, 0])/(2*math.pi)),
            "ambiguous_large_step": bool(np.max(abs(np.diff(y[:, 0])), initial=0) >= np.pi),
            "physical_energy_max_error": float(np.max(abs(physical-exact))),
            "regime": "rotation" if np.any(change) else "no_sampled_crossing",
        })
        index = crossings(y[:, 1], -1)
        stats["first_reversal"] = time_crossing(y[:, 1], index[0], rate) if len(index) else None
        if len(index) > 1:
            stats["period"] = time_crossing(y[:, 1], index[1], rate)-stats["first_reversal"]
        if np.all(abs(change) <= 1):
            odd_crossings = []
            for k in np.flatnonzero(change):
                boundary = (2*min(band[k],band[k+1])+1)*np.pi
                event = (k+(boundary-y[k,0])/(y[k+1,0]-y[k,0]))/rate
                odd_crossings.append((float(event),int(change[k])))
            if odd_crossings:
                stats["first_odd_pi_crossing"] = odd_crossings[0][0]
                positive_events = [t for t, direction in odd_crossings if direction > 0]
                if len(positive_events) > 1 and not np.any(change < 0):
                    stats["sampled_rotation_period"] = positive_events[1]-positive_events[0]
        stats["analytic_period"] = period(model)
        if model.lifted:
            s, c = y[:, 2], y[:, 3]
            lifted = y[:, 1]**2/2+1-c
            stats.update({
                "lifted_energy_drift": float(np.max(abs(lifted-lifted[0]))),
                "circle_defect": float(np.max(abs(s*s+c*c-1))),
                "lift_consistency": float(np.max(np.hypot(s-np.sin(y[:, 0]), c-np.cos(y[:, 0])))),
            })
    elif model.case == "duffing":
        q, v = y.T
        energy = v*v/2+q*q/2+q**4/4
        stats["signed_energy_error"] = [float((energy-energy[0]).min()),
                                        float((energy-energy[0]).max())]
        y_idx, ref_idx = crossings(q, -1), crossings(ref[:, 0], -1)
        paired = list(zip(y_idx, ref_idx))
        stats["downward_crossings"] = len(y_idx)
        stats["reference_downward_crossings"] = len(ref_idx)
        exact_period = period(model)
        stats["analytic_period"] = exact_period
        stats["samples_per_period"] = rate*exact_period
        if paired:
            reference_events = [time_crossing(ref[:, 0], j, rate) for _,j in paired]
            numerical_events = [time_crossing(q, i, rate) for i,_ in paired]
            exact_events = [(n+.25)*exact_period for n in range(len(paired))]
            drift = [a-b for a,b in zip(numerical_events,exact_events,strict=True)]
            stats["last_crossing_drift"] = drift[-1]
            stats["max_crossing_drift"] = max(map(abs, drift))
            stats["reference_interpolation_error"] = max(
                abs(a-b) for a,b in zip(reference_events,exact_events,strict=True))
        whole_periods = np.arange(1,math.floor((len(q)-1)/(rate*exact_period))+1)*exact_period
        if len(whole_periods):
            sampled_time = np.arange(len(q))/rate
            stats["period_boundary_velocity_max_error"] = float(
                np.max(abs(np.interp(whole_periods,sampled_time,v))))
            stats["reference_period_boundary_interpolation_error"] = float(
                np.max(abs(np.interp(whole_periods,sampled_time,ref[:,1]))))
    elif model.case == "stuart":
        a, w = model.parameters
        time = np.arange(len(y))/rate
        radius = np.linalg.norm(y, axis=1)
        exact_radius = np.linalg.norm(ref, axis=1)
        stats["max_radius_error"] = float(np.max(abs(radius-exact_radius)))
        phase = np.unwrap(np.arctan2(y[:, 1], y[:, 0]))
        stats["zero_radius"] = np.flatnonzero(radius == 0).tolist()
        increments = np.diff(phase)
        stats["phase_resolution_warning"] = bool(
            abs(w/rate) >= np.pi or np.any(abs(increments) >= 0.9*np.pi) or stats["zero_radius"])
        phase_error=abs(phase-w*time)
        radius_error=abs(radius-exact_radius)
        stats["max_phase_error"] = float(np.max(phase_error))
        late=time>=4/a
        stats["relaxation_and_late_errors"] = {
            label: {"phase":float(np.max(phase_error[mask],initial=0)),
                    "radius":float(np.max(radius_error[mask],initial=0))}
            for label,mask in (("relaxation",~late),("late",late))}
        stats["cycles_at_end"] = float(phase[-1]/(2*np.pi))
        def integral(values):
            return np.r_[0., np.cumsum((values[1:]+values[:-1])/(2*rate))]
        radius2 = radius**2
        injected = integral(a*radius2)
        lost = integral(a*radius2**2)
        exact_injected = np.logaddexp(2*a*time, np.log(1/model.initial[0]**2-1))/(2) if model.initial[0] < 1 else (
            (2*a*time+np.log1p((1/model.initial[0]**2-1)*np.exp(-2*a*time)))/2)
        exact_injected -= exact_injected[0]
        if np.isfinite(exact_injected).all():
            expected_loss=exact_injected-(exact_radius**2-exact_radius[0]**2)/2
            stats["exact_observer_quadrature_input_error"] = float(
                np.max(abs(integral(a*exact_radius**2)-exact_injected)))
            stats["exact_observer_quadrature_loss_error"] = float(
                np.max(abs(integral(a*exact_radius**4)-expected_loss)))
        stats["balance_defect"] = float(np.max(abs(radius2/2-radius2[0]/2-injected+lost)))
        stats["first_overshoot"] = first((radius-1.)*(radius[0]-1.) < 0)
    else:
        x = y[:, 0]
        diff = np.diff(x)
        stats.update({
            "first_nonpositive": first(x <= 0),
            "first_outside_envelope": first((x < min(x[0], 1)) | (x > max(x[0], 1))),
            "first_wrong_direction": first(diff*(1-x[0]) < 0, offset=1),
            "rh": model.parameters[0]/rate,
        })
    return stats


def first(condition, offset=0):
    indices = np.flatnonzero(condition)
    return int(indices[0])+offset if len(indices) else None


def result_for(binary, root, name, model, method, rate, horizon, doc=None, original=None, allow_realized=False):
    count = int(horizon*rate)+1
    home = root/"inputs"
    file, sidecar = home/(name+".s7diagram"), home/(name+".probes.json")
    if original:
        file.parent.mkdir(parents=True, exist_ok=True)
        file.write_bytes(original.read_bytes())
        sources = [{"name":"x","element":"eulerintegrator_1","port":0},
                   {"name":"y","element":"eulerintegrator_2","port":0}]
    else:
        doc = doc or document(model, method, rate, horizon)
        write_json(file, doc)
        sources = doc["probes"]
    write_json(sidecar, {"probes": sources})
    raw = root/"raw"/(name+".jsonl")
    meta, rows, terminal = trace_native(binary, file, sidecar, count, raw)
    result = {"id": name, "model": asdict(model), "method": method, "rate": rate, "horizon": horizon,
              "expected_publications": count, "publications": len(rows),
              "status": terminal["status"], "input_sha256": sha(file.read_bytes()),
              "raw": str(raw.relative_to(root)), "evidence_status": "empirical",
              "terminal": terminal}
    if meta["status"] == "compiled":
        if meta["rate"] != [rate, 1]:
            raise ValueError(f"{name}: expected rate {rate}, got {meta['rate']}")
        if meta["ports"] != [[p["element"], p["port"]] for p in sources]:
            raise ValueError(f"{name}: unexpected resolved ports")
        expected_states = {p["element"] for p in sources}
        if set(meta["memory_order"]) != expected_states:
            raise ValueError(f"{name}: unexpected memory membership: {meta['memory_order']}")
        if method == "gauss" and {s for region in meta["regions"] for s in region["states"]} != expected_states:
            raise ValueError(f"{name}: unexpected Gauss region state set")
        result["compile"] = {k: v for k,v in meta.items() if k != "resolved_schema"}
        result["resolved_schema_sha256"] = schema_sha(meta["resolved_schema"])
    if rows and allow_realized:
        actual = tuple(float.fromhex(x) for x in rows[0]["values"])
        if actual != model.initial:
            result["initial_conversion"] = {"requested": [x.hex() for x in model.initial],
                                            "realized": [x.hex() for x in actual]}
            model = replace(model, initial=actual)
        result["realized_model"] = asdict(model)
    if terminal["status"] == "complete":
        y = validate_publications(model, rows, rate, count)
        t = np.arange(count)/rate
        ref = np.column_stack((np.cos(t), np.sin(t))) if original else scored_grid(model, rate, count)
        result["metrics"] = ({"max_abs": abs(y-ref).max(axis=0).tolist()} if original else metrics(model, y, ref, rate))
    elif rows:
        validate_publications(model, rows, rate, len(rows))
        result["last_valid"] = rows[-1]
    return result, rows


def quick(binary, root):
    base = Model("logistic", "c00", (0.125,), (1.,))
    linear = Model("linear", "saved-gauss-oscillator", (1., 0.))
    original = REPO/"s7l2/examples/2int_osc_gauss_v2.s7diagram"
    control, _ = result_for(binary, root, "c00-linear-saved", linear, "gauss", 1000, 10, original=original)
    if max(control["metrics"]["max_abs"]) > float(PLAN["c00"]["linear_max_abs"]):
        raise ValueError("saved linear control exceeds its frozen bound")
    crosscheck(base, 32, 65)
    purpose = "c00-logistic"
    run, rows = result_for(binary, root, purpose, base, "euler", 32, 2)
    target = Fraction(PLAN["c00"]["logistic"]["max_abs"])
    cert = certify(base, rows, 32, 65, target)
    cert["input_sha256"] = run["input_sha256"]
    cert["raw_sha256"] = sha((root/run["raw"]).read_bytes())
    cert["replay"] = "python3 s7_numeric_correctness/run.py quick --build-dir s7l2/build-numeric-research"
    write_json(root/"c00-logistic-certificate.json", cert)

    repeated, repeat_rows = result_for(binary, root, purpose+"-repeat", base, "euler", 32, 2)
    if repeat_rows != rows or repeated["metrics"] != run["metrics"]:
        raise ValueError("fresh runtime changed F64 publications or metrics")
    for label, broken in [("stale sample", rows[1:]+rows[-1:]), ("short trace", rows[:-1])]:
        try:
            validate_publications(base, broken, 32, 65)
        except ValueError:
            continue
        raise AssertionError(f"{label} escaped validation")
    wrong_doc = document(pendulum(), "euler", 40, 1, sign=-1)
    wrong, wrong_trace = result_for(binary, root, "c00-wrong-sign", pendulum(), "euler", 40, 1, wrong_doc)
    if float.fromhex(wrong_trace[1]["values"][1]) <= 0 or wrong["metrics"]["max_abs"][1] < .1:
        raise AssertionError("wrong-sign negative control did not diverge as predicted")
    write_json(root/"c00-summary.json", {"saved_linear": control, "logistic": run,
               "repeat_match": True, "negative_controls": ["stale sample", "short trace", "wrong sign"]})
    print(f"C00 harness passed. Logistic accuracy versus frozen target: {cert['classification']}.")


def fault_sweep(binary, root):
    model = pendulum(-1e-5)
    rows = []
    for rate, ulp, reverse in itertools.product(PLAN["c02"]["rates"], (-1,0,1), (False,True)):
        v = model.initial[1]
        if ulp != 0:
            v = math.nextafter(v, math.inf if ulp > 0 else -math.inf)
        realized = replace(model, initial=(0., v))
        name = f"c02-{rate}hz-{ulp:+d}ulp-{'vq' if reverse else 'qv'}"
        doc = document(realized, "trap", rate, 100, name="trapezoid_fault", reverse=reverse)
        result, trace = result_for(binary, root, name, realized, "trap", rate, 100, doc)
        result["offset_ulp"], result["reverse"] = ulp, reverse
        if result["status"] == "step_failed":
            result["diagnosis"] = diagnose(trace, result["terminal"], rate)
        rows.append(result)
    write_json(root/"c02-summary.json", rows)
    print(f"C02 saved {len(rows)} runs, {sum(row['status']=='step_failed' for row in rows)} failed solves")


def experiments(mode):
    for delta in PLAN["c01"]["deltas"] + [None]:
        for lifted in (False,True):
            # Exact lifted bottom launch has binary-exact (s,c)=(0,1).
            if lifted and delta is None:
                continue
            methods = ["euler", "trap", "gauss"] + ([] if lifted else ["cromer"])
            for rate, method in itertools.product(PLAN["c01"]["rates"], methods):
                yield pendulum(delta, lifted), method, rate, 100
    if mode == "pendulum":
        return
    c = PLAN["c03"]
    for a, r, rate, method in itertools.product(c["growth"],c["radii"],c["rates"],("euler","trap","gauss")):
        yield Model("stuart", f"a{a}-r{r}", (float(r),0.), (float(a),math.tau)), method, rate, 50
    c = PLAN["c04"]
    for A, rate, method in itertools.product(c["amplitudes"], c["rates"], ("euler","cromer","trap","gauss")):
        yield Model("duffing", f"A{A}", (float(A),0.)), method, rate, 200
    c = PLAN["c05"]
    for r, x, rate, method in itertools.product(c["growth"], c["initial"], c["rates"], ("euler","trap","gauss")):
        yield Model("logistic", f"r{r}-x{x}", (float(x),), (float(r),)), method, rate, 16


def sweep(binary, root, mode):
    results = []
    checked = set()
    for model, method, rate, horizon in experiments(mode):
        name = f"{model.case}-{model.variant}-{'lift' if model.lifted else 'direct'}-{method}-{rate}hz"
        try:
            if model not in checked:
                crosscheck(model, rate, int(horizon*rate)+1)
                checked.add(model)
            row, trace = result_for(binary, root, name, model, method, rate, horizon)
            if row["status"] == "complete" and model.case == "duffing":
                n = rate*20+1
                y = np.array([[float.fromhex(x) for x in point["values"]] for point in trace[:n]])
                row["short_horizon"] = metrics(model, y, scored_grid(model,rate,n),rate)
            if row["status"] == "complete" and model.case == "pendulum" and model.variant in ("-1e-05","+1e-05") and rate == 20:
                try:
                    cert = certify(model, trace, rate, rate*horizon+1, Fraction("0.1"))
                    cert.update({"model": asdict(model), "input_sha256": row["input_sha256"],
                                 "raw_sha256": sha((root/row["raw"]).read_bytes())})
                    write_json(root/"certificates"/f"{name}.json", cert)
                    row["certificate"] = f"certificates/{name}.json"
                except ArithmeticError as exception:
                    row["certificate_error"] = str(exception)
        except (ValueError, RuntimeError, ArithmeticError, subprocess.TimeoutExpired) as exception:
            row = {"id":name, "model":asdict(model), "method":method, "rate":rate,
                   "horizon":horizon, "status":"harness_error", "error":str(exception)}
        results.append(row)
        if len(results) % 20 == 0:
            print(f"{len(results)} rows. Latest: {name} {row['status']}", flush=True)
            write_json(root/f"{mode}-summary.json", results)
    write_json(root/f"{mode}-summary.json", results)
    errors = sum(row["status"]=="harness_error" for row in results)
    print(f"{len(results)} rows stored, {errors} harness errors.")
    if errors:
        raise SystemExit(1)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("mode", choices=("quick", "sweep", "fault", "pendulum"))
    parser.add_argument("--build-dir", type=Path, default=REPO/"s7l2/build-numeric-research")
    parser.add_argument("--output", type=Path, default=ROOT/"out")
    args = parser.parse_args()
    binary = args.build_dir.resolve()/"s7-research-trace"
    if not binary.is_file():
        parser.error(f"missing {binary}; run build-trace.sh")
    if args.mode == "quick":
        subprocess.run(["ctest","--test-dir",str(args.build_dir.resolve()),"--no-tests=error",
                        "--output-on-failure","-R","^s7core_local_conformance_(ab|ba)$"],check=True)
        quick(binary, args.output.resolve())
    elif args.mode == "fault":
        fault_sweep(binary, args.output.resolve())
    else:
        sweep(binary, args.output.resolve(), args.mode)
if __name__ == "__main__":
    main()
