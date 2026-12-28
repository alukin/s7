# SPDX-License-Identifier: GPL-3.0-or-later
"""Compare the same native integrator in binary64 and binary128."""

import argparse
from concurrent.futures import ProcessPoolExecutor
from contextlib import ExitStack
import json
import mmap
from pathlib import Path
import struct
import subprocess

from high_rate import HERE, RESEARCH, score
from flint import acb, arb, ctx
from models import Model, document
from run import read, sha, write_json


def binary128(low, high):
    exponent = (high >> 48) & 0x7fff
    if exponent == 0x7fff:
        raise ArithmeticError("Nonfinite binary128 trajectory value")
    fraction = ((high & ((1 << 48)-1)) << 64) | low
    if exponent:
        fraction |= 1 << 112
    if high >> 63:
        fraction = -fraction
    return arb((fraction, max(1, exponent)-16383-112))


class Samples:
    def __init__(self, view, fmt, count):
        self.view = view
        self.fmt = fmt
        self.layout = struct.Struct("<dd" if fmt == "F64" else "<QQQQ")
        if len(view) != count*self.layout.size or self[0] != (1, 0):
            raise ValueError(f"Invalid {fmt} trajectory length or initial state")

    def __getitem__(self, n):
        fields = self.layout.unpack_from(self.view, n*self.layout.size)
        if self.fmt == "F64":
            return fields
        return binary128(*fields[:2]), binary128(*fields[2:])


def capture(binary, directory, plan, rate):
    count = plan["duration"]*rate+1
    rows = {}
    for method in plan["methods"]:
        for fmt in plan["formats"]:
            label = f"native-{method}-{fmt}"
            filename = directory/f"{label}-{rate}.bin"
            with filename.open("wb") as destination:
                subprocess.run([binary, fmt, method, str(rate), str(count)],
                               stdout=destination, check=True, timeout=90)
            rows[label] = fmt, filename
    with ctx.workprec(plan["precision_bits"]), ExitStack() as stack:
        trajectories, hashes = {}, {}
        for label, (fmt, filename) in rows.items():
            opened = stack.enter_context(filename.open("rb"))
            view = stack.enter_context(mmap.mmap(opened.fileno(), length=0, access=mmap.ACCESS_READ))
            trajectories[label] = Samples(view, fmt, count)
            hashes[label] = sha(view)
        result = score(rate, count, trajectories.keys(), trajectories, as_complex=lambda pair: acb(*pair))
    print(f"{rate} Hz: all four native runs complete", flush=True)
    return {"rate_hz": rate, "samples": count, "trajectory_sha256": hashes, **result}


def s7_capability(build, out):
    model = Model("harmonic", "harmonic", (1., 0.))
    graph = document(model, "gauss", 512, 4, name="harmonic-f128-boundary")
    gain = next(element for element in graph["schema"]["elements"] if element["id"]=="dx")
    gain["params"]["type"] = "F128"
    graph_path = out/"harmonic-f128-boundary.s7diagram"
    probes_path = out/"harmonic-f128-boundary.probes.json"
    write_json(graph_path, graph)
    write_json(probes_path, {"probes": graph["probes"]})
    result = subprocess.run([build/"s7-research-trace", graph_path, probes_path, "2"],
                            capture_output=True, text=True, check=False)
    lines = [json.loads(line) for line in result.stdout.splitlines()]
    if result.returncode != 3 or lines[-1]["status"] != "validation_rejected":
        raise RuntimeError(f"Unexpected F128 validation result: {result.stdout} {result.stderr}")
    if not any("F128" in message and "F64" in message for message in lines[-1]["errors"]):
        raise ArithmeticError("The expected F128/F64 port mismatch was not reported")
    return {"diagram": graph_path.name, "probes": probes_path.name,
            "returncode": result.returncode, "terminal": lines[-1]}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build", type=Path, default=RESEARCH.parent/"s7l2/build-numeric-research")
    parser.add_argument("--out", type=Path, default=RESEARCH/"out/rk4-comparison/width")
    parser.add_argument("--jobs", type=int, default=4)
    args = parser.parse_args()
    plan = read(HERE/"width_plan.json")
    args.out.mkdir(parents=True, exist_ok=True)
    raw = args.out/"traces"
    raw.mkdir(exist_ok=True)
    binary = args.out.resolve()/"harmonic-width"
    cache = dict(line.split("=", 1) for line in (args.build/"CMakeCache.txt").read_text().splitlines()
                 if line.startswith(("CMAKE_CXX_COMPILER:FILEPATH=", "CMAKE_CXX_FLAGS_RELEASE:STRING=")))
    compiler = cache["CMAKE_CXX_COMPILER:FILEPATH"]
    flags = cache["CMAKE_CXX_FLAGS_RELEASE:STRING"].split()
    subprocess.run([compiler, "-std=c++26", *flags, "-ffp-contract=off",
                    HERE/"harmonic_width.cpp", "-o", binary], check=True)
    boundary = s7_capability(args.build, args.out)
    with ProcessPoolExecutor(max_workers=args.jobs) as pool:
        futures = [pool.submit(capture, binary, raw, plan, rate) for rate in plan["rates_hz"]]
        results = [future.result() for future in futures]
    write_json(args.out/"width.json", {"rows": results, "boundary": boundary,
                                     "binary_sha256": sha(binary.read_bytes())})


if __name__ == "__main__":
    main()
