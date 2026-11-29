#!/usr/bin/env python3
# SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Fan-out and slow consumers across S7 implementations (G3/D2).

Three nodes over mTLS on localhost, each s7runtime (cpp) or s7py (py),
deployed with s7ctl like Studio:

  A: count = Accumulator(1)                1, 2, 3, ... at 100 Hz
     one stream, two consumer nodes:
  B, C: out = count; errors = Accumulator(out - Delay(out) != 1)

errors counts every value a consumer's graph saw lost, duplicated or out of
order. It is read from a RecordingSink on a C++ node and from --watch on an
s7py node. Scenarios (wire protocol section 12.1 item 2):

  fanout        both consumers receive every value: errors 0, no fault
  backpressure  consumer C is frozen (SIGSTOP) for 1 s, less than the
                stream's max_block_ms (3 s): node A's send log fills, its
                graph blocks (blocked_ms_total > 0), then everything catches
                up without a fault or a lost value
  overflow      C is frozen for 4 s, longer than max_block_ms (1 s): node A
                reports SEND_LOG_OVERFLOW instead of dropping data silently;
                after C resumes, the operator recovers every faulted stream
                (s7ctl recover); recovered consumers RESUME from their
                positions, and both consumers receive again

  python3 tools/test_mixed_streams.py fanout --kinds cpp,py,cpp
  python3 tools/test_mixed_streams.py overflow --kinds py,cpp,py --keep

Needs a C++ build (s7runtime, s7ctl), openssl (node C's certificate is issued
per run by the repository's public test CA) and, for s7py nodes, Python's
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
sys.path.insert(0, str(S7PY / "tools" / "transport_lab"))
from run_pair import NODE_A, NODE_B, NODE_C, CERTS, STUDIO_TLS, issue_observer_certificate, node_config  # noqa: E402

DT = 0.01
STREAM_ID = "8d7e6f5a-4b32-4dac-9e8f-7a6b5c4d3e2f"
# The fan-out's explicit boundary: one NetSink on A, a NetSource on B and on C.
SINK = {"type": "F64", "stream_id": STREAM_ID, "max_elements_per_packet": 1, "max_batch_latency_ms": 10,
        "send_log_max_packets": 16}
SOURCE = {"type": "F64", "stream_id": STREAM_ID, "max_elements_per_packet": 1}
SCENARIOS = {
    "fanout": {"stall_s": 0, "max_block_ms": 3000},
    "backpressure": {"stall_s": 1.0, "max_block_ms": 3000},
    "overflow": {"stall_s": 4.0, "max_block_ms": 1000},
}


def diagram(ports, max_block_ms):
    elements = [{"id": "one", "type": "Constant", "params": {"value": 1}, "node": NODE_A},
                {"id": "count", "type": "Accumulator", "params": {}, "node": NODE_A},
                {"id": "count_out", "type": "NetSink", "params": dict(SINK, max_block_ms=max_block_ms), "node": NODE_A}]
    wires = [("one", "count", 0), ("count", "count_out", 0)]
    for name, node in (("b", NODE_B), ("c", NODE_C)):
        elements += [
            {"id": f"count_in_{name}", "type": "NetSource", "params": dict(SOURCE), "node": node},
            {"id": f"out_{name}", "type": "Gain", "params": {"factor": 1}, "node": node},
            {"id": f"previous_{name}", "type": "Delay", "params": {}, "node": node},
            {"id": f"diff_{name}", "type": "Adder", "params": {"weights": [1, -1]}, "node": node},
            {"id": f"unit_{name}", "type": "Constant", "params": {"value": 1}, "node": node},
            {"id": f"bad_{name}", "type": "Comparator", "params": {"operation": "ne"}, "node": node},
            {"id": f"errors_{name}", "type": "Accumulator", "params": {}, "node": node}]
        wires += [(f"count_in_{name}", f"out_{name}", 0), (f"out_{name}", f"previous_{name}", 0), (f"out_{name}", f"diff_{name}", 0),
                  (f"previous_{name}", f"diff_{name}", 1), (f"diff_{name}", f"bad_{name}", 0),
                  (f"unit_{name}", f"bad_{name}", 1), (f"bad_{name}", f"errors_{name}", 0)]
    return {"document_kind": "s7.diagram", "dt": DT,
            "runtime_nodes": [{"node_uuid": node, "name": name, "endpoint": f"wss://127.0.0.1:{ports[name]}"}
                              for name, node in (("a", NODE_A), ("b", NODE_B), ("c", NODE_C))],
            "schema": {"name": "fanout", "elements": elements, "connections": [
                {"from_element": a, "from_port": 0, "to_element": b, "to_port": p} for a, b, p in wires]}}


class Nodes:
    def __init__(self, args, work):
        self.args, self.work, self.processes = args, work, {}
        self.runtime, self.ctl_path = args.build / "s7runtime" / "s7runtime", args.build / "s7ctl" / "s7ctl"
        for binary in (self.runtime, self.ctl_path):
            if not binary.is_file():
                raise SystemExit(f"{binary} not found (pass --build)")

    def ctl(self, *command, check=True):
        result = subprocess.run([str(self.ctl_path), *command], capture_output=True, text=True, timeout=60)
        if check and result.returncode != 0:
            raise RuntimeError(f"s7ctl {command[0]} failed: {result.stdout}{result.stderr}")
        return result.stdout

    def start(self, name, kind, config_path, watch=()):
        log = (self.work / f"{name}.log").open("w")
        if kind == "cpp":
            command = [str(self.runtime), "--schema", str(config_path), "--state-dir", str(self.work / f"state-{name}"),
                       "--serve-seconds", "120"]
            cwd = self.work   # RecordingSink files land here
        else:
            command = [sys.executable, "-B", "-m", "s7node", "--schema", str(config_path), "--state-dir",
                       str(self.work / f"state-{name}"), "--serve-seconds", "120"]
            for element in watch:
                command += ["--watch", element]
            cwd = S7PY
        self.processes[name] = subprocess.Popen(command, stdout=log, stderr=subprocess.STDOUT, cwd=cwd)

    def wait_listening(self, name, port, timeout=20):
        deadline = time.monotonic() + timeout
        pattern = re.compile(rf"(listening at |listen_url=)\S*:{port}\b")
        while time.monotonic() < deadline:
            if self.processes[name].poll() is not None:
                raise RuntimeError(f"node {name} exited: {(self.work / f'{name}.log').read_text()[-800:]}")
            if pattern.search((self.work / f"{name}.log").read_text(errors="replace")):
                return
            time.sleep(0.05)
        raise RuntimeError(f"node {name} did not report listening on {port}")

    def streams(self, port):
        text = self.ctl("streams", f"wss://127.0.0.1:{port}", *STUDIO_TLS)
        return json.loads(text[text.index("{"):])["streams"]

    def stop(self):
        for process in self.processes.values():
            if process.poll() is None:
                process.send_signal(signal.SIGCONT)
                process.terminate()
        for process in self.processes.values():
            try:
                process.wait(timeout=20)
            except subprocess.TimeoutExpired:
                process.kill()


def errors_of(work, name, kind):
    """The consumer's last errors value and step count: its recording (C++) or its last --watch
    line (s7py prints one more when it stops)."""
    if kind == "cpp":
        rows = [line.split() for line in (work / f"errors_{name}.gnuplot").read_text().splitlines()
                if line.strip() and not line.startswith("#")]
        return float(rows[-1][1]), len(rows)
    lines = [line for line in (work / f"{name}.log").read_text().splitlines() if line.startswith("watch ")]
    fields = dict(f.split("=", 1) for f in lines[-1].split()[1:] if "=" in f)
    return float(fields[f"errors_{name}"]), int(fields["step"])


def run(args, work):
    scenario = SCENARIOS[args.scenario]
    kinds = dict(zip("abc", args.kinds))
    cert_c, key_c = issue_observer_certificate(work)
    certs = {"a": (CERTS / "s7_runtime_node.cert.pem", CERTS / "s7_runtime_node.key.pem"),
             "b": (CERTS / "s7_runtime_node_b.cert.pem", CERTS / "s7_runtime_node_b.key.pem"), "c": (cert_c, key_c)}
    nodes = Nodes(args, work)
    report = {"scenario": args.scenario, "kinds": kinds, **scenario, "problems": []}
    problems = report["problems"]
    try:
        # Ports in 30000-31999, apart from the other S7 test scripts; a port another process
        # takes before a node binds it makes that node exit, and all three start again.
        for attempt in range(4):
            ports = {name: base for name, base in zip("abc", random.sample(range(30000, 32000, 4), 3))}
            try:
                for name in "abc":
                    config = work / f"{name}.json"
                    config.write_text(json.dumps(node_config(*certs[name], ports[name])))
                    nodes.start(name, kinds[name], config, watch=(f"errors_{name}",) if name != "a" else ())
                for name in "abc":
                    nodes.wait_listening(name, ports[name])
                break
            except RuntimeError:
                nodes.stop()
                nodes.processes.clear()
                if attempt == 3:
                    raise
        d = diagram(ports, scenario["max_block_ms"])
        for name in "bc":   # values are recorded on C++ consumers
            if kinds[name] == "cpp":
                node = NODE_B if name == "b" else NODE_C
                d["schema"]["elements"].append({"id": f"record_{name}", "type": "RecordingSink", "node": node, "params": {
                    "file_path": f"errors_{name}.gnuplot", "sample_rate_hz": round(1 / DT), "format": "gnuplot-text"}})
                d["schema"]["connections"].append({"from_element": f"errors_{name}", "from_port": 0,
                                                   "to_element": f"record_{name}", "to_port": 0})
        (work / "diagram.json").write_text(json.dumps(d))
        checked = nodes.ctl("check", str(work / "diagram.json"), "--write", str(work / "planned.json"))
        pairs = [line for line in checked.splitlines() if line.startswith("stream ")]
        if len(pairs) != 1 or not (f"({NODE_B})" in pairs[0] and f"({NODE_C})" in pairs[0]):
            raise RuntimeError(f"expected one explicit pair with two consumer nodes: {checked}")
        nodes.ctl("deploy", str(work / "planned.json"), *STUDIO_TLS)
        stream_id = STREAM_ID
        time.sleep(2.0)
        if scenario["stall_s"]:
            nodes.processes["c"].send_signal(signal.SIGSTOP)
            time.sleep(scenario["stall_s"])
            nodes.processes["c"].send_signal(signal.SIGCONT)
            report["stalled_c_s"] = scenario["stall_s"]
            time.sleep(1.0)
        status = {name: [s for s in nodes.streams(ports[name]) if s["stream_id"] == stream_id] for name in "abc"}
        report["after_fault"] = {name: [{k: s[k] for k in ("role", "state", "fault", "elements", "blocked_ms_total",
                                                           "replayed", "recent_faults")} for s in status[name]] for name in "abc"}
        faulted = {name for name in "abc" for s in status[name] if s["state"] == "faulted"}
        report["faulted_after_stall"] = sorted(faulted)
        producer = status["a"][0]
        if args.scenario == "overflow":
            codes = [f["code"] for f in producer["recent_faults"]]
            if "SEND_LOG_OVERFLOW" not in codes:
                problems.append(f"node A did not report SEND_LOG_OVERFLOW: {codes}")
            # The operator's step: recover every faulted end, producer first.
            for name in sorted(faulted):
                nodes.ctl("recover", f"wss://127.0.0.1:{ports[name]}", stream_id, *STUDIO_TLS)
            report["recovered"] = sorted(faulted)
            time.sleep(2.0)
        elif faulted:
            problems.append(f"streams faulted: {sorted(faulted)}")
        if args.scenario == "backpressure" and not producer["blocked_ms_total"] > 0:
            problems.append("node A's graph never blocked: the send log did not fill")
        before = {name: nodes.streams(ports[name]) for name in "bc"}
        time.sleep(1.5)
        after = {name: nodes.streams(ports[name]) for name in "bc"}
        for name in "bc":
            first = next(s for s in before[name] if s["stream_id"] == stream_id)
            last = next(s for s in after[name] if s["stream_id"] == stream_id)
            report[f"consumer_{name}_at_end"] = {k: last[k] for k in ("state", "fault", "elements", "recent_faults")}
            if last["state"] != "active" or last["elements"] <= first["elements"]:
                problems.append(f"consumer {name} does not receive at the end: {last['state']} {first['elements']}->{last['elements']}")
        nodes.stop()
        for name in "bc":
            value, samples = errors_of(work, name, kinds[name])
            report[f"errors_{name}"] = {"value": value, "observed_steps": samples}
            if samples < 200:
                problems.append(f"consumer {name}: only {samples} steps observed")
            # A consumer that was frozen runs behind and catches up at the producer's pace; its
            # graph must still have consumed what its stream delivered (elements at the end).
            if args.scenario != "overflow" and value != 0:
                problems.append(f"consumer {name} saw {value:g} lost, duplicated or reordered values")
        if args.scenario == "overflow":
            # A recovered consumer RESUMEs from its position (wire protocol 12.1 item 3): the producer
            # resends what it holds. Packets in flight before that RESUME can still become a new
            # start, so errors counts the discontinuities the recovery left (reported, not invented).
            report["note"] = "after overflow and recovery, errors counts the discontinuities the recovery left"
    finally:
        nodes.stop()
    report["passed"] = not problems
    (work / "report.json").write_text(json.dumps(report, indent=1))
    print(json.dumps(report, indent=1))
    print(("PASSED" if not problems else "FAILED") + f" {args.scenario} {','.join(args.kinds)}")
    return 0 if not problems else 1


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("scenario", choices=sorted(SCENARIOS))
    parser.add_argument("--kinds", default="cpp,py,cpp", help="implementations of nodes A,B,C: cpp or py each")
    parser.add_argument("--build", type=Path, default=ROOT / "build", help="C++ build directory")
    parser.add_argument("--keep", action="store_true", help="keep the work directory")
    args = parser.parse_args()
    args.kinds = args.kinds.split(",")
    if len(args.kinds) != 3 or any(k not in ("cpp", "py") for k in args.kinds):
        parser.error("--kinds needs three of cpp/py, e.g. cpp,py,cpp")
    args.build = args.build.resolve()
    work = Path(tempfile.mkdtemp(prefix=f"s7-mixed-{args.scenario}-"))
    try:
        status = run(args, work)
    except (RuntimeError, OSError, subprocess.SubprocessError) as error:
        print(f"error: {error}", file=sys.stderr)
        status = 1
    if args.keep or status:
        print(f"kept {work}")
    else:
        shutil.rmtree(work)
    return status


if __name__ == "__main__":
    sys.exit(main())
