# SPDX-License-Identifier: GPL-3.0-or-later
"""Audit matched-Gauss accuracy losses and isolate the stage rounding allowance."""

import argparse
from concurrent.futures import ProcessPoolExecutor
from fractions import Fraction
from pathlib import Path

from flint import ctx

from investigate_losses import (
    HERE, RESEARCH, collect, joint_interval, load_trace, model_for, read, reference,
    score_trace, scoring_model, state_digest, verified_builds, write_json,
)
from certificate import compare, positive_ratio
from run import trace_native


def case_map():
    return {entry["id"]: entry for entry in read(HERE/"plan.json")["cases"]}


def saved_scores():
    return {(row["case"], row["rate"], row["label"]): row for row in read(HERE/"results/accuracy.json")}


def exact_interval(interval):
    return tuple(map(Fraction, interval))


def recorded_interval(case, measurement):
    return tuple(map(str, joint_interval(case, measurement)))


def score_replay(binary, root, case, model, rate, analytic, bands):
    record = collect(binary, model, "gauss", rate, case["horizon"], root)
    states, record = load_trace(root, record, model)
    if record["status"] != "complete":
        return record, states, None
    measurement = score_trace(case, scoring_model(case), states, analytic, rate, 1, bands)
    if measurement["observable_issues"] or measurement.get("band_counts") != bands:
        raise ArithmeticError(f'{case["id"]}: the scoring observable or motion regime changed')
    return record, states, measurement


def audit(builds, out):
    study = read(RESEARCH/"nonlinear_accuracy_followup/plan.json")
    verified_builds(builds, study)
    cases, baseline = case_map(), saved_scores()
    nonlinear = read(RESEARCH/"nonlinear_accuracy_followup/results/accuracy.json")["rows"]
    tolerance = read(RESEARCH/"gauss_tolerance_followup/results/accuracy.json")["rows"]
    principal = read(out/"losses.json")["rows"]
    nonlinear_index = {(r["case"], r["rate"], r["variant"]): r for r in nonlinear}
    pendulum_index = {(r["delta"], r["rate"], r["variant"]): r for r in tolerance}
    loss_index = {(r["case"], r["rate_hz"]): r for r in principal}
    pairs = read(HERE/"results/selections.json")["same_rate"]
    audited = []
    for pair in pairs:
        a, b = pair["pair"]
        if not (a.startswith("s7-gauss") and b.startswith("native-gauss") and pair["winner"]==b):
            continue
        name, rate = pair["case"], pair["rate"]
        case = cases[name]
        source = baseline[name,rate,a]
        native = baseline[name,rate,b]
        production = joint_interval(case, source["measurement"])
        independent = joint_interval(case, native["measurement"])
        if (name, rate) in loss_index:
            chosen = loss_index[name,rate]["variants"]["near-floor"]
            candidate = joint_interval(case, chosen["measurement"])
            evidence = "losses.json"
        elif (name, rate, "near-floor") in nonlinear_index:
            chosen = nonlinear_index[name,rate,"near-floor"]
            original = nonlinear_index[name,rate,"production"]
            if compare(production, joint_interval(case, original["measurement"])) != "inconclusive":
                raise ArithmeticError("The archived nonlinear baseline differs from the comparison")
            candidate = joint_interval(case, chosen["measurement"])
            evidence = "nonlinear_accuracy_followup/results/accuracy.json"
        elif case["family"]=="pendulum" and (case["delta"], rate, "near-floor") in pendulum_index:
            chosen = pendulum_index[case["delta"],rate,"near-floor"]
            original = pendulum_index[case["delta"],rate,"production"]
            if compare(production, exact_interval(original["analytic_angle_error"]["interval_rad"])) != "inconclusive":
                raise ArithmeticError("The archived pendulum baseline differs from the comparison")
            candidate = exact_interval(chosen["analytic_angle_error"]["interval_rad"])
            evidence = "gauss_tolerance_followup/results/accuracy.json"
        else:
            with ctx.workprec(192):
                model = model_for(case, a)
                analytic, bands = reference(case, rate)
                root = out/"traces"/f"audit-{name}-{rate}hz"
                original, states, _ = score_replay(builds/"production/trace", root/"production", case, model, rate, analytic, bands)
                if original["status"] != "complete" or state_digest(states) != source["states_sha256"]:
                    raise ArithmeticError("The fresh baseline does not match the published comparison")
                _, _, measurement = score_replay(builds/"near-floor/trace", root/"near-floor", case, model, rate, analytic, bands)
                candidate = joint_interval(case, measurement)
            evidence = "fresh case replay"
        audited.append({"case": name, "rate_hz": rate,
                        "production_error": list(map(str, production)), "independent_gauss_error": list(map(str, independent)),
                        "tightened_error": list(map(str, candidate)), "source": evidence,
                        "production_to_independent_ratio": list(map(str, positive_ratio(production, independent))),
                        "tightened_to_production_ratio": list(map(str, positive_ratio(candidate, production))),
                        "tightened_vs_independent": compare(candidate, independent)})
    write_json(out/"matched-gauss-losses.json", {"rows": audited})
    print(f"Checked tolerance sensitivity on {len(audited)} losses to matched independent Gauss.", flush=True)


def floor_case(plan, out, baseline, principal, variants, case):
    rate = plan["rate_hz"]
    model = model_for(case, "s7-gauss-lifted")
    lifted = baseline[case["id"],rate,"native-rk4-lifted"]["measurement"]
    direct = baseline[case["id"],rate,"native-rk4-direct"]["measurement"]
    rows = {}
    with ctx.workprec(192):
        analytic, bands = reference(case, rate)
        for variant in plan["variants"]:
            name = variant["id"]
            record, _, measurement = score_replay(variants/name/"trace",
                                                   out/"traces"/f'{case["id"]}-{rate}hz'/name,
                                                   case, model, rate, analytic, bands)
            entry = {"status": record["status"], "publications": record["publications"]}
            if measurement is not None:
                interval = joint_interval(case, measurement)
                entry.update(measurement=measurement, newton_iterations=record["terminal"]["newton_iterations"],
                             graph_sha256=record["input_sha256"], trajectory_sha256=record["trajectory_sha256"],
                             comparison_with_lifted_rk4=compare(interval, joint_interval(case, lifted)),
                             comparison_with_direct_rk4=compare(interval, joint_interval(case, direct)))
            else:
                entry["failure"] = record["terminal"]
            rows[name] = entry
    existing = principal[case["id"],rate]["variants"]["near-floor"]
    if rows["floor-16"]["trajectory_sha256"] != existing["trajectory_sha256"]:
        raise ArithmeticError("The rounding-allowance baseline differs from the tolerance replay")
    return {"case": case["id"], "rate_hz": rate, "runs": rows, "lifted_rk4": lifted, "direct_rk4": direct}


def large_state(variants, plan, out):
    fixture = RESEARCH/"gauss_tolerance_followup/fixtures"
    initial = 1000000.0001
    expected = 1000000+(13/43)*(initial-1000000)
    observations = {}
    for row in plan["variants"]:
        label = row["id"]
        _, trace, terminal = trace_native(variants/label/"trace", fixture/"large-state.s7diagram",
                                          fixture/"large-state.probes.json", 2, out/"traces"/f"large-state-{label}.jsonl")
        error = None
        if terminal["status"]=="complete":
            if len(trace) != 2 or float.fromhex(trace[0]["values"][0]) != initial:
                raise ValueError("The large-state fixture has an unexpected initial publication")
            error = abs(float.fromhex(trace[-1]["values"][0])-expected)
        outcome = {"status": terminal["status"], "expected_pade_endpoint": expected, "endpoint_error": error,
                   "passed": error is not None and error <= 2e-6}
        if error is None:
            outcome["failure"] = terminal
        observations[label] = outcome
    return observations


def floor_scan(plan, variants, out):
    verifies = verified_builds(variants, plan)
    cases = case_map()
    primary = {(row["case"],row["rate_hz"]):row for row in read(out/"losses.json")["rows"]}
    baseline = saved_scores()
    with ProcessPoolExecutor(max_workers=len(plan["cases"])) as pool:
        tasks = [pool.submit(floor_case, plan, out, baseline, primary, variants, cases[case])
                 for case in plan["cases"]]
        rows = [task.result() for task in tasks]
    write_json(out/"floor-sweep.json", {"rows": rows, "large_state": large_state(variants, plan, out),
                                      "revision": verifies["revision"]})


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("mode", choices=("audit", "floor"))
    parser.add_argument("--out", type=Path, default=RESEARCH/"out/rk4-comparison/losses")
    parser.add_argument("--variants", type=Path)
    args = parser.parse_args()
    if args.mode=="audit":
        audit(args.variants or RESEARCH/"out/gauss-tolerance-followup/builds", args.out)
    else:
        floor_scan(read(HERE/"loss_floor_plan.json"),
                   args.variants or RESEARCH/"out/rk4-comparison/loss-floors/builds", args.out)


if __name__ == "__main__":
    main()
