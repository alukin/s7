#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Measure representative matched Release kernels with clean initial state each time."""
import argparse
from pathlib import Path
import statistics
import tempfile

from controls import model_from, native
from run import read, trace_native, write_json


def summary(values):
    return {"min_ns":min(values),"median_ns":statistics.median(values),"max_ns":max(values)}


def benchmark(args):
    root=args.s7_results.resolve()
    binary=args.build_dir.resolve()/"s7-research-trace"
    control=args.build_dir.resolve()/"s7-research-control"
    selected={
        ("pendulum","-1e-05",True),("pendulum","+1e-05",False),
        ("duffing","A1",False),("stuart","a2-r0.125",False),
    }
    matching=[row for row in read(root/"sweep-summary.json")
              if (row["model"]["case"],row["model"]["variant"],row["model"]["lifted"]) in selected
              and row["status"]=="complete"]
    output=[]
    independent={}
    with tempfile.TemporaryDirectory(prefix="s7-numeric-timing-") as temporary:
        scratch=Path(temporary)
        for row in matching:
            ident=row["id"]
            count,method,rate=(row[k] for k in ("expected_publications","method","rate"))
            model=model_from(row["model"])
            file=root/"inputs"/(ident+".s7diagram")
            probes=file.with_suffix(".probes.json")
            checksum=0.
            data={"s7_step":[],"s7_compile":[],"s7_observe":[],"native_step":[]}
            for j in range(args.repetitions+1):
                header,values,end=trace_native(binary,file,probes,count,scratch/"s7.jsonl")
                ext,y=native(control,model,method,rate,count,scratch/"native.txt")
                if end["status"]!="complete":
                    raise ValueError(f"benchmark changed S7 classification for {ident}")
                checksum+=sum(float.fromhex(v) for v in values[-1]["values"])
                if y is not None:
                    checksum+=sum(y[-1,:])
                if j:
                    data["s7_step"].append(end["stepping_ns"])
                    data["s7_compile"].append(header["compile_ns"])
                    data["s7_observe"].append(end["observation_ns"])
                    if y is not None:
                        data["native_step"].append(ext["stepping_ns"])
            evaluated=[]
            if model.case=="pendulum":
                from models import pendulum
                evaluated.append((pendulum(float(model.variant)), "gauss"))
            evaluated.append((model,"rk4"))
            for external_model,external_method in evaluated:
                key=(external_model,external_method,rate,row["horizon"])
                if key in independent:
                    continue
                values=[]
                check=0.
                for rep in range(args.repetitions+1):
                    ext_result,ext_y=native(control,external_model,external_method,rate,count,
                                            scratch/"external.txt")
                    if ext_y is not None:
                        check+=sum(ext_y[-1,:])
                        if rep:
                            values.append(ext_result["stepping_ns"])
                independent[key]={"case":external_model.case,"variant":external_model.variant,
                      "lifted":external_model.lifted,"rate":rate,"method":external_method,
                      "publications":count,"repetitions":args.repetitions,"checksum":check,
                      "stepping":summary(values) if values else None,
                      "derivative_vectors":ext_result.get("derivative_vectors"),
                      "linear_solves":ext_result.get("linear_solves"),
                      "status":ext_result["status"]}
            output.append({"id":ident,"repetitions":args.repetitions,"checksum":checksum,
                           "rate":rate,"method":method,"publications":count,
                           "intervals":{key:summary(values) for key,values in data.items() if values},
                           "derivative_vectors":end["derivative_vectors"] if method=="gauss" else None,
                           "trial_newton_iterations":end["newton_iterations"] if method=="gauss" else None,
                           "native_derivative_vectors":ext.get("derivative_vectors"),
                           "native_linear_solves":ext.get("linear_solves")})
            print(ident,flush=True)
    write_json(args.output,output)
    write_json(args.output.with_name("timing-external.json"),list(independent.values()))


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build-dir",type=Path,required=True)
    parser.add_argument("--s7-results",type=Path,required=True)
    parser.add_argument("--output",type=Path,required=True)
    parser.add_argument("--repetitions",type=int,default=7)
    args=parser.parse_args()
    if args.repetitions<7:
        parser.error("at least seven timed repetitions are required")
    benchmark(args)


if __name__=="__main__":
    main()
