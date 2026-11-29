#!/usr/bin/env python3
# SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Explicit network boundaries, deployed with s7ctl (docs/EXPLICIT_NETWORK_BOUNDARIES_AUDIT.md).

The diagrams place their network boundary elements themselves; nothing wires
across nodes, so deployment generates no stream. Two local nodes over mTLS,
each s7runtime (cpp) or s7py (py, scalar scenarios only):

  scalar          A: count = Accumulator(1) -> NetSink ... NetSource on B;
                  B counts every lost, duplicated or reordered value
  array           A: [count, 2 count] -> PackVector -> NetArraySink ...
                  NetArraySource on B -> UnpackVector; B checks both
                  components of every received array
  array-feedback  a vector loop across the nodes through two explicit array
                  pairs and A's VectorDelay: v[n] = v[n-1] + [1, 2], so
                  v[n] = [n+1, 2(n+1)]; checked on A
  refusals        malformed pairings are refused by s7ctl check, naming the
                  elements, and an array pair on an s7py node by s7ctl deploy

  python3 tools/test_explicit_boundaries.py scalar --kinds cpp,py
  python3 tools/test_explicit_boundaries.py array
  python3 tools/test_explicit_boundaries.py refusals

Needs a C++ build (s7runtime, s7ctl) and, for s7py nodes, Python's
cryptography package. Listeners bind 127.0.0.1 only.
"""
import argparse
import json
from pathlib import Path
import random
import re
import shutil
import signal
import subprocess
import sys
import tempfile
import time

ROOT = Path(__file__).resolve().parents[1]
S7PY = ROOT.parent / "s7py"
sys.path.insert(0, str(Path(__file__).resolve().parent))
from g2_audio import NODE_A, NODE_B, node_config, studio_fingerprint, tls_args  # noqa: E402

CERTS = ROOT / "s7runtime" / "examples" / "certs"
DT = 0.01
STREAM_1 = "4b3c2d1e-0f9a-4b8c-9d7e-6f5a4b3c2d1e"
STREAM_2 = "5c4d3e2f-1a0b-4c9d-8e7f-7a6b5c4d3e2f"


def e(element_id, element_type, node, **params):
    return {"id": element_id, "type": element_type, "node": node, "params": params}


def c(source, target, port=0, source_port=0):
    return {"from_element": source, "from_port": source_port, "to_element": target, "to_port": port}


def discontinuity_check(prefix, node, value_source, value_port=0):
    """errors_<prefix> counts steps where the value did not grow by exactly 1."""
    elements = [e(f"{prefix}_out", "Gain", node, factor=1.0), e(f"{prefix}_previous", "Delay", node),
                e(f"{prefix}_diff", "Adder", node, weights=[1, -1]), e(f"{prefix}_unit", "Constant", node, value=1.0),
                e(f"{prefix}_bad", "Comparator", node, operation="ne"), e(f"errors_{prefix}", "Accumulator", node)]
    wires = [c(value_source, f"{prefix}_out", 0, value_port), c(f"{prefix}_out", f"{prefix}_previous"),
             c(f"{prefix}_out", f"{prefix}_diff"), c(f"{prefix}_previous", f"{prefix}_diff", 1),
             c(f"{prefix}_diff", f"{prefix}_bad"), c(f"{prefix}_unit", f"{prefix}_bad", 1), c(f"{prefix}_bad", f"errors_{prefix}")]
    return elements, wires


def diagram(ports, elements, wires, name):
    return {"document_kind": "s7.diagram", "dt": DT,
            "runtime_nodes": [{"node_uuid": NODE_A, "name": "a", "endpoint": f"wss://127.0.0.1:{ports[0]}"},
                              {"node_uuid": NODE_B, "name": "b", "endpoint": f"wss://127.0.0.1:{ports[1]}"}],
            "schema": {"name": name, "elements": elements, "connections": wires}}


def record(element_id, node, source, port=0):
    """A RecordingSink of a value (on C++ nodes): (elements, wires)."""
    return ([e(f"record_{element_id}", "RecordingSink", node, file_path=f"{element_id}.gnuplot",
               sample_rate_hz=round(1 / DT), format="gnuplot-text")], [c(source, f"record_{element_id}", 0, port)])


def scalar_diagram(ports, kinds):
    elements = [e("one", "Constant", NODE_A, value=1.0), e("count", "Accumulator", NODE_A),
                e("send", "NetSink", NODE_A, type="F64", stream_id=STREAM_1),
                e("receive", "NetSource", NODE_B, type="F64", stream_id=STREAM_1)]
    wires = [c("one", "count"), c("count", "send")]
    check, check_wires = discontinuity_check("b", NODE_B, "receive")
    elements += check
    wires += check_wires
    if kinds[1] == "cpp":
        rec, rec_wires = record("errors_b", NODE_B, "errors_b")
        elements += rec
        wires += rec_wires
    return diagram(ports, elements, wires, "explicit_scalar")


def array_diagram(ports):
    elements = [e("one", "Constant", NODE_A, value=1.0), e("count", "Accumulator", NODE_A),
                e("double", "Gain", NODE_A, factor=2.0), e("pack", "PackVector", NODE_A, type="F64", components=2),
                e("send", "NetArraySink", NODE_A, type="F64", shape=[2], stream_id=STREAM_1),
                e("receive", "NetArraySource", NODE_B, type="F64", shape=[2], stream_id=STREAM_1),
                e("unpack", "UnpackVector", NODE_B, type="F64", components=2),
                # second component minus twice the first must be 0
                e("twice", "Gain", NODE_B, factor=2.0), e("residual", "Adder", NODE_B, weights=[1, -1]),
                e("zero", "Constant", NODE_B, value=0.0), e("wrong", "Comparator", NODE_B, operation="ne"),
                e("errors_pair", "Accumulator", NODE_B)]
    wires = [c("one", "count"), c("count", "pack"), c("count", "double"), c("double", "pack", 1), c("pack", "send"),
             c("receive", "unpack"), c("unpack", "twice", 0, 0), c("unpack", "residual", 0, 1), c("twice", "residual", 1),
             c("residual", "wrong"), c("zero", "wrong", 1), c("wrong", "errors_pair")]
    check, check_wires = discontinuity_check("b", NODE_B, "unpack", 0)
    elements += check
    wires += check_wires
    for source in ("errors_b", "errors_pair"):
        rec, rec_wires = record(source, NODE_B, source)
        elements += rec
        wires += rec_wires
    return diagram(ports, elements, wires, "explicit_array")


def array_feedback_diagram(ports):
    elements = [e("step", "VectorConstant", NODE_A, type="F64", values=[1.0, 2.0]),
                e("sum", "VectorAdd", NODE_A, type="F64", components=2),
                e("out_a", "NetArraySink", NODE_A, type="F64", shape=[2], stream_id=STREAM_1),
                e("in_b", "NetArraySource", NODE_B, type="F64", shape=[2], stream_id=STREAM_1),
                e("pass_b", "VectorGain", NODE_B, type="F64", components=2, factor=1.0),
                e("out_b", "NetArraySink", NODE_B, type="F64", shape=[2], stream_id=STREAM_2),
                e("in_a", "NetArraySource", NODE_A, type="F64", shape=[2], stream_id=STREAM_2),
                e("previous", "VectorDelay", NODE_A, type="F64", components=2),
                e("unpack", "UnpackVector", NODE_A, type="F64", components=2)]
    wires = [c("step", "sum"), c("previous", "sum", 1), c("sum", "out_a"), c("in_b", "pass_b"), c("pass_b", "out_b"),
             c("in_a", "previous"), c("sum", "unpack")]
    for port in (0, 1):
        rec, rec_wires = record(f"v{port}", NODE_A, "unpack", port)
        elements += rec
        wires += rec_wires
    return diagram(ports, elements, wires, "explicit_array_feedback")


class Run:
    def __init__(self, args, work):
        self.args, self.work, self.processes = args, work, []
        self.runtime, self.ctl_path = args.build / "s7runtime" / "s7runtime", args.build / "s7ctl" / "s7ctl"
        for binary in (self.runtime, self.ctl_path):
            if not binary.is_file():
                raise SystemExit(f"{binary} not found (pass --build)")

    def ctl(self, *command, check=True):
        result = subprocess.run([str(self.ctl_path), *command], capture_output=True, text=True, timeout=60)
        if check and result.returncode != 0:
            raise RuntimeError(f"s7ctl {command[0]} failed: {result.stdout[-1500:]}{result.stderr[-1500:]}")
        return result

    def start(self, kinds):
        """Nodes A and B; ports chosen at random in 32000-32700 and retried if one is taken."""
        for attempt in range(4):
            ports = (lambda base: (base, base + 1))(random.randrange(32000, 32700, 4))
            started = []
            try:
                for name, cert, kind, port in (("a", "s7_runtime_node", kinds[0], ports[0]), ("b", "s7_runtime_node_b", kinds[1], ports[1])):
                    config = self.work / f"{name}.json"
                    config.write_text(json.dumps(node_config(CERTS, cert, port, studio_fingerprint(CERTS))))
                    log = (self.work / f"{name}.log").open("w")
                    if kind == "cpp":
                        command = [str(self.runtime), "--schema", str(config), "--state-dir", str(self.work / f"state-{name}"),
                                   "--serve-seconds", "60"]
                        cwd = self.work
                    else:
                        command = [sys.executable, "-B", "-m", "s7node", "--schema", str(config), "--state-dir",
                                   str(self.work / f"state-{name}"), "--serve-seconds", "60", "--watch", "errors_b"]
                        cwd = S7PY
                    started.append((name, port, subprocess.Popen(command, stdout=log, stderr=subprocess.STDOUT, cwd=cwd)))
                for name, port, process in started:
                    self.wait_listening(name, port, process)
                self.processes = [p for _, _, p in started]
                return ports
            except RuntimeError:
                for _, _, process in started:
                    process.kill()
                    process.wait()
                if attempt == 3:
                    raise

    def wait_listening(self, name, port, process, timeout=20):
        pattern = re.compile(rf"(listening at |listen_url=)\S*:{port}\b")
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            if process.poll() is not None:
                raise RuntimeError(f"node {name} exited: {(self.work / f'{name}.log').read_text()[-600:]}")
            if pattern.search((self.work / f"{name}.log").read_text(errors="replace")):
                return
            time.sleep(0.05)
        raise RuntimeError(f"node {name} did not report listening on {port}")

    def stop(self):
        for process in self.processes:
            if process.poll() is None:
                process.terminate()
        for process in self.processes:
            try:
                process.wait(timeout=20)
            except subprocess.TimeoutExpired:
                process.kill()

    def deploy(self, document, name):
        path = self.work / f"{name}.json"
        path.write_text(json.dumps(document))
        self.ctl("deploy", str(path), *tls_args(CERTS), "--write", str(self.work / f"{name}-deployed.json"))
        deployed = json.loads((self.work / f"{name}-deployed.json").read_text())
        return deployed

    def streams(self, port):
        text = self.ctl("streams", f"wss://127.0.0.1:{port}", *tls_args(CERTS)).stdout
        return json.loads(text[text.index("{"):])["streams"]


def recorded(work, name):
    rows = [line.split() for line in (work / f"{name}.gnuplot").read_text().splitlines() if line.strip() and not line.startswith("#")]
    return [float(row[1]) for row in rows]


def watched(work, node, element):
    lines = [line for line in (work / f"{node}.log").read_text().splitlines() if line.startswith("watch ")]
    fields = dict(f.split("=", 1) for f in lines[-1].split()[1:] if "=" in f)
    return float(fields[element]), int(fields["step"])


def run_flow(args, work, problems):
    kinds = args.kinds if args.scenario == "scalar" else ["cpp", "cpp"]
    run = Run(args, work)
    report = {"scenario": args.scenario, "kinds": kinds}
    try:
        ports = run.start(kinds)
        build = {"scalar": lambda: scalar_diagram(ports, kinds), "array": lambda: array_diagram(ports),
                 "array-feedback": lambda: array_feedback_diagram(ports)}[args.scenario]
        deployed = run.deploy(build(), args.scenario)
        report["generated_streams"] = deployed.get("streams", [])
        report["causal_schedule"] = deployed.get("causal_schedule")
        if deployed.get("streams"):
            problems.append(f"deployment generated streams for a diagram with explicit boundaries: {deployed['streams']}")
        if not deployed.get("causal_schedule"):
            problems.append("no causal schedule for the explicit boundaries")
        time.sleep(3.0)
        status = {name: run.streams(port) for name, port in zip("ab", ports)}
        report["streams"] = {name: [{k: s[k] for k in ("stream_id", "role", "state", "fault", "elements")} for s in ss]
                             for name, ss in status.items()}
        for name, ss in status.items():
            for s in ss:
                if s["state"] != "active" or s["fault"] != "NONE" or s["elements"] < 100:
                    problems.append(f"node {name} stream {s['stream_id'][:8]} {s['role']}: {s['state']} {s['fault']} {s['elements']} elements")
            if not ss:
                problems.append(f"node {name} has no stream")
    finally:
        run.stop()
    if problems:
        return report
    if args.scenario == "scalar":
        value, steps = (watched(work, "b", "errors_b") if kinds[1] == "py"
                        else (lambda v: (v[-1], len(v)))(recorded(work, "errors_b")))
        report["errors_b"], report["observed_steps"] = value, steps
        if value != 0 or steps < 100:
            problems.append(f"node B saw {value:g} discontinuities in {steps} steps")
    elif args.scenario == "array":
        for name in ("errors_b", "errors_pair"):
            values = recorded(work, name)
            report[name] = {"last": values[-1], "steps": len(values)}
            if values[-1] != 0 or len(values) < 100:
                problems.append(f"{name}: {values[-1]:g} after {len(values)} steps")
    else:
        v0, v1 = recorded(work, "v0"), recorded(work, "v1")
        bad = next((n for n, (a, b) in enumerate(zip(v0, v1)) if a != n + 1 or b != 2 * (n + 1)), None)
        report["loop"] = {"steps": len(v0), "first_bad_step": bad, "last": [v0[-1], v1[-1]]}
        if bad is not None or len(v0) < 100:
            problems.append(f"vector loop differs from v[n] = [n+1, 2(n+1)] at step {bad} ({len(v0)} steps)")
    return report


def run_refusals(args, work, problems):
    run = Run(args, work)
    ports = (32001, 32002)  # not contacted: s7ctl check is offline
    base = array_diagram(ports)

    def variant(name, change, expect):
        document = json.loads(json.dumps(base))
        change(document["schema"]["elements"])
        path = work / f"{name}.json"
        path.write_text(json.dumps(document))
        result = run.ctl("check", str(path), check=False)
        output = result.stdout + result.stderr
        if result.returncode == 0 or not re.search(expect, output):
            problems.append(f"{name}: expected a refusal matching '{expect}', got rc={result.returncode}: {output[-400:]}")
        return {"rc": result.returncode, "matched": bool(re.search(expect, output))}

    def find(elements, element_id):
        return next(x for x in elements if x["id"] == element_id)

    report = {"scenario": "refusals", "cases": {
        # The receiving side stays consistent locally (unpack follows), so only the pairing differs.
        "shape_mismatch": variant("shape_mismatch", lambda el: (find(el, "receive")["params"].update(shape=[3]),
                                                                find(el, "unpack")["params"].update(components=3)),
                                  r"differ in 'shape'"),
        "two_sinks": variant("two_sinks", lambda el: el.append(e("send2", "NetArraySink", NODE_A, type="F64", shape=[2], stream_id=STREAM_1)),
                             r"more than one sink"),
        "same_node": variant("same_node", lambda el: find(el, "receive").update(node=NODE_A), r"on the sink's node"),
        "oversized": variant("oversized", lambda el: [find(el, i)["params"].update(shape=[40000]) for i in ("send", "receive")],
                             r"exceed one packet's payload"),
    }}
    # A scalar sink facing an array source (unpacked consistently on B): different kinds.
    kinds = scalar_diagram(ports, ["cpp", "py"])
    receive = find(kinds["schema"]["elements"], "receive")
    receive.update(type="NetArraySource", params={"type": "F64", "shape": [2], "stream_id": STREAM_1})
    kinds["schema"]["elements"].append(e("unpack1", "UnpackVector", NODE_B, type="F64", components=2))
    for wire in kinds["schema"]["connections"]:
        if wire["from_element"] == "receive":
            wire["from_element"] = "unpack1"
    kinds["schema"]["connections"].append(c("receive", "unpack1"))
    path = work / "kind_mismatch.json"
    path.write_text(json.dumps(kinds))
    result = run.ctl("check", str(path), check=False)
    output = result.stdout + result.stderr
    report["cases"]["kind_mismatch"] = {"rc": result.returncode, "matched": "different kinds" in output}
    if result.returncode == 0 or "different kinds" not in output:
        problems.append(f"kind_mismatch: expected 'different kinds', got rc={result.returncode}: {output[-400:]}")
    # A loop through explicit boundaries without causal memory is refused by the planner.
    loop = array_feedback_diagram(ports)
    find(loop["schema"]["elements"], "previous").update(type="VectorGain", params={"type": "F64", "components": 2, "factor": 1.0})
    path = work / "loop_without_memory.json"
    path.write_text(json.dumps(loop))
    result = run.ctl("check", str(path), check=False)
    report["cases"]["loop_without_memory"] = {"rc": result.returncode}
    if result.returncode == 0:
        problems.append("a loop through explicit boundaries without causal memory was accepted")
    # An array pair on an s7py node: refused by deployment (NODE_INFO.data_protocol.array_streams).
    try:
        ports = run.start(["cpp", "py"])
        path = work / "array_on_py.json"
        path.write_text(json.dumps(array_diagram(ports)))
        result = run.ctl("deploy", str(path), *tls_args(CERTS), check=False)
        output = result.stdout + result.stderr
        report["cases"]["array_on_s7py"] = {"rc": result.returncode, "matched": "array_streams" in output}
        if result.returncode == 0 or "array_streams" not in output:
            problems.append(f"an array pair on an s7py node was not refused for array_streams: {output[-400:]}")
    finally:
        run.stop()
    return report


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("scenario", choices=("scalar", "array", "array-feedback", "refusals"))
    parser.add_argument("--kinds", default="cpp,cpp", help="nodes A,B for the scalar scenario: cpp or py each")
    parser.add_argument("--build", type=Path, default=ROOT / "build", help="C++ build directory")
    parser.add_argument("--keep", action="store_true", help="keep the work directory")
    args = parser.parse_args()
    args.kinds = args.kinds.split(",")
    if len(args.kinds) != 2 or any(k not in ("cpp", "py") for k in args.kinds):
        parser.error("--kinds needs two of cpp/py")
    args.build = args.build.resolve()
    work = Path(tempfile.mkdtemp(prefix=f"s7-explicit-{args.scenario}-"))
    problems = []
    try:
        report = run_refusals(args, work, problems) if args.scenario == "refusals" else run_flow(args, work, problems)
    except (RuntimeError, OSError, subprocess.SubprocessError, ValueError, KeyError, IndexError) as error:
        report, problems = {"scenario": args.scenario}, problems + [f"error: {error}"]
    report["problems"] = problems
    report["passed"] = not problems
    (work / "report.json").write_text(json.dumps(report, indent=1))
    print(json.dumps(report, indent=1)[:4000])
    print(("PASSED" if not problems else "FAILED") + f" {args.scenario} {','.join(args.kinds)}")
    if args.keep or problems:
        print(f"kept {work}")
    else:
        shutil.rmtree(work)
    return 0 if not problems else 1


if __name__ == "__main__":
    sys.exit(main())
