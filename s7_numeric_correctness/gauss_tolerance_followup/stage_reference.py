#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Save independent high-precision lifted Gauss publications for every grid."""

import argparse
from concurrent.futures import ProcessPoolExecutor
import gzip
import io
from pathlib import Path
import sys

import mpmath as mp

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent))
from models import pendulum
from refinement import lifted_gauss_states
from run import read, write_json


def filename(delta, rate, digits, represented):
    tableau = "stored" if represented else "exact"
    return f"{delta:+g}-{rate}hz-{digits}d-{tableau}.tsv.gz"


def generate(out, delta, rate, duration, digits, represented):
    name = filename(delta, rate, digits, represented)
    destination = out / name
    temporary = out / (name + ".new")
    states = lifted_gauss_states(pendulum(delta, True), rate, duration, digits=digits,
                                 represented_tableau=represented)
    maximum_iterations = 0
    with temporary.open("wb") as raw, gzip.GzipFile(fileobj=raw, filename="", mode="wb", mtime=0) as compressed:
        with io.TextIOWrapper(compressed, encoding="utf-8", newline="\n") as file:
            for n, (point, steps) in enumerate(states):
                row = [str(n), *(mp.nstr(value, digits) for value in point)]
                file.write("\t".join(row) + "\n")
                maximum_iterations = max(maximum_iterations, steps)
    temporary.replace(destination)
    return {"file": name, "delta": delta, "rate": rate, "duration": duration, "digits": digits,
            "represented_tableau": represented, "samples": duration * rate + 1,
            "represented_step_hex": (1 / rate).hex(), "max_picard_iterations": maximum_iterations}


def generate_matrix(plan_path, out, jobs):
    plan = read(plan_path)
    duration = plan["duration"]
    work = [(delta, rate, 55, True) for delta in plan["deltas"] for rate in plan["rates"]]
    work.extend((delta, max(plan["rates"]), 75, True) for delta in plan["deltas"])
    work.append((plan["deltas"][0], max(plan["rates"]), 55, False))
    out.mkdir(parents=True, exist_ok=True)
    with ProcessPoolExecutor(max_workers=jobs) as pool:
        tasks = [pool.submit(generate, out, delta, rate, duration, digits, represented)
                 for delta, rate, digits, represented in work]
        results = []
        for task in tasks:
            row = task.result()
            results.append(row)
            print(row["file"], flush=True)
    write_json(out / "references.json", results)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--plan", type=Path, default=HERE / "plan.json")
    parser.add_argument("--out", type=Path, default=HERE.parent / "out/gauss-tolerance-followup/reference")
    parser.add_argument("--jobs", type=int, default=4)
    args = parser.parse_args()
    if args.jobs < 1:
        parser.error("--jobs must be positive")
    generate_matrix(args.plan, args.out, args.jobs)


if __name__ == "__main__":
    main()
