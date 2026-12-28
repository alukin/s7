#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Score the preregistered confirmation configurations absent from the main matrix."""
import argparse
from fractions import Fraction
from pathlib import Path

from certificate import certify
from models import Model, pendulum
from run import REPO, ROOT, read, result_for, write_json


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build-dir",type=Path,default=REPO/"s7l2/build-numeric-research")
    parser.add_argument("--output",type=Path,default=ROOT/"out"/"confirmation")
    args=parser.parse_args()
    plan=read(ROOT/"confirmation-plan.json")
    trace_binary=args.build_dir.resolve()/"s7-research-trace"
    results=[]
    for case in plan["cases"]:
        ident=case["id"]
        model=(pendulum(case["delta"],case["lifted"]) if case["model"]=="pendulum"
               else Model(case["model"],ident,tuple(case["initial"]),tuple(case.get("params",()))))
        rate=case["rate"]
        row,trace=result_for(trace_binary,args.output,ident,model,case["method"],rate,case["horizon"])
        if row["status"]=="complete":
            evidence=certify(model,trace,rate,case["horizon"]*rate+1,Fraction(case["target"]))
            counts=evidence["sampled_odd_pi_band_changes"]
            if counts is not None:
                positive=counts["recorded_positive_negative"][0]
                row["regime_matches"]=(counts["recorded_positive_negative"]==counts["reference_positive_negative"]
                                       and (positive>0 if case.get("requires_positive_crossing")
                                            else positive==case.get("positive_crossings",positive)))
            row["certificate"]=evidence
        results.append(row)
    write_json(args.output/"summary.json",results)
    print({row["id"]:row.get("certificate",{}).get("classification",row["status"]) for row in results})


if __name__=="__main__":
    main()
