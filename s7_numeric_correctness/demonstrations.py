#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Generate and quantitatively qualify the six editable Studio demonstrations."""
import argparse
import itertools
import math
from pathlib import Path
import subprocess
import sys

import numpy as np

from models import Model, document, pendulum
from reference import scored_grid
from run import REPO, ROOT, metrics, read, trace_native, validate_publications, write_json

sys.path.insert(0, str(REPO/"s7l2/tools"))
import diagram_layout


def variants():
    yield "pendulum_below", pendulum(-1e-5), ("euler","cromer"), 40, 25
    yield "pendulum_above", pendulum(1e-5), ("cromer","trap"), 80, 25
    yield "pendulum_invariants", pendulum(-1e-5, True), ("gauss","trap"), 80, 25
    yield "stuart_landau_cycle", Model("stuart","a2-r0.125",(0.125,0.),(2.,math.tau)), ("euler","gauss"), 160, 10
    yield "duffing_hardening", Model("duffing","A1",(1.,0.)), ("cromer","gauss"), 80, 20
    yield "logistic_growth", Model("logistic","r4-x0.125",(0.125,),(4.,)), ("euler","gauss"), 4, 8


def diagram(name, model, methods, rate, seconds):
    base = document(model,methods[0],rate,seconds,name=name)
    base["schema"] = {"name":name, "elements":[], "connections":[]}
    base["probes"] = []
    layout = {"grid":{"step":20,"mm_per_step":5.291666666666667},
              "nodes":[], "wires":[], "text_frames":[]}
    offset = 0
    for method in methods:
        doc = document(model,method,rate,seconds)
        prefix = method+"_"
        nodes = doc["schema"]["elements"]
        for i, element in enumerate(nodes):
            element["id"] = prefix+element["id"]
            layout["nodes"].append({"id":element["id"], "position":[4+14*(i%4),offset+9+10*(i//4)]})
        base["schema"]["elements"].extend(nodes)
        for connection in doc["schema"]["connections"]:
            for end in ("from_element","to_element"):
                connection[end] = prefix+connection[end]
            base["schema"]["connections"].append(connection)
        probes = doc["probes"]
        for probe in probes:
            probe["name"] = f"{method} {probe['name']}"
            probe["element"] = prefix+probe["element"]
        base["probes"].extend(probes)
        observer=prefix+"scope"
        layout["nodes"].append({"id":observer,"type":"Scope","observer":True,
                                "title":f"{method} states","position":[63,offset+10],
                                "params":{"channel_count":len(probes),
                                          "channel_names":[probe["name"] for probe in probes]}})
        connections = [(c["from_element"],c["from_port"],c["to_element"],c["to_port"])
                       for c in doc["schema"]["connections"]]
        connections.extend((probe["element"],probe["port"],observer,index)
                           for index,probe in enumerate(probes))
        for source,out,target,inp in connections:
            layout["wires"].append({"id":f"w{len(layout['wires'])+1}", "bends":[],
                                    "from":{"port":[source,"out",out]},
                                    "to":{"port":[target,"in",inp]}})
        note = f"{method.upper()} · {rate} Hz · {seconds} s\nInitial state {model.initial}"
        layout["text_frames"].append({"id":f"note_{method}","position":[4,offset+1],
                                      "params":{"text":note,"width":760,"height":88,"font_size":14}})
        offset += 21+10*((len(nodes)-1)//4)
    base["diagram"]=layout
    diagram_layout.fit(base)
    return base


def save(directory):
    directory.mkdir(parents=True,exist_ok=True)
    for fields in variants():
        write_json(directory/(fields[0]+".s7diagram"),diagram(*fields))


def check(binary, directory, out):
    results=[]
    index=(directory/"README.md").read_text()
    found={file.name for file in directory.glob("*.s7diagram")}
    expected={name+".s7diagram" for name,*_ in variants()}
    if found!=expected or any(f'({file})' not in index for file in found):
        raise ValueError("diagram index does not cover the exact research collection")
    for tag,model,methods,rate,seconds in variants():
        file=directory/(tag+".s7diagram")
        doc=read(file)
        subprocess.run([sys.executable, REPO/"tools/ai/validate_diagram.py", "--diagram", file],
                       stdout=subprocess.DEVNULL,check=True)
        layout=doc["diagram"]
        counts=diagram_layout._port_counts(layout["wires"])
        boxes=[]
        for node in layout["nodes"]:
            x,y=node["position"]
            w,h=diagram_layout.node_size(node,counts)
            boxes.append((node["id"],x,y,x+w,y+h))
        for frame in layout.get("text_frames",[]):
            x,y=frame["position"]
            w=frame["params"]["width"]/diagram_layout.GRID_PX
            h=frame["params"]["height"]/diagram_layout.GRID_PX
            boxes.append((frame["id"],x,y,x+w,y+h))
        for (a,x,y,r,b),(c,u,v,s,t) in itertools.combinations(boxes,2):
            if max(x,u)<min(r,s) and max(y,v)<min(b,t):
                raise ValueError(f"{tag}: overlapping items {a}, {c}")
        if any(r*diagram_layout.GRID_MM>doc["sheet"]["width_mm"] or
               b*diagram_layout.GRID_MM>doc["sheet"]["height_mm"] for _,_,_,r,b in boxes):
            raise ValueError(f"{tag}: layout item exceeds the saved sheet")
        count=seconds*rate
        sidecar=out/(tag+".probes.json")
        write_json(sidecar,{"probes":doc["probes"]})
        raw=out/(tag+".jsonl")
        header,trace,end=trace_native(binary,file,sidecar,count,raw)
        if end["status"]!="complete" or header["rate"]!=[rate,1]:
            raise ValueError(f"{tag}: saved run failed: {end}")
        size=len(model.initial)
        summaries={}
        ref=scored_grid(model,rate,count)
        for group,method in enumerate(methods):
            view=[dict(row,values=row["values"][group*size:(group+1)*size]) for row in trace]
            states=validate_publications(model,view,rate,count)
            summaries[method]=metrics(model,states,ref,rate)
        reference_method=methods[-1]
        # Acceptance concerns graph publication and useful reference
        # proximity during the first three samples, before long-run drift.
        for group,method in enumerate(methods):
            short=np.array([[float.fromhex(v) for v in rec["values"][group*size:(group+1)*size]]
                            for rec in trace[:3]])
            if np.max(abs(short-ref[:3]))>0.35:
                raise ValueError(f"{tag}/{method}: early trajectory differs by more than 0.35")
        if not np.all(np.isfinite(summaries[reference_method]["max_abs"])):
            raise ValueError(f"{tag}: nonfinite comparison")
        results.append({"diagram":tag,"publications":count,"rate":rate,"duration":seconds,"metrics":summaries})
    write_json(out/"demonstrations.json",results)
    print(f"Six saved diagrams checked and run for their exact saved durations")


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument("mode",choices=("generate","check"))
    parser.add_argument("--diagrams",type=Path,default=ROOT/"diagrams")
    parser.add_argument("--build-dir",type=Path,default=REPO/"s7l2/build-numeric-research")
    parser.add_argument("--out",type=Path,default=ROOT/"out"/"demonstrations")
    args=parser.parse_args()
    if args.mode=="generate":
        save(args.diagrams)
    else:
        check(args.build_dir.resolve()/"s7-research-trace",args.diagrams.resolve(),args.out.resolve())


if __name__=="__main__":
    main()
