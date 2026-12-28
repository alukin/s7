#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Sweep F64 Gauss tolerance, rate, accuracy and native cost beyond the pendulum."""

import argparse
from concurrent.futures import ProcessPoolExecutor, as_completed
from fractions import Fraction
import hashlib
import json
import math
import os
from pathlib import Path
import subprocess
import sys

from flint import arb, ctx

HERE = Path(__file__).resolve().parent
RESEARCH = HERE.parent
sys.path.insert(0, str(RESEARCH / "separatrix_followup"))

from cost import collect, publication_rows, timing_summary
from models import Model
from observables import Duffing, Stuart, reference_grid
from run import read, sha, write_json


def cases(plan):
    for amplitude in plan["duffing"]["amplitudes"]:
        yield Model("duffing", f"A{amplitude:g}", (float(amplitude), 0.0)), plan["duffing"]["duration"]
    for setting in plan["stuart_landau"]["cases"]:
        a, radius = setting["a"], setting["radius"]
        yield Model("stuart", f"a{a:g}-r{radius:g}", (float(radius), 0.0), (float(a), math.tau)), plan["stuart_landau"]["duration"]


def case_id(model):
    return f"{model.case}-{model.variant}"


def key(row):
    return row["case"], row["rate"], row["variant"]


def verified_builds(builds, plan):
    config = read(builds / "builds.json")
    if config["revision"] != plan["baseline_sha"]:
        raise ValueError("Runtime revision differs from the frozen plan")
    installed = {r["id"]:r for r in config["variants"]}
    for treatment in plan["variants"]:
        variant = treatment["id"]
        for setting in ("atol_rtol", "rounding_factor"):
            if installed[variant][setting] != treatment[setting]:
                raise ValueError(f"{variant}: unexpected solver settings")
        location = builds / variant
        if (sha((location / "libs7core.so.0").read_bytes()) != installed[variant]["library_sha256"]
            or sha((location / "trace").read_bytes()) != config["trace_sha256"]):
            raise ValueError(f"{variant}: experiment binary failed its integrity check")
    if sha((builds / "original-build/libs7core.so.0").read_bytes()) != config["original_library_sha256"]:
        raise ValueError("Original-build control differs from the recorded library")
    return config


def load_trace(root, record, model):
    values = []
    fingerprint = hashlib.sha256()
    for row in publication_rows(root, record, model):
        if "n" not in row:
            terminal = row
            continue
        point = tuple(float.fromhex(v) for v in row["values"])
        if len(point) != len(model.initial) or not all(map(math.isfinite, point)):
            raise ArithmeticError(f'{record["id"]}: unexpected probe count or nonfinite F64 probe value')
        fingerprint.update((":".join(row["values"])+"\n").encode())
        values.append(point)
        endpoint = row["values"]
    codes = {"complete": 0, "step_failed": 4, "validation_rejected": 3}
    if record["returncode"] != codes.get(terminal["status"]):
        raise RuntimeError(f"Unexpected trace status {terminal}: {record}")
    return values, {**record, "terminal": terminal, "status": terminal["status"], "publications": len(values),
                    "endpoint": endpoint if values else None, "trajectory_sha256": fingerprint.hexdigest()}


def controlling_errors(model, measured):
    first = "amplitude_normalized_position" if model.case == "duffing" else "radius"
    return [measured[first], measured["phase_rad"]]


def classifications(model, row, measurement, targets):
    answers = {}
    for target in targets:
        status = "unscored"
        if row["status"] == "complete":
            budget = Fraction(target)
            metrics = controlling_errors(model, measurement)
            if measurement["observable_issues"] or not all(m["count"] for m in metrics):
                status = "inconclusive"
            elif any(Fraction(metric["interval"][0]) > budget for metric in metrics):
                status = "fail"
            elif all(Fraction(metric["interval"][1]) <= budget for metric in metrics):
                status = "pass"
            else:
                status = "inconclusive"
        answers[target] = status
    return answers


def scan_case(model, duration, plan, builds, out):
    ident = case_id(model)
    largest = max(plan["rates"])
    rate_grid = reference_grid(model, largest, duration)
    outcomes, controls = [], []
    for rate in plan["rates"]:
        if largest % rate:
            samples_on_grid = reference_grid(model, rate, duration)
            stride = 1
        else:
            samples_on_grid = rate_grid
            stride = largest // rate
        known = {}
        for treatment in plan["variants"]:
            name = treatment["id"]
            root = out / "traces" / name / ident
            record = collect(builds / name / "trace", model, "gauss", rate, duration, root)
            samples, row = load_trace(root, record, model)
            if f"{ident}-{rate}hz" in plan["original_controls"] and name == "production":
                original_root = out / "traces" / "original-build" / ident
                original = collect(builds / "original-build/trace", model, "gauss", rate, duration, original_root)
                _, original_row = load_trace(original_root, original, model)
                evidence = ("input_sha256", "trajectory_sha256", "status")
                match = (all(original_row[k] == row[k] for k in evidence)
                         and original_row["terminal"]["newton_iterations"] == row["terminal"]["newton_iterations"])
                if not match:
                    raise ArithmeticError(f"Relinked production runtime differs at {ident}, {rate} Hz")
                controls.append({"case": ident, "rate": rate, "bit_identical": match,
                                 "trajectory_sha256": row["trajectory_sha256"]})
            digest = row["trajectory_sha256"]
            if digest not in known:
                observable = (Duffing(model, samples_on_grid, rate, stride, duration) if model.case == "duffing"
                              else Stuart(model, samples_on_grid, rate, stride, plan["stuart_landau"]["late_window_start_in_a_times_t"]))
                for n, values in enumerate(samples):
                    observable.push(n, tuple(map(arb, values)))
                known[digest] = observable.report()
            measurement = known[digest]
            if outcomes and any(old["rate"] == rate and old["input_sha256"] != row["input_sha256"] for old in outcomes):
                raise ValueError(f"{ident} input bytes changed between tolerances at {rate} Hz")
            outcomes.append({**row, "case": ident, "family": model.case, "variant": name,
                             "parameters": list(model.parameters), "initial": list(model.initial),
                             "duration": duration, "measurement": measurement,
                             "classification": classifications(model, row, measurement, plan["targets"])})
    return outcomes, controls


def scan_worker(model, duration, plan, builds, out):
    with ctx.workprec(plan["precision_bits"]):
        return scan_case(model, duration, plan, builds, out)


def scan(plan, builds, out, jobs):
    verified_builds(builds, plan)
    all_rows, all_controls = [], []
    ordering = {r["id"]: idx for idx,r in enumerate(plan["variants"])}
    with ProcessPoolExecutor(max_workers=jobs) as pool:
        futures = {pool.submit(scan_worker, model, duration, plan, builds, out):case_id(model)
                   for model, duration in cases(plan)}
        for future in as_completed(futures):
            results, controls = future.result()
            all_rows.extend(results)
            all_controls.extend(controls)
            all_rows.sort(key=lambda row: (row["case"],row["rate"],ordering[row["variant"]]))
            all_controls.sort(key=lambda row: (row["case"],row["rate"]))
            write_json(out/"accuracy.json", {"rows": all_rows, "original_build_checks": all_controls})
            print(f'{futures[future]}: {len(results)} runs, {sum(r["status"]=="complete" for r in results)} complete',
                  flush=True)


def equilibrium(plan, builds, out):
    fixture = RESEARCH / "gauss_tolerance_followup" / "fixtures"
    result = []
    for variant in plan["variants"]:
        name = variant["id"]
        trace = subprocess.run([builds/name/"trace", fixture/"large-state.s7diagram",
                                fixture/"large-state.probes.json", "2"], capture_output=True, text=True, check=False)
        lines = [json.loads(line) for line in trace.stdout.splitlines()]
        terminal = lines[-1] if lines else {"status": "missing"}
        publications = [row for row in lines if "n" in row]
        # The scalar decay has h*lambda=-10, giving the Gauss [2/2] Padé multiplier 13/43.
        initial = 1000000.0001
        endpoint = 1000000 + (13/43)*(initial-1000000)
        error = (abs(float.fromhex(publications[1]["values"][0])-endpoint)
                 if len(publications) == 2 and float.fromhex(publications[0]["values"][0]) == initial else None)
        result.append({"variant": name, "returncode": trace.returncode,
                       "terminal": terminal, "publications": publications,
                       "pade_endpoint": endpoint, "absolute_endpoint_error": error})
    write_json(out/"equilibrium.json", result)
    if any(row["returncode"] or row["terminal"]["status"] != "complete" or row["absolute_endpoint_error"] is None
           or row["absolute_endpoint_error"] > 2e-6 for row in result):
        raise ArithmeticError("A fixed-rounding-floor variant failed the stiff-equilibrium qualification")
    print(f"All {len(result)} variants completed the stiff-equilibrium fixture.", flush=True)


def measure_one(row, repetitions, warmups, builds, out):
    root = out/"traces"/row["variant"]/row["case"]
    output = json.loads(subprocess.check_output([
        builds/row["variant"]/"trace", root/row["diagram"], root/row["probes"],
        str(row["publication_count"]), "--benchmark", str(warmups), str(repetitions)
    ], text=True, timeout=180))
    runs = output["runs"]
    if (output["status"]!="benchmark_complete" or output["publications"]!=row["publication_count"]
        or len(runs)!=repetitions):
        raise RuntimeError(f"Unexpected timing data for {key(row)}")
    for run in runs:
        if (run["endpoint"]!=row["endpoint"]
            or run["newton_iterations"]!=row["terminal"]["newton_iterations"]):
            raise ArithmeticError(f"Benchmark differs from scored trajectory for {key(row)}")
    return runs


def measure(plan, builds, out, cpu):
    verified_builds(builds, plan)
    settings = plan["timing"]
    os.sched_setaffinity(0, {cpu})
    accuracy = read(out/"accuracy.json")["rows"]
    expected_count = sum(1 for _ in cases(plan))*len(plan["rates"])*len(plan["variants"])
    if len(accuracy) != expected_count:
        raise ValueError("The accuracy matrix is incomplete")
    rows = [r for r in accuracy if r["status"]=="complete"]
    samples = {key(row):[] for row in rows}
    for reverse, repetitions, warmups in ((False, 4, settings["warmups"]), (True, settings["repetitions"]-4, 1)):
        for row in reversed(rows) if reverse else rows:
            if repetitions:
                samples[key(row)].extend(measure_one(row,repetitions,warmups,builds,out))
    results = [{"case":case,"rate":rate,"variant":variant,"cpu":cpu,"repetitions":len(runs),
                "stepping_time":timing_summary([run["stepping_ns"] for run in runs]),"runs":runs}
               for (case,rate,variant),runs in samples.items()]
    write_json(out/"timing.json",results)
    print(f"Timed {len(results)} complete configurations.", flush=True)


def select(plan, out):
    rows = read(out/"accuracy.json")["rows"]
    cost = {key(r):r for r in read(out/"timing.json")}
    winners = []
    conflicts = []
    for model,_ in cases(plan):
        ident = case_id(model)
        group = [r for r in rows if r["case"]==ident]
        for budget in plan["targets"]:
            eligible = sorted([r for r in group if r["classification"][budget]=="pass" and key(r) in cost],
                              key=lambda r:cost[key(r)]["stepping_time"]["median_ns"])
            def entry(row):
                if row is None:
                    return None
                return {"variant": row["variant"],"rate":row["rate"],"time":cost[key(row)]["stepping_time"],
                        "measurement":row["measurement"]}
            original = next((r for r in eligible if r["variant"]=="production"), None)
            tighter = next((r for r in eligible if r["variant"]!="production"), None)
            earliest = lambda items: min((r["rate"] for r in items),default=None)
            winner = entry(eligible[0]) if eligible else None
            overlap = None
            if original and tighter:
                a,b = (cost[key(r)]["stepping_time"] for r in (original,tighter))
                overlap = max(a["min_ns"],b["min_ns"]) <= min(a["max_ns"],b["max_ns"])
            winners.append({"case":ident,"target":budget,"winner":winner,"eligible":len(eligible),
                            "production":entry(original),"tighter":entry(tighter),"timing_ranges_overlap":overlap,
                            "earliest_passing_rate_by_variant":{
                                v["id"]:earliest(r for r in eligible if r["variant"]==v["id"]) for v in plan["variants"]}})
        for rate in plan["rates"]:
            ordered=[next(r for r in group if r["rate"]==rate and r["variant"]==v["id"]) for v in plan["variants"]]
            for budget in plan["targets"]:
                if any(a["classification"][budget]=="pass" and b["classification"][budget]=="fail"
                       for a,b in zip(ordered,ordered[1:])):
                    conflicts.append({"case":ident,"rate":rate,"target":budget,
                                      "classification":[r["classification"][budget] for r in ordered]})
    write_json(out/"selection.json",{"rows":winners,"pass_to_fail_with_tightening":conflicts})


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument("mode",choices=("scan","measure","select","equilibrium"))
    parser.add_argument("--plan",type=Path,default=HERE/"plan.json")
    parser.add_argument("--builds",type=Path,default=RESEARCH/"out/gauss-tolerance-followup/builds")
    parser.add_argument("--out",type=Path,default=RESEARCH/"out/nonlinear-accuracy-followup")
    parser.add_argument("--jobs",type=int,default=4)
    parser.add_argument("--cpu",type=int)
    args=parser.parse_args()
    if args.jobs<1:
        parser.error("--jobs must be positive")
    plan=read(args.plan)
    builds,out=args.builds.resolve(),args.out.resolve()
    out.mkdir(parents=True,exist_ok=True)
    if args.mode=="scan":
        scan(plan,builds,out,args.jobs)
    elif args.mode=="measure":
        measure(plan,builds,out,args.cpu if args.cpu is not None else plan["timing"]["cpu"])
    elif args.mode=="select":
        select(plan,out)
    else:
        verified_builds(builds,plan)
        equilibrium(plan,builds,out)


if __name__=="__main__":
    main()
