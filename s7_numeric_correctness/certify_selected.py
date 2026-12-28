#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Certify selected complete S7 and scalar traces and compare their error bounds."""
import argparse
from fractions import Fraction
import json
from pathlib import Path

from certificate import certify, compare
from controls import model_from
from reference import crosscheck
from run import read, sha, write_json


def selected(ident):
    return (ident.startswith(("pendulum--1e-05-","pendulum-+1e-05-"))
            and ident.endswith(("-5hz","-20hz","-160hz"))) or ident in {
        "duffing-A1-direct-trap-80hz","duffing-A1-direct-gauss-80hz",
        "duffing-A1-direct-cromer-80hz","stuart-a2-r0.125-direct-gauss-160hz",
        "stuart-a2-r0.125-direct-euler-160hz","logistic-r4-x0.125-direct-euler-2hz",
    }


def work(root):
    references={}
    results={}
    for file, backend in (("sweep-summary.json", "s7"), ("native-summary.json", "scalar")):
        for run in read(root/file):
            ident=run["id"]
            if run["status"]!="complete" or not selected(ident):
                continue
            model=model_from(run["model"])
            key=(model,run["rate"],run["publications"])
            if key not in references:
                crosscheck(*key)
                references[key]=True
            if backend=="s7":
                raw=root/run["raw"]
                lines=[row for row in map(json.loads,raw.read_text().splitlines()) if "n" in row]
            else:
                raw=root/"native"/run["raw"]
                lines=[{"n":n,"step":n+1,"values":line.split()[1:]}
                       for n,line in enumerate(raw.read_text().splitlines()[:-1])]
            targets={"pendulum":"0.1","duffing":"0.001","stuart":"0.001","logistic":"0.003"}
            entry={"backend":backend,"raw_sha256":sha(raw.read_bytes()),"model":run["model"],
                   "raw_path":str(raw.relative_to(root)),
                   "input_sha256":run.get("input_sha256"),"method":run["method"],
                   "replay":"python3 s7_numeric_correctness/certify_selected.py s7_numeric_correctness/out"}
            try:
                entry.update(certify(model,lines,run["rate"],run["publications"],
                                     Fraction(targets[model.case])))
            except ArithmeticError as error:
                entry.update({"classification":"inconclusive","reason":str(error)})
            write_json(root/"selected-certificates"/f"{backend}-{ident}.json",entry)
            results[(backend,ident)]=entry
    comparisons=[]
    for ident in sorted({ident for _,ident in results}):
        a,b=(results.get((back,ident),{}) for back in ("s7","scalar"))
        if not (a.get("component_error_intervals") and b.get("component_error_intervals")):
            continue
        interval=lambda run: list(map(Fraction,run["component_error_intervals"][0]))
        winner=compare(interval(a),interval(b))
        comparisons.append({"id":ident,"component":0,
                            "lower_sampled_error":{"a":"s7","b":"scalar","inconclusive":"inconclusive"}[winner]})
    write_json(root/"certified-comparisons.json",comparisons)
    print(f"Wrote {len(results)} certificate records and {len(comparisons)} matched comparisons")


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument("results",type=Path)
    work(parser.parse_args().results)


if __name__=="__main__":
    main()
