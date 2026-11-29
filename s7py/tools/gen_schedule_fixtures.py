#!/usr/bin/env python3
# SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Cross-language fixtures for static causal schedules (ADR-027).

Plans two diagrams across a C++ node (A) and a Python node (B) with the C++
planner (`s7ctl check --write`) and writes the planned diagrams, streams and
causal_schedule included, to tests/fixtures/schedule/. s7py's tests check that
it accepts and executes exactly these plans.

  chain     A: count = Accumulator(1) -> count_out ... count_in -> B: out = Gain(2)
  feedback  A: sum = one + fb_in -> sum_out ... sum_in -> B: half = Gain(0.5),
            fb = Delay(half) -> fb_out ... fb_in -> A (causal memory on B)
  explicit  A: count -> send ... receive -> out on B
  (every network boundary is an explicit NetSink / NetSource pair)

Stream ids are the elements' fixed stream_id parameters.

  python3 tools/gen_schedule_fixtures.py --s7ctl ../s7l2/build/s7ctl/s7ctl
  python3 tools/gen_schedule_fixtures.py --s7ctl ../s7l2/build/s7ctl/s7ctl --check
"""
import argparse
import json
from pathlib import Path
import re
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
OUT = ROOT / "tests" / "fixtures" / "schedule"
NODE_A = "11111111-2222-3333-4444-555555555555"   # C++ (s7runtime)
NODE_B = "33333333-4444-5555-6666-777777777777"   # Python (s7py)
EXPLICIT_STREAM = "6a5b4c3d-2e1f-4a0b-9c8d-7e6f5a4b3c2d"


def element(element_id, element_type, node, **params):
    return {"id": element_id, "type": element_type, "params": params, "node": node}


def link(source, target, port=0):
    return {"from_element": source, "from_port": 0, "to_element": target, "to_port": port}


def diagram(name, elements, connections):
    return {"document_kind": "s7.diagram", "dt": 0.001,
            "runtime_nodes": [{"node_uuid": NODE_A, "name": "cpp", "endpoint": "wss://127.0.0.1:9201"},
                              {"node_uuid": NODE_B, "name": "python", "endpoint": "wss://127.0.0.1:9202"}],
            "schema": {"name": name, "elements": elements, "connections": connections}}


SUM_STREAM = "2b1c0d9e-8f7a-4b6c-9d5e-4f3a2b1c0d9e"
FB_STREAM = "3c2d1e0f-9a8b-4c7d-8e6f-5a4b3c2d1e0f"
# Network boundaries are explicit (S7_Architecture_Overview.md): every diagram places its
# NetSink / NetSource; nothing wires across nodes.
DIAGRAMS = {
    "chain": diagram("chain", [
        element("one", "Constant", NODE_A, value=1.0),
        element("count", "Accumulator", NODE_A),
        element("count_out", "NetSink", NODE_A, type="F64", stream_id=SUM_STREAM),
        element("count_in", "NetSource", NODE_B, type="F64", stream_id=SUM_STREAM),
        element("out", "Gain", NODE_B, factor=2.0),
    ], [link("one", "count"), link("count", "count_out"), link("count_in", "out")]),
    "feedback": diagram("feedback", [
        element("one", "Constant", NODE_A, value=1.0),
        element("sum", "Adder", NODE_A),
        element("sum_out", "NetSink", NODE_A, type="F64", stream_id=SUM_STREAM),
        element("fb_in", "NetSource", NODE_A, type="F64", stream_id=FB_STREAM),
        element("sum_in", "NetSource", NODE_B, type="F64", stream_id=SUM_STREAM),
        element("half", "Gain", NODE_B, factor=0.5),
        element("fb", "Delay", NODE_B, initial_value=0.0),
        element("fb_out", "NetSink", NODE_B, type="F64", stream_id=FB_STREAM),
    ], [link("one", "sum"), link("fb_in", "sum", 1), link("sum", "sum_out"), link("sum_in", "half"), link("half", "fb"),
        link("fb", "fb_out")]),
    "explicit": diagram("explicit", [
        element("one", "Constant", NODE_A, value=1.0),
        element("count", "Accumulator", NODE_A),
        element("send", "NetSink", NODE_A, type="F64", stream_id=EXPLICIT_STREAM),
        element("receive", "NetSource", NODE_B, type="F64", stream_id=EXPLICIT_STREAM),
        element("out", "Gain", NODE_B, factor=2.0),
    ], [link("one", "count"), link("count", "send"), link("receive", "out")]),
}


def plan(s7ctl, source):
    with tempfile.TemporaryDirectory() as work:
        src, out = Path(work) / "diagram.json", Path(work) / "planned.json"
        src.write_text(json.dumps(source))
        result = subprocess.run([str(s7ctl), "check", str(src), "--write", str(out)], capture_output=True, text=True, timeout=60)
        if result.returncode != 0:
            raise RuntimeError(f"s7ctl check failed: {result.stdout}{result.stderr}")
        return json.loads(out.read_text())


def normalized(planned):
    """The schedule, whitespace removed."""
    return re.sub(r"\s+", "", json.dumps(planned["causal_schedule"], sort_keys=True))


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--s7ctl", type=Path, required=True, help="s7ctl executable (s7l2 build)")
    parser.add_argument("--check", action="store_true", help="replan and compare with the saved fixtures; write nothing")
    args = parser.parse_args()
    if not args.s7ctl.is_file():
        parser.error(f"{args.s7ctl} not found")
    stale = []
    for name, source in DIAGRAMS.items():
        planned = plan(args.s7ctl, source)
        path = OUT / f"{name}.json"
        if args.check:
            if not path.is_file() or normalized(json.loads(path.read_text())) != normalized(planned):
                stale.append(name)
            continue
        OUT.mkdir(parents=True, exist_ok=True)
        planned.pop("streams", None)  # older s7ctl builds still write an empty list
        path.write_text(json.dumps(planned, indent=1, sort_keys=True) + "\n")
        print(f"wrote {path.relative_to(ROOT)}")
    if stale:
        print(f"stale schedule fixtures: {', '.join(stale)} (run without --check to regenerate)", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except RuntimeError as error:
        print(f"error: {error}", file=sys.stderr)
        sys.exit(1)
