#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Pair native scalar controls with saved S7 research sweeps."""
import argparse
import dataclasses
import json
from pathlib import Path
import subprocess

import numpy as np

from models import Model
from reference import scored_grid
from run import metrics, read, write_json


def native_command(binary, model, method, rate, count):
    params = (*model.parameters,0.,0.)[:2]
    return [binary, model.case, method, str(rate), str(count),
            *(float(x).hex() for x in (*params,*model.initial))]


def native(binary, model, method, rate, count, path):
    command = native_command(binary, model, method, rate, count)
    with path.open("w") as output:
        process = subprocess.run(command, stdout=output, stderr=subprocess.PIPE, text=True,
                                 timeout=180, check=False)
    lines = path.read_text().splitlines()
    if not lines or process.returncode not in (0,4):
        raise RuntimeError(f"control exited {process.returncode}: {process.stderr}")
    status, *detail = lines[-1].split()
    record = {"status":status, "publications":len(lines)-1, "raw":str(path.name)}
    if status == "failed":
        record.update(attempted_index=int(detail[0]), failure=detail[1])
        return record, None
    fields = [line.split() for line in lines[:-1]]
    if any(int(row[0]) != n or len(row) != len(model.initial)+1 for n, row in enumerate(fields)):
        raise ValueError("scalar control publication index or shape mismatch")
    y = np.array([[float.fromhex(x) for x in row[1:]] for row in fields])
    if len(y)!=count or not np.array_equal(y[0],model.initial) or not np.isfinite(y).all():
        raise ValueError("scalar control publication mismatch")
    step_ns, evaluations, solves = map(int,detail)
    record.update(stepping_ns=step_ns, derivative_vectors=evaluations, linear_solves=solves)
    return record, y


def model_from(obj):
    return Model(obj["case"], obj["variant"], tuple(obj["initial"]), tuple(obj["parameters"]), obj["lifted"])


def samples(path):
    return np.array([[float.fromhex(x) for x in row["values"]] for row in
                     map(json.loads,path.read_text().splitlines()) if "n" in row])


def compare(binary, s7, destination):
    rows = read(s7/"sweep-summary.json")
    known = {}
    output = []
    trace_dir = destination/"native"
    trace_dir.mkdir(parents=True,exist_ok=True)
    for row in rows:
        m = model_from(row["model"])
        rate,horizon,method = (row[k] for k in ("rate","horizon","method"))
        count=rate*horizon+1
        key=(m,rate,horizon)
        methods=(method,) if key in known else (method,"rk4")
        for control in methods:
            tag=row["id"].replace(f"-{method}-{rate}hz",f"-{control}-{rate}hz")
            try:
                rec,y=native(binary,m,control,rate,count,trace_dir/f"{tag}.txt")
                rec.update(id=tag, model=dataclasses.asdict(m), rate=rate, horizon=horizon, method=control)
                if y is not None:
                    ref=scored_grid(m,rate,count)
                    rec["metrics"]=metrics(m,y,ref,rate)
                    if control==method and row["status"]=="complete":
                        native_y=samples(s7/row["raw"])
                        rec["s7_scalar_max_difference"]=np.max(abs(y-native_y),axis=0).tolist()
                        rec["s7_scalar_equal_values"]=bool(np.array_equal(y,native_y))
                output.append(rec)
            except (RuntimeError,ValueError,ArithmeticError) as error:
                output.append({"id":tag,"status":"harness_error","message":str(error)})
        known[key]=True
        if len(output)%50==0:
            print(f"{len(output)} native result rows",flush=True)
    write_json(destination/"native-summary.json",output)
    print(f"{len(output)} native result rows stored in {destination}")
    if any(row["status"]=="harness_error" for row in output):
        raise SystemExit(1)


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build-dir",type=Path,required=True)
    parser.add_argument("--s7-results",type=Path,required=True)
    parser.add_argument("--output",type=Path,required=True)
    args=parser.parse_args()
    compare(args.build_dir.resolve()/"s7-research-control",args.s7_results,args.output)


if __name__=="__main__":
    main()
