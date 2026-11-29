#!/usr/bin/env python3
# SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Cross-language element fixtures: the C++ runtime's outputs for s7py's core elements.

Runs small graphs with s7runtime in simulation mode, records every probed
output with a RecordingSink, and writes the values to
tests/fixtures/elements.json. tests/test_conformance.py runs the same graphs
in s7py and compares sample by sample. The cases cover the rate-following
elements (each at two rates: the same graph must follow the run's rate) and
the integrators in open and closed loops.

  python3 tools/gen_element_fixtures.py --runtime ../s7l2/build/s7runtime/s7runtime
  python3 tools/gen_element_fixtures.py --runtime ../s7l2/build/s7runtime/s7runtime --check

--check reruns the C++ graphs and fails if any value differs from the saved
fixture (for example after a change in s7core's numerics).
"""
import argparse
import json
from pathlib import Path
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT.parent / "s7l2" / "tools"))
from g2_audio import read_recording  # noqa: E402  (compact-binary RecordingSink reader)

OUT = ROOT / "tests" / "fixtures" / "elements.json"


def e(element_id, element_type, **params):
    return {"id": element_id, "type": element_type, "params": params}


def c(source, target, port=0):
    return {"from_element": source, "from_port": 0, "to_element": target, "to_port": port}


OSCILLATOR = [e("osc", "AnalogOscillator", amplitude=2.0, frequency_hz=50.0, offset=0.5, phase=0.3)]
STEP = [e("step", "StepGenerator", start_time=0.005, initial_value=-1.0, final_value=3.0)]
PWM = [e("duty", "Constant", value=0.3), e("pwm", "PWM", period=0.004)]
EULER_LOOP = [e("x", "EulerIntegrator", initial_value=1.0), e("neg", "Gain", factor=-1.0)]
TRAPEZOID_OSCILLATOR = [e("x", "TrapezoidIntegrator", initial_value=1.0), e("v", "TrapezoidIntegrator"),
                        e("minus", "Gain", factor=-1.0)]
PENDULUM = [e("x", "TrapezoidIntegrator", initial_value=1.0), e("v", "TrapezoidIntegrator"),
            e("sin", "Trig"), e("minus", "Gain", factor=-1.0)]
SAMPLED = [e("osc", "AnalogOscillator", frequency_hz=5.0), e("y", "TrapezoidIntegrator", mode="sampled"),
           e("euler", "EulerIntegrator")]

# name: (elements, connections, probes, rate in Hz, steps)
CASES = {
    "oscillator_1000": (OSCILLATOR, [], ["osc"], 1000, 200),
    "oscillator_44100": (OSCILLATOR, [], ["osc"], 44100, 2000),
    "step_1000": (STEP, [], ["step"], 1000, 12),
    "step_4000": (STEP, [], ["step"], 4000, 40),
    "pwm_1000": (PWM, [c("duty", "pwm")], ["pwm"], 1000, 20),
    "pwm_2000": (PWM, [c("duty", "pwm")], ["pwm"], 2000, 40),
    "euler_loop_100": (EULER_LOOP, [c("x", "neg"), c("neg", "x")], ["x", "neg"], 100, 500),
    "euler_loop_1000": (EULER_LOOP, [c("x", "neg"), c("neg", "x")], ["x"], 1000, 500),
    "trapezoid_oscillator_100": (TRAPEZOID_OSCILLATOR, [c("v", "x"), c("x", "minus"), c("minus", "v")], ["x", "v"], 100, 2000),
    "pendulum_100": (PENDULUM, [c("v", "x"), c("x", "sin"), c("sin", "minus"), c("minus", "v")], ["x", "v"], 100, 2000),
    "sampled_and_euler_1000": (SAMPLED, [c("osc", "y"), c("osc", "euler")], ["y", "euler"], 1000, 400),
}


def run_cpp(runtime, elements, connections, probes, rate, steps):
    """The graph in s7runtime simulation mode, one RecordingSink per probed output."""
    with tempfile.TemporaryDirectory() as work:
        sinks = [e(f"rec_{p}", "RecordingSink", type="F64", file_path=f"{p}.s7b", sample_rate_hz=rate,
                   format="compact-binary") for p in probes]
        schema = {"name": "fixture", "elements": elements + sinks,
                  "connections": connections + [c(p, f"rec_{p}") for p in probes],
                  "simulation": {"periods": steps, "sample_rate_hz": rate, "frequency_hz": rate}}
        (Path(work) / "schema.json").write_text(json.dumps(schema))
        result = subprocess.run([str(runtime), "--schema", "schema.json", "--state-dir", "state"], cwd=work,
                                capture_output=True, text=True, timeout=120)
        if result.returncode != 0:
            raise RuntimeError(f"s7runtime failed: {result.stderr[-2000:]}")
        values = {p: [float(v) for v in read_recording(Path(work) / f"{p}.s7b")[0]] for p in probes}
    for p, series in values.items():
        if len(series) != steps:
            raise RuntimeError(f"{p}: {len(series)} samples recorded, expected {steps}")
    return values


def generate(runtime):
    cases = {}
    for name, (elements, connections, probes, rate, steps) in CASES.items():
        cases[name] = {"schema": {"name": name, "elements": elements, "connections": connections},
                       "rate_hz": rate, "steps": steps, "outputs": run_cpp(runtime, elements, connections, probes, rate, steps)}
    return {"generator": "tools/gen_element_fixtures.py", "source": "s7runtime simulation mode, RecordingSink (F64)",
            "cases": cases}


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--runtime", type=Path, required=True, help="s7runtime executable (s7l2 build)")
    parser.add_argument("--check", action="store_true", help="rerun and compare with the saved fixture; write nothing")
    args = parser.parse_args()
    if not args.runtime.is_file():
        parser.error(f"{args.runtime} not found")
    fixtures = generate(args.runtime.resolve())
    if args.check:
        saved = json.loads(OUT.read_text()) if OUT.is_file() else {}
        if saved != fixtures:
            stale = sorted(n for n in fixtures["cases"] if saved.get("cases", {}).get(n) != fixtures["cases"][n])
            print(f"stale element fixtures: {', '.join(stale) or 'header'} (run without --check)", file=sys.stderr)
            return 1
        return 0
    OUT.write_text(json.dumps(fixtures, indent=None, separators=(",", ":")) + "\n")
    print(f"wrote {OUT.relative_to(ROOT)} ({len(fixtures['cases'])} cases)")
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except RuntimeError as error:
        print(f"error: {error}", file=sys.stderr)
        sys.exit(1)
