#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Re-evaluate saved traces without rerunning the steppers."""
import argparse
from pathlib import Path

import numpy as np

from controls import model_from, samples
from reference import scored_grid
from run import metrics, read, write_json


def rescore(root):
    for manifest, native in (("sweep-summary.json",False),("native-summary.json",True)):
        rows=read(root/manifest)
        for row in rows:
            if row["status"]!="complete":
                continue
            model=model_from(row["model"])
            count,rate=row["publications"],row["rate"]
            if native:
                raw=(root/"native"/row["raw"]).read_text().splitlines()
                y=np.array([[float.fromhex(v) for v in line.split()[1:]] for line in raw[:-1]])
            else:
                y=samples(root/row["raw"])
            exact=scored_grid(model,rate,count)
            row["metrics"]=metrics(model,y,exact,rate)
            if row.get("short_horizon"):
                n=rate*20+1
                row["short_horizon"]=metrics(model,y[:n],exact[:n],rate)
            row["score_reference"]="160-bit Arb analytic reference midpoint (F64 summary reduction)"
        write_json(root/manifest,rows)
        print(f"Re-scored {manifest}",flush=True)


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument("results",type=Path)
    rescore(parser.parse_args().results)


if __name__=="__main__":
    main()
