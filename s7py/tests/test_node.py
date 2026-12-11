# SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
# SPDX-License-Identifier: GPL-3.0-or-later

"""Tests of s7py: canonical JSON, graph semantics, diagram parts and the control protocol.

Run from s7py: python3 -m unittest discover -s tests
"""
import asyncio
import json
import math
import struct
import subprocess
import sys
import tempfile
import time
import unittest
from fractions import Fraction
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))
sys.path.insert(0, str(ROOT / "tools"))

from s7node import diagram as diagrams  # noqa: E402
from s7node.graph import (ELEMENT_TYPES, Element, Graph, SchemaError, TrapezoidIntegrator,  # noqa: E402
                          rate_from_hz, rate_from_seconds, rate_from_step_ns, schema_rate)
from s7core.registry import Registry  # noqa: E402
from s7core.spec import GENERIC, Param, Port  # noqa: E402
from s7node.jcs import canonicalize, configuration_digest, loads  # noqa: E402
from s7node.net import attach_streams  # noqa: E402

CERTS = ROOT.parent / "s7l2" / "s7runtime" / "examples" / "certs"
FIXTURE = ROOT.parent / "s7l2" / "s7runtime" / "tests" / "fixtures" / "control_v1.json"
NODE = "11111111-2222-3333-4444-555555555555"
OTHER = "33333333-4444-5555-6666-777777777777"


class CanonicalJsonTest(unittest.TestCase):
    def test_numbers_follow_ecmascript(self):
        # RFC 8785 appendix B and ECMAScript Number::toString corner cases.
        cases = {
            0.0: "0", -0.0: "0", 2.0: "2", 4.5: "4.5", 0.002: "0.002", 1e-7: "1e-7", 1e-6: "0.000001",
            1e20: "100000000000000000000", 1e21: "1e+21", 1e30: "1e+30", 333333333.3333333: "333333333.3333333",
            5e-324: "5e-324", 1.7976931348623157e308: "1.7976931348623157e+308", -1.5e-9: "-1.5e-9",
            123456789012345680000.0: "123456789012345680000",
        }
        for value, text in cases.items():
            self.assertEqual(canonicalize(value), text, value)

    def test_members_sorted_by_utf16(self):
        # U+1F600 (surrogates D83D DE00) sorts before U+FB33 in UTF-16, after it in code points.
        self.assertEqual(canonicalize({"דּ": 1, "\U0001f600": 2, "a": [True, None]}),
                         '{"a":[true,null],"\U0001f600":2,"דּ":1}')

    def test_large_integers_refused(self):
        with self.assertRaises(ValueError):
            canonicalize(2**53 + 1)

    def test_fixture_digests(self):
        """The digests in the conformance script were computed independently (tools/gen_control_fixtures.py)."""
        script = json.loads(FIXTURE.read_text())
        checked = 0
        for step in script["steps"]:
            configuration = step["request"].get("deployment", {}).get("configuration")
            if step["name"] != "prepare_tampered" and isinstance(configuration, dict):
                self.assertEqual(configuration_digest(configuration), configuration["configuration_digest"], step["name"])
                checked += 1
        self.assertGreater(checked, 0)

    def test_duplicate_members_refused(self):
        with self.assertRaises(ValueError):
            loads('{"a": 1, "a": 2}')


def schema(elements, connections=()):
    return {"name": "t", "elements": elements,
            "connections": [{"from_element": a, "from_port": 0, "to_element": b, "to_port": p} for a, b, p in connections]}


def graph(elements, connections=(), rate=Fraction(1)):
    """A graph seeded at 1 Hz unless an element pins its own rate, like the C++ test schemas."""
    return Graph(schema(elements, connections), rate)


def run(g, steps, *element_ids):
    seen = []
    for _ in range(steps):
        g.step()
        seen.append(tuple(g.sample(e) for e in element_ids))
    return seen


class FailOnce(Element):
    """Gain that raises on its second call: a fault in the middle of the causal phase."""

    input_ports = (Port("in"),)
    parameters = GENERIC

    def __init__(self, element_id, params):
        super().__init__(element_id, params)
        self.calls = 0

    def step(self, inputs):
        self.calls += 1
        if self.calls == 2:
            raise ArithmeticError("injected fault")
        self.outputs[0] = inputs[0]


class GraphTest(unittest.TestCase):
    def test_feedthrough_runs_in_causal_order(self):
        # Listed sink-first: still computed source-first within one step.
        g = graph([{"id": "g", "type": "Gain", "params": {"factor": 3}},
                   {"id": "c", "type": "Constant", "params": {"value": 2}}], [("c", "g", 0)])
        g.step()
        self.assertEqual(g.sample("g"), 6.0)

    def test_causal_memory_publishes_at_the_next_step(self):
        # s7core/tests/core_smoke.cpp, "Delay and PreviousValue delay by exactly one step":
        # the same graph, in both declaration orders, and the same values after every step.
        elements = [{"id": "source", "type": "Accumulator", "params": {}},
                    {"id": "unit", "type": "Constant", "params": {"value": 1}},
                    {"id": "delay", "type": "Delay", "params": {"initial_value": -1}},
                    {"id": "previous", "type": "PreviousValue", "params": {"initial_value": -2}},
                    {"id": "after_delay", "type": "Gain", "params": {"factor": 1}}]
        connections = [("unit", "source", 0), ("source", "delay", 0), ("delay", "previous", 0), ("delay", "after_delay", 0)]
        for order in (elements, elements[::-1]):
            g = graph(order, connections)
            self.assertEqual(run(g, 4, "source", "delay", "after_delay", "previous"),
                             [(1.0, -1.0, -1.0, -2.0), (2.0, 1.0, 1.0, -1.0), (3.0, 2.0, 2.0, 1.0), (4.0, 3.0, 3.0, 2.0)])

    def test_counter_loop_through_delay(self):
        # y = 1 + z^-1 y: an Adder fed back through a Delay counts steps.
        g = graph([{"id": "one", "type": "Constant", "params": {"value": 1}},
                   {"id": "sum", "type": "Adder", "params": {}},
                   {"id": "z", "type": "Delay", "params": {}}],
                  [("one", "sum", 0), ("z", "sum", 1), ("sum", "z", 0)])
        self.assertEqual(run(g, 5, "sum", "z"), [(1.0, 0.0), (2.0, 1.0), (3.0, 2.0), (4.0, 3.0), (5.0, 4.0)])

    def test_euler_integrator_closes_a_loop(self):
        # x' = -x, x(0) = 1, forward Euler: x[n] = (1 - dt)^n, x[n] visible after step n + 1.
        dt = 0.01   # the integrator follows its set's rate, here the seed (adopt_rate)
        g = Graph(schema([{"id": "x", "type": "EulerIntegrator", "params": {"initial_value": 1}},
                          {"id": "neg", "type": "Gain", "params": {"factor": -1}}],
                         [("x", "neg", 0), ("neg", "x", 0)]), rate_from_seconds(dt))
        self.assertEqual(run(g, 2, "x", "neg"), [(1.0, -1.0), (1 - dt, -(1 - dt))])
        for _ in range(98):
            g.step()
        self.assertAlmostEqual(g.sample("x"), (1 - dt) ** 99, places=12)

    def test_euler_serialized_default_substeps(self):
        elements = [{"id": "x", "type": "EulerIntegrator",
                     "params": {"initial_value": 1, "substeps": 1}},
                    {"id": "neg", "type": "Gain", "params": {"factor": -1}}]
        connections = [("x", "neg", 0), ("neg", "x", 0)]
        self.assertEqual(run(graph(elements, connections, Fraction(10)), 2, "x"), [(1.0,), (0.9,)])
        elements[0]["params"]["substeps"] = 2
        with self.assertRaisesRegex(SchemaError, "substeps greater than 1"):
            graph(elements, connections)

    def test_oscillator(self):
        # 1 Hz at the run's 4 Hz: a quarter turn per step; the same element at 8 Hz turns half as fast.
        oscillator = [{"id": "o", "type": "AnalogOscillator",
                       "params": {"amplitude": 2, "frequency_hz": 1, "offset": 0.5, "phase": 0}}]
        values = [v for v, in run(Graph(schema(oscillator), Fraction(4)), 3, "o")]
        self.assertTrue(all(math.isclose(a, b, abs_tol=1e-12) for a, b in zip(values, [0.5, 2.5, 0.5])))
        values = [v for v, in run(Graph(schema(oscillator), Fraction(8)), 3, "o")]
        self.assertTrue(all(math.isclose(a, b, abs_tol=1e-12) for a, b in zip(values, [0.5, 0.5 + math.sqrt(2), 2.5])))
        with self.assertRaisesRegex(SchemaError, "offset must be finite"):
            Graph(schema([{"id": "o", "type": "AnalogOscillator", "params": {"offset": math.inf}}]), Fraction(4))

    def test_step_generator(self):
        # start_time 0.2 s is two samples at 10 Hz and four at 20 Hz (adopt_rate, Rate::whole_samples).
        step = {"id": "s", "type": "StepGenerator", "params": {"start_time": 0.2, "initial_value": -1, "final_value": 4}}
        self.assertEqual([v for v, in run(Graph(schema([step]), Fraction(10)), 4, "s")], [-1.0, -1.0, 4.0, 4.0])
        self.assertEqual([v for v, in run(Graph(schema([step]), Fraction(20)), 5, "s")], [-1.0] * 4 + [4.0])
        self.assertIsNone(Graph(schema([{"id": "s", "type": "StepGenerator"}]), Fraction(1000)).elements["s"].rate())
        # A duration that is not a whole number of samples at the run's rate is refused, naming the element.
        for start, message in ((0.15, r"Element 's' at 10 Hz: 'start_time' of 0.150000 s is not a whole number of "
                                      r"samples at 10 Hz\."),
                               (-0.1, "'start_time' of -0.100000 s is not a whole number")):
            with self.subTest(start), self.assertRaisesRegex(SchemaError, message):
                Graph(schema([{"id": "s", "type": "StepGenerator", "params": {"start_time": start}}]), Fraction(10))
        with self.assertRaisesRegex(SchemaError, "must be finite"):
            Graph(schema([{"id": "s", "type": "StepGenerator", "params": {"final_value": math.inf}}]), Fraction(10))
        # The former sample-count and rate parameters are unknown, as in s7core.
        for legacy in ("start_sample", "sample_rate_hz"):
            with self.subTest(legacy), self.assertRaisesRegex(SchemaError, f"unknown parameter '{legacy}'"):
                Graph(schema([{"id": "s", "type": "StepGenerator", "params": {legacy: 1}}]), Fraction(10))

    def test_hysteresis_relay(self):
        # A ramp up and down through thresholds -1 and 0.5: on at 0.5 and above, off at -1 and below.
        values = [-1.5, -1.0, 0.0, 0.5, 0.0, -0.5, -1.0, 0.0]
        relay = ELEMENT_TYPES["HysteresisRelay"]("r", {"lower_threshold": -1, "upper_threshold": 0.5, "low_value": -3,
                                                       "high_value": 5, "initial_on": True})
        self.assertEqual(relay.outputs[0], 5.0)  # the initial state is visible before the first step
        seen = []
        for x in values:
            relay.step([x])
            seen.append(relay.outputs[0])
        self.assertEqual(seen, [-3.0, -3.0, -3.0, 5.0, 5.0, 5.0, -3.0, -3.0])
        for params, message in (({"lower_threshold": 1, "upper_threshold": 1}, "must be less than"),
                                ({"initial_on": 1}, "'initial_on' must be true or false"),
                                ({"high_value": math.inf}, "requires finite values")):
            with self.subTest(params), self.assertRaisesRegex(SchemaError, message):
                evaluate("HysteresisRelay", params, 0.0)
        with self.assertRaisesRegex(RuntimeError, "requires finite values"):
            evaluate("HysteresisRelay", {}, math.nan)

    def test_pwm(self):
        # period 4 s at 1 Hz, 4 samples: duty is read at steps 0, 4, 8, clamped to [0, 1]; gate is 1 while sample/4 < duty.
        pwm = ELEMENT_TYPES["PWM"]("p", {"period": 4})
        pwm.adopt_rate(Fraction(1))
        gates = []
        for duty in [0.5, 0.0, 1.0, 1.0, 0.3, 0.9, 0.9, 0.9, 7.0, 0.0, 0.0, 0.0, -1.0]:
            pwm.step([duty])
            gates.append(pwm.outputs[0])
        self.assertEqual(gates, [1.0, 1.0, 0.0, 0.0, 1.0, 1.0, 0.0, 0.0, 1.0, 1.0, 1.0, 1.0, 0.0])
        self.assertIsNone(pwm.rate())
        # The default 100 us carrier is 10 samples at 100 kHz; the same element follows another rate.
        default = ELEMENT_TYPES["PWM"]("p", {})
        default.adopt_rate(Fraction(100_000))
        self.assertEqual(default.period, 10)
        default.adopt_rate(Fraction(200_000))
        self.assertEqual(default.period, 20)
        for period, rate, message in ((1, 1, r"PWM period must be 2\.\.65504 samples; it is 1\."),
                                      (65505, 1, "it is 65505"),
                                      (0.5, 3, "'period' of 0.500000 s is not a whole number of samples at 3 Hz")):
            with self.subTest(period), self.assertRaisesRegex(SchemaError, message):
                ELEMENT_TYPES["PWM"]("p", {"period": period}).adopt_rate(Fraction(rate))
        for legacy in ("period_samples", "sample_rate_hz"):
            with self.subTest(legacy), self.assertRaisesRegex(SchemaError, f"unknown parameter '{legacy}'"):
                evaluate("PWM", {legacy: 4}, 0.5)
        with self.assertRaisesRegex(RuntimeError, "PWM duty must be finite"):
            stepped = ELEMENT_TYPES["PWM"]("p", {})
            stepped.adopt_rate(Fraction(100_000))
            stepped.step([math.inf])

    def test_invalid_schemas(self):
        cases = {
            "cycle without causal memory": schema(
                [{"id": "a", "type": "Gain"}, {"id": "b", "type": "Gain"}], [("a", "b", 0), ("b", "a", 0)]),
            "is not connected": schema([{"id": "g", "type": "Gain"}]),
            "more than one driver": schema(
                [{"id": "c", "type": "Constant"}, {"id": "g", "type": "Gain"}], [("c", "g", 0), ("c", "g", 0)]),
            "unknown element type": schema([{"id": "s", "type": "Scope"}]),
            "needs a 'stream_id'": schema([{"id": "s", "type": "NetSource"}]),
            "F64 only": schema([{"id": "c", "type": "Constant", "params": {"type": "I32", "value": 1}}]),
            "input port 2": schema([{"id": "c", "type": "Constant"}, {"id": "a", "type": "Adder"}],
                                   [("c", "a", 0), ("c", "a", 1), ("c", "a", 2)]),
            "2 to 64 entries": schema([{"id": "a", "type": "Adder", "params": {"weights": [1]}}]),
            "non-empty array": schema([{"id": "a", "type": "Adder", "params": {"weights": []}}]),
        }
        for message, bad in cases.items():
            with self.subTest(message), self.assertRaisesRegex(SchemaError, message):
                Graph(bad, Fraction(1))

    def test_parameters_are_checked_against_the_declaration(self):
        # builtin_element_registry.cpp / checked_params: an unknown name or enum value is refused.
        cases = {
            "unknown parameter 'gain'": {"id": "g", "type": "Gain", "params": {"gain": 2}},
            "unknown parameter 'dt'": {"id": "d", "type": "Delay", "params": {"dt": 1}},
            "'mode' must be one of implicit, sampled": {"id": "i", "type": "TrapezoidIntegrator",
                                                        "params": {"mode": "explicit"}},
            "'overflow' must be one of saturate, wrap": {"id": "g", "type": "Gain", "params": {"overflow": "clip"}},
            "accumulator_type': type F32": {"id": "a", "type": "Accumulator", "params": {"accumulator_type": "F32"}},
            "'factor' must be a number": {"id": "g", "type": "Gain", "params": {"factor": True}},
        }
        for message, element in cases.items():
            with self.subTest(message), self.assertRaisesRegex(SchemaError, message):
                graph([{"id": "c", "type": "Constant"}, element], [("c", element["id"], 0)])
        # Declared parameters that change nothing for F64 are accepted.
        g = graph([{"id": "c", "type": "Constant", "params": {"type": "F64", "value": 2}},
                   {"id": "a", "type": "Accumulator",
                    "params": {"type": "F64", "accumulator_type": "F64", "overflow": "wrap"}}], [("c", "a", 0)])
        self.assertEqual(run(g, 2, "a"), [(2.0,), (4.0,)])

    def test_adder_sums_in_input_order(self):
        # AdderT adds term by term, so 0.1 + 0.2 + 0.3 is 0.6000000000000001, not the exact sum 0.6.
        g = graph([{"id": f"c{i}", "type": "Constant", "params": {"value": v}} for i, v in enumerate((0.1, 0.2, 0.3))]
                  + [{"id": "s", "type": "Adder", "params": {"weights": [1, 1, 1]}}],
                  [("c0", "s", 0), ("c1", "s", 1), ("c2", "s", 2)])
        g.step()
        self.assertEqual(g.sample("s"), (0.1 + 0.2) + 0.3)
        self.assertNotEqual(g.sample("s"), 0.6)

    def test_ports(self):
        with self.assertRaisesRegex(SchemaError, "output port 1 does not exist"):
            Graph({"elements": [{"id": "c", "type": "Constant"}, {"id": "g", "type": "Gain"}],
                   "connections": [{"from_element": "c", "from_port": 1, "to_element": "g", "to_port": 0}]}, Fraction(1))
        # An omitted port is port 0, as in s7runtime's schema loader.
        g = Graph({"elements": [{"id": "c", "type": "Constant", "params": {"value": 3}}, {"id": "g", "type": "Gain"}],
                   "connections": [{"from_element": "c", "to_element": "g"}]}, Fraction(1))
        g.step()
        self.assertEqual(g.sample("g"), 3.0)

    def test_a_failed_step_leaves_every_output_as_it_was(self):
        # NodeRuntime::step: published outputs are all or nothing, and the step is retried.
        types = Registry(ELEMENT_TYPES)
        types.register(FailOnce)
        g = Graph(schema([{"id": "one", "type": "Constant", "params": {"value": 1}},
                          {"id": "count", "type": "Adder", "params": {}},
                          {"id": "z", "type": "Delay", "params": {}},
                          {"id": "fail", "type": "FailOnce"},
                          {"id": "after", "type": "Gain", "params": {"factor": 10}}],
                         [("one", "count", 0), ("z", "count", 1), ("count", "z", 0), ("count", "fail", 0),
                          ("fail", "after", 0)]), Fraction(1), types=types)
        ids = ("count", "z", "fail", "after")
        self.assertEqual(run(g, 1, *ids), [(1.0, 0.0, 1.0, 10.0)])
        with self.assertRaisesRegex(ArithmeticError, "injected fault"):
            g.step()
        self.assertEqual((g.steps, tuple(g.sample(e) for e in ids)), (1, (1.0, 0.0, 1.0, 10.0)))
        self.assertEqual(run(g, 2, *ids), [(2.0, 1.0, 2.0, 20.0), (3.0, 2.0, 3.0, 30.0)])
        self.assertEqual(g.steps, 3)


def evaluate(type_name, params, *inputs):
    """The output of type_name after one step, its inputs fed by Constants."""
    sources = [{"id": f"in{i}", "type": "Constant", "params": {"value": v}} for i, v in enumerate(inputs)]
    g = graph(sources + [{"id": "e", "type": type_name, "params": params}],
              [(f"in{i}", "e", i) for i in range(len(inputs))])
    g.step()
    return g.sample("e")


def same(a, b):
    """Equal to the bit, except that any NaN equals any NaN (its sign is platform-specific)."""
    return (math.isnan(a) and math.isnan(b)) or (a == b and math.copysign(1, a) == math.copysign(1, b))


class FaultingMemory(Element):
    """Causal memory that raises while FaultingMemory.fail is set: it steps after every direct
    element, so a network boundary has always acted by then."""

    input_ports = (Port("in"),)
    parameters = GENERIC
    memory = True
    stateful = True
    fail = False

    def step(self, inputs):
        self.outputs[0] = inputs[0]
        if FaultingMemory.fail:
            raise ArithmeticError("injected memory fault")


class FakeStreams:
    """The stream table a NetSink / NetSource uses: records what is sent, hands out queued values."""

    def __init__(self, values=()):
        self.sent, self.queue = [], list(values)

    def open(self, config, role):
        return 1

    def publish(self, handle, elements, times):
        self.sent.extend(struct.unpack("<d", bits.to_bytes(8, "little"))[0] for (bits,) in elements)

    def receive(self, handle, count):
        value = self.queue.pop(0)
        return [(int.from_bytes(struct.pack("<d", value), "little"),)], None, []


class RetriedStepTest(unittest.TestCase):
    """A retried step (ADR-029, amended 2026-11-30): a boundary that sent or received in the failed
    attempt reuses that, so a stream keeps one value per committed step, neither repeated nor lost."""

    STREAM = {"type": "F64", "stream_id": "0335c8e1-a3ab-4e8c-8b17-dc8170f5e370"}

    def step_with_one_retry(self, g):
        g.step()
        g.step()
        FaultingMemory.fail = True
        try:
            with self.assertRaises(ArithmeticError):
                g.step()
        finally:
            FaultingMemory.fail = False
        g.step()  # the retry of the failed step
        g.step()
        self.assertEqual(g.steps, 4)

    def build(self, elements, connections):
        types = {**ELEMENT_TYPES, "FaultingMemory": FaultingMemory}
        elements = [*elements, {"id": "zero", "type": "Constant", "params": {"value": 0}},
                    {"id": "fault", "type": "FaultingMemory"}]
        return Graph(schema(elements, [*connections, ("zero", "fault", 0)]), Fraction(1), types=types)

    def test_a_sink_does_not_send_a_retried_value_twice(self):
        # A counter whose retry is exact (published state only: Adder and Delay); a private-state
        # element such as s7py's Accumulator would make the retry inexact (ADR-029).
        g = self.build([{"id": "one", "type": "Constant", "params": {"value": 1}},
                        {"id": "count", "type": "Adder"},
                        {"id": "previous", "type": "Delay"},
                        {"id": "send", "type": "NetSink", "params": self.STREAM}],
                       [("one", "count", 0), ("previous", "count", 1), ("count", "previous", 0), ("count", "send", 0)])
        streams = FakeStreams()
        attach_streams(g, streams)
        self.step_with_one_retry(g)
        last = g.sample("count")
        self.assertEqual(streams.sent, [last - 3, last - 2, last - 1, last], "consecutive values, the retried one once")

    def test_a_source_gives_the_retry_the_value_it_received(self):
        g = self.build([{"id": "receive", "type": "NetSource", "params": self.STREAM},
                        {"id": "sum", "type": "Accumulator"}],
                       [("receive", "sum", 0)])
        streams = FakeStreams([1.0, 2.0, 3.0, 4.0, 5.0, 6.0])
        attach_streams(g, streams)
        self.step_with_one_retry(g)
        self.assertEqual(g.sample("receive"), 4.0, "the fourth committed step has the fourth value")
        self.assertEqual(streams.queue, [5.0, 6.0], "four values consumed, none skipped")


class MathElementTest(unittest.TestCase):
    """Stateless math and control elements: results where libm returns NaN or an infinity and Python's
    math raises (C11 Annex F), and the execution errors of elements.hpp / control_elements.hpp."""

    def assertResults(self, type_name, params, cases):
        for inputs, expected in cases:
            with self.subTest(type_name=type_name, params=params, inputs=inputs):
                result = evaluate(type_name, params, *inputs)
                self.assertTrue(same(result, expected), f"{result} != {expected}")

    def test_trig(self):
        inf, nan = math.inf, math.nan
        self.assertResults("Trig", {}, [((0.5,), math.sin(0.5)), ((inf,), nan), ((-0.0,), -0.0)])
        for function, cases in {
            "cos": [((inf,), nan), ((0.0,), 1.0)], "tan": [((-inf,), nan)],
            "asin": [((2.0,), nan), ((-1.0,), -math.pi / 2)], "acos": [((1.5,), nan), ((1.0,), 0.0)],
            "atan": [((inf,), math.pi / 2)], "sinh": [((1000.0,), inf), ((-1000.0,), -inf)],
            "cosh": [((-1000.0,), inf)], "tanh": [((-inf,), -1.0)],
        }.items():
            self.assertResults("Trig", {"function": function}, cases)

    def test_math_function(self):
        inf, nan = math.inf, math.nan
        self.assertResults("MathFunction", {}, [((2.0,), math.sqrt(2.0)), ((-0.0,), -0.0), ((nan,), nan)])
        self.assertResults("MathFunction", {"function": "exp"}, [((1000.0,), inf), ((-inf,), 0.0)])
        self.assertResults("MathFunction", {"function": "log"}, [((inf,), inf), ((math.e,), 1.0)])
        self.assertResults("MathFunction", {"function": "abs"}, [((-inf,), inf), ((-0.0,), 0.0)])
        self.assertResults("MathFunction", {"function": "reciprocal"}, [((-inf,), -0.0), ((4.0,), 0.25)])
        self.assertResults("MathFunction", {"function": "pow", "exponent": -3},
                           [((-0.0,), -inf), ((0.0,), inf), ((-1e200,), -0.0), ((2.0,), 0.125)])
        self.assertResults("MathFunction", {"function": "pow", "exponent": 0.5}, [((-4.0,), nan), ((-0.0,), 0.0)])
        for function, value, message in (("sqrt", -1e-310, "sqrt input is negative"), ("log", 0.0, "log input must be positive"),
                                         ("reciprocal", -0.0, "reciprocal input is zero")):
            with self.subTest(function), self.assertRaisesRegex(RuntimeError, message):
                evaluate("MathFunction", {"function": function}, value)

    def test_power(self):
        inf, nan = math.inf, math.nan
        self.assertResults("Power", {}, [
            ((2.0, 10.0), 1024.0), ((-8.0, 1 / 3), nan), ((0.0, -1.0), inf), ((-0.0, -1.0), -inf), ((-0.0, -2.0), inf),
            ((-0.0, -0.5), inf), ((10.0, 400.0), inf), ((-10.0, 401.0), -inf), ((-10.0, 400.0), inf),
            ((nan, 0.0), 1.0), ((1.0, nan), 1.0), ((-1.0, inf), 1.0), ((2.0, -2000.0), 0.0), ((-2.0, -2001.0), -0.0)])

    def test_divider(self):
        self.assertResults("Divider", {}, [((1.0, 4.0), 0.25), ((1e308, 1e-308), math.inf), ((math.inf, math.inf), math.nan)])
        for denominator in (0.0, -0.0):
            with self.assertRaisesRegex(RuntimeError, "Divider denominator is zero"):
                evaluate("Divider", {}, 1.0, denominator)

    def test_comparisons(self):
        nan = math.nan
        self.assertResults("Saturation", {"lower_limit": -1, "upper_limit": 2},
                           [((-5.0,), -1.0), ((5.0,), 2.0), ((0.5,), 0.5), ((nan,), nan), ((-math.inf,), -1.0)])
        self.assertResults("Saturation", {}, [((-0.0,), -0.0), ((7.0,), 1.0)])
        # NaN is ignored while another input is a number; of equal values the first is kept.
        self.assertResults("MinMax", {}, [((nan, 3.0), 3.0), ((3.0, nan), 3.0), ((nan, nan), nan), ((-0.0, 0.0), -0.0)])
        self.assertResults("MinMax", {"operation": "max", "input_count": 3.0},
                           [((1.0, nan, 5.0), 5.0), ((0.0, -0.0, -1.0), 0.0), ((-math.inf, nan, -2.0), -2.0)])
        self.assertResults("Sign", {}, [((-3.0,), -1.0), ((5e-324,), 1.0), ((-0.0,), 0.0), ((nan,), nan)])
        for operation, expected in {"lt": 1.0, "le": 1.0, "gt": 0.0, "ge": 0.0, "eq": 0.0, "ne": 1.0}.items():
            self.assertResults("Comparator", {"operation": operation}, [((1.0, 2.0), expected)])
            self.assertResults("Comparator", {"operation": operation}, [((nan, nan), 1.0 if operation == "ne" else 0.0)])
        self.assertResults("Comparator", {"operation": "eq"}, [((-0.0, 0.0), 1.0)])

    def test_switch(self):
        self.assertResults("Switch", {}, [((1.0, 2.0, 0.0), 1.0), ((1.0, 2.0, -0.0), 1.0), ((1.0, 2.0, -1e-300), 2.0),
                                          ((math.nan, 2.0, 0.0), math.nan)])
        for control in (math.nan, math.inf):
            with self.subTest(control), self.assertRaisesRegex(RuntimeError, "requires finite values"):
                evaluate("Switch", {}, 1.0, 2.0, control)

    def test_phase_wrap(self):
        # The output lies in [lower, lower + period): an input at the upper bound wraps to lower.
        self.assertResults("PhaseWrap", {"period": 1, "lower": 0}, [((2.5,), 0.5), ((-0.25,), 0.75), ((1.0,), 0.0)])
        self.assertResults("PhaseWrap", {"period": 360, "lower": -180}, [((190.0,), -170.0), ((180.0,), -180.0)])
        self.assertResults("PhaseWrap", {}, [((math.pi,), -math.pi), ((1.0,), 1.0)])
        for value in (math.inf, math.nan):
            with self.subTest(value), self.assertRaisesRegex(RuntimeError, "requires finite values"):
                evaluate("PhaseWrap", {}, value)

    def test_parameters(self):
        cases = {
            "upper_limit must be at least lower_limit": ("Saturation", {"lower_limit": 1, "upper_limit": 0}, 1),
            "'input_count' must be at least 2": ("MinMax", {"input_count": 1}, 1),
            "'input_count' must be at most 64": ("MinMax", {"input_count": 65}, 1),
            "'input_count' must be an integer": ("MinMax", {"input_count": 2.5}, 2),
            "'function' must be one of sin": ("Trig", {"function": "sec"}, 1),
            "'operation' must be one of lt": ("Comparator", {"operation": "<"}, 2),
            "unknown parameter 'denominator'": ("Divider", {"denominator": 2}, 2),
            "positive representable period": ("PhaseWrap", {"period": 1, "lower": 1e20}, 1),
            "must be finite": ("PhaseWrap", {"period": 1e308, "lower": 1e308}, 1),
        }
        for message, (type_name, params, inputs) in cases.items():
            with self.subTest(message), self.assertRaisesRegex(SchemaError, message):
                evaluate(type_name, params, *[0.5] * inputs)
        for flag in (True, "2"):
            with self.assertRaisesRegex(SchemaError, "'input_count' must be an integer"):
                evaluate("MinMax", {"input_count": flag}, 0.5, 0.5)

    def test_stateless_elements_join_an_implicit_derivative(self):
        # Pendulum x'' = -sin(x): the trapezoid solver reevaluates Trig; energy v^2/2 - cos(x) oscillates
        # within the method's O(dt^2) error instead of drifting (at most 1.8e-6 over 50 000 steps).
        g = Graph(schema([{"id": "x", "type": "TrapezoidIntegrator", "params": {"initial_value": 1}},
                          {"id": "v", "type": "TrapezoidIntegrator", "params": {}},
                          {"id": "sin", "type": "Trig", "params": {}},
                          {"id": "minus", "type": "Gain", "params": {"factor": -1}}],
                         [("v", "x", 0), ("x", "sin", 0), ("sin", "minus", 0), ("minus", "v", 0)]), Fraction(100))
        energy = -math.cos(1.0)
        for _ in range(5000):
            g.step()
            self.assertLess(abs(g.sample("v") ** 2 / 2 - math.cos(g.sample("x")) - energy), 1e-5)


class Pinned(Element):
    """A test element that declares its own rate, as a library element or a device may."""

    parameters = (Param("hz", "real", 100.0, "Its rate"),)

    def __init__(self, element_id, params):
        super().__init__(element_id, params)
        self.hz = self.read(params, "hz")

    def rate(self):
        return rate_from_hz(self.hz)

    def step(self, inputs):
        self.outputs[0] = 0.0


class RateTest(unittest.TestCase):
    """RateResolver (s7core/src/rate_inference.cpp): mandatory, like a type check. Elements follow
    their set's rate and recompute what depends on it before every run (adopt_rate)."""

    def integrators(self):
        return schema([{"id": "a", "type": "EulerIntegrator"}, {"id": "b", "type": "EulerIntegrator"}],
                      [("a", "b", 0), ("b", "a", 0)])

    def test_elements_adopt_their_set_rate(self):
        g = Graph(self.integrators(), Fraction(100))
        self.assertEqual((g.elements["a"].dt, g.elements["b"].dt), (0.01, 0.01))
        # The same schema at another rate: the step is recomputed, not fixed when the schema was written.
        g = Graph(self.integrators(), Fraction(48_000))
        self.assertEqual(g.elements["a"].dt, 1 / 48_000)
        # dt is no longer a parameter (s7core: "unknown parameter 'dt'").
        with self.assertRaisesRegex(SchemaError, "unknown parameter 'dt'"):
            Graph(schema([{"id": "x", "type": "EulerIntegrator", "params": {"dt": 0.01}}]), Fraction(100))

    def test_a_declared_rate_is_shared_by_its_set(self):
        types = {**ELEMENT_TYPES, "Pinned": Pinned}
        pinned = schema([{"id": "p", "type": "Pinned", "params": {"hz": 250}}, {"id": "x", "type": "EulerIntegrator"}],
                        [("p", "x", 0)])
        self.assertEqual(Graph(pinned, None, types=types).elements["x"].dt, 0.004)
        # The seed only fills sets that pin no rate: it is not compared with an element's own.
        self.assertEqual(Graph(pinned, Fraction(1000), types=types).elements["x"].dt, 0.004)
        # Rates are exact rationals: a sub-nanosecond period mismatch is a conflict too
        # (rate_inference_smoke.cpp, "fractional_rate_conflict").
        two = schema([{"id": "p", "type": "Pinned", "params": {"hz": 100}}, {"id": "q", "type": "Pinned", "params": {"hz": 50}},
                      {"id": "sum", "type": "Adder"}], [("p", "sum", 0), ("q", "sum", 1)])
        with self.assertRaisesRegex(SchemaError, r"rate conflict: 'q' declares 50 Hz but 'p', connected to it, declares 100 Hz"):
            Graph(two, None, types=types)
        two["elements"][0]["params"]["hz"], two["elements"][1]["params"]["hz"] = 1 / 0.0010000001, 1 / 0.0010000002
        with self.assertRaisesRegex(SchemaError, "rate conflict"):
            Graph(two, None, types=types)

    def test_seed_and_undetermined_rate(self):
        constant = schema([{"id": "c", "type": "Constant"}, {"id": "g", "type": "Gain"}], [("c", "g", 0)])
        with self.assertRaisesRegex(SchemaError, r"the rate of 'c' cannot be determined \(connected to: c, g\)"):
            Graph(constant)
        Graph(constant, rate_from_step_ns(10_000_000))
        with self.assertRaisesRegex(SchemaError, "the rate of 'a' cannot be determined"):
            Graph(self.integrators())

    def test_invalid_steps(self):
        for dt, message in ((0, "positive, finite"), (-0.01, "positive, finite"), (1e-10, "between 1 ns and 9e9 s")):
            with self.subTest(dt), self.assertRaisesRegex(SchemaError, message):
                schema_rate({"dt": dt})

    def test_schema_rate(self):
        self.assertEqual(schema_rate({"dt": 0.001}), Fraction(1000))
        self.assertEqual(schema_rate({"dt": 0.5}, step_rate_hz=10), Fraction(2))  # dt first
        self.assertEqual(schema_rate({}, step_rate_hz=10), Fraction(10))
        self.assertIsNone(schema_rate({}))
        # The simplest rational within binary64 precision (Rate::from_seconds): 3 Hz stays 3 Hz,
        # 44.1 kHz stays 44.1 kHz, and a dt and its 1/dt in Hz agree.
        self.assertEqual(rate_from_hz(3), Fraction(3))
        self.assertEqual(rate_from_hz(44_100), Fraction(44_100))
        self.assertEqual(rate_from_seconds(1 / 3), Fraction(3))
        for dt in (0.01, 1 / 48_000, 2.5e-7, 0.1):
            self.assertEqual(rate_from_seconds(dt), rate_from_hz(1 / dt), dt)
        for dt in ("0.1", True, None):
            with self.subTest(dt), self.assertRaisesRegex(SchemaError, "'dt' must be"):
                schema_rate({"dt": dt})

    def test_deployment_is_seeded_by_the_diagram_dt(self):
        from s7node.runtime import Executor

        executor = Executor(log=lambda _: None)
        constant = schema([{"id": "c", "type": "Constant"}])
        self.assertEqual(executor.stage(constant, 10_000_000).step_ns, 10_000_000)
        with self.assertRaisesRegex(SchemaError, "cannot be determined"):
            executor.stage(constant, None)
        # The diagram's dt is every element's rate: the integrator adopts it, and the same
        # diagram at another dt runs with that step (doc/S7_Sample_Rate_Model.md section 8).
        diagram = {"dt": 0.01, "schema": schema([{"id": "x", "type": "EulerIntegrator", "node": NODE},
                                                  {"id": "k", "type": "Constant", "node": NODE}], [("k", "x", 0)])}
        staged = executor.stage(diagrams.extract_node_schema(diagram, NODE), diagrams.model_time_step_ns(diagram))
        self.assertEqual(staged.graph.elements["x"].dt, 0.01)
        diagram["dt"] = 0.02
        staged = executor.stage(diagrams.extract_node_schema(diagram, NODE), diagrams.model_time_step_ns(diagram))
        self.assertEqual(staged.graph.elements["x"].dt, 0.02)
        # An element that declares its own rate must still match the run's (NodeRuntime::set_model_time_rate).
        executor.types = {**executor.types, "Pinned": Pinned}
        diagram["schema"]["elements"].append({"id": "p", "type": "Pinned", "params": {"hz": 100}, "node": NODE})
        with self.assertRaisesRegex(SchemaError, "model-time rate 50 Hz conflicts with element 'p' at 100 Hz"):
            executor.stage(diagrams.extract_node_schema(diagram, NODE), diagrams.model_time_step_ns(diagram))


class TrapezoidTest(unittest.TestCase):
    """The implicit TrapezoidIntegrator (s7l2/docs/TRAPEZOID_INTEGRATION.md)."""

    def decay(self, dt, k, initial=1.0, order=1):
        elements = [{"id": "x", "type": "TrapezoidIntegrator", "params": {"initial_value": initial}},
                    {"id": "f", "type": "Gain", "params": {"factor": -k}}]
        return Graph(schema(elements[::order], [("x", "f", 0), ("f", "x", 0)]), rate_from_seconds(dt))

    def oscillator(self, dt, reverse=False):
        # x' = v, v' = -x: two implicit states coupled directly, without a Delay.
        elements = [{"id": "x", "type": "TrapezoidIntegrator", "params": {"initial_value": 1}},
                    {"id": "v", "type": "TrapezoidIntegrator", "params": {}},
                    {"id": "minus_x", "type": "Gain", "params": {"factor": -1}}]
        return Graph(schema(elements[::-1] if reverse else elements,
                            [("v", "x", 0), ("x", "minus_x", 0), ("minus_x", "v", 0)]), rate_from_seconds(dt))

    def test_scalar_decay_follows_the_exact_discrete_solution(self):
        # x' = -k x: x[n+1] = x[n] (1 - k dt/2) / (1 + k dt/2); x[n] is visible after step n + 1.
        dt, k = 0.01, 2.0
        g = self.decay(dt, k)
        factor = (1 - k * dt / 2) / (1 + k * dt / 2)
        values = [x for x, in run(g, 200, "x")]
        self.assertEqual(values[0], 1.0)
        for n, x in enumerate(values):
            self.assertTrue(math.isclose(x, factor ** n, rel_tol=1e-12), (n, x, factor ** n))

    def test_coupled_states_keep_the_energy_of_a_conservative_oscillator(self):
        # The trapezoid map of a linear oscillator is a rotation: x^2 + v^2 stays 1.
        g = self.oscillator(0.01)
        for _ in range(20_000):  # 200 model seconds
            g.step()
            energy = g.sample("x") ** 2 + g.sample("v") ** 2
        self.assertTrue(math.isclose(energy, 1.0, rel_tol=1e-9), energy)
        # Its phase advances by 2 atan(dt/2) per step, close to dt.
        theta = 2 * math.atan(0.01 / 2) * (g.steps - 1)
        self.assertTrue(math.isclose(g.sample("x"), math.cos(theta), abs_tol=1e-8))

    def test_result_does_not_depend_on_declaration_order(self):
        a, b = self.oscillator(0.05), self.oscillator(0.05, reverse=True)
        self.assertEqual(run(a, 500, "x", "v"), run(b, 500, "x", "v"))

    def test_derivative_through_stateful_feedthrough_is_refused(self):
        with self.assertRaisesRegex(SchemaError, "stateful direct-feedthrough element 'acc'"):
            Graph(schema([{"id": "x", "type": "TrapezoidIntegrator", "params": {}},
                          {"id": "acc", "type": "Accumulator"}], [("x", "acc", 0), ("acc", "x", 0)]), Fraction(10))
        # A stateful element the derivative does not reach through a trial state is fine:
        # the oscillator is held for the step, like any source.
        g = Graph(schema([{"id": "x", "type": "TrapezoidIntegrator", "params": {}},
                          {"id": "o", "type": "AnalogOscillator", "params": {"frequency_hz": 1}},
                          {"id": "sum", "type": "Adder", "params": {"weights": [1, -1]}}],
                         [("o", "sum", 0), ("x", "sum", 1), ("sum", "x", 0)]), Fraction(4))
        self.assertEqual([e.id for e in g.trapezoid_rhs], ["sum"])
        run(g, 8, "x")

    def test_nonconvergence_restores_the_published_state(self):
        # x' = -k x with k dt / 2 = 5: the fixed-point iteration is not contractive.
        g = self.decay(1.0, 10.0)
        with self.assertRaisesRegex(RuntimeError, "did not converge after 64 iterations"):
            g.step()
        self.assertEqual((g.steps, g.sample("x"), g.sample("f")), (0, 1.0, 0.0))
        with self.assertRaisesRegex(RuntimeError, "did not converge"):
            g.step()  # retried from the same state, failing the same way
        self.assertEqual((g.steps, g.sample("x")), (0, 1.0))

    def test_sampled_mode_integrates_supplied_samples(self):
        # A ramp 0, 1, 2, ... integrates exactly: y[n] = n^2 / 2 (dt = 1); direct feedthrough.
        g = Graph(schema([{"id": "one", "type": "Constant", "params": {"value": 1}},
                          {"id": "ramp", "type": "Accumulator", "params": {"initial_value": -1}},
                          {"id": "y", "type": "TrapezoidIntegrator", "params": {"mode": "sampled"}}],
                         [("one", "ramp", 0), ("ramp", "y", 0)]), Fraction(1))
        self.assertEqual([y for y, in run(g, 5, "y")], [n * n / 2 for n in range(5)])
        with self.assertRaisesRegex(SchemaError, "cycle without causal memory"):
            Graph(schema([{"id": "y", "type": "TrapezoidIntegrator", "params": {"mode": "sampled"}},
                          {"id": "f", "type": "Gain", "params": {"factor": -1}}], [("y", "f", 0), ("f", "y", 0)]))

    def test_implicit_element_is_stepped_only_by_the_graph(self):
        with self.assertRaisesRegex(RuntimeError, "coupled numerical stage"):
            TrapezoidIntegrator("x", {}).step([0.0])


class DiagramTest(unittest.TestCase):
    def diagram(self, connections, streams=None):
        d = {"schema": schema([{"id": "a", "type": "Constant", "node": NODE},
                               {"id": "b", "type": "Gain", "node": NODE},
                               {"id": "c", "type": "Gain", "node": OTHER}], connections)}
        if streams is not None:
            d["streams"] = streams
        return d

    def test_node_part(self):
        part = diagrams.extract_node_schema(self.diagram([("a", "b", 0)]), NODE)
        self.assertEqual(part["name"], f"t@{NODE}")
        self.assertEqual([e["id"] for e in part["elements"]], ["a", "b"])
        self.assertNotIn("node", part["elements"][0])
        self.assertEqual(len(part["connections"]), 1)
        self.assertEqual(diagrams.placed_nodes(self.diagram([])), [NODE, OTHER])

    def test_connection_between_nodes_is_refused(self):
        # Network boundaries are explicit (S7_Architecture_Overview.md): nothing is inserted.
        with self.assertRaisesRegex(SchemaError, "crosses nodes"):
            diagrams.extract_node_schema(self.diagram([("a", "b", 0), ("b", "c", 0)]), NODE)
        with self.assertRaisesRegex(SchemaError, "'streams' list"):
            diagrams.extract_node_schema(self.diagram([("a", "b", 0)], [{"stream_id": "x"}]), NODE)

    def test_explicit_boundary_peers(self):
        stream = "5d4c3b2a-1f0e-4d9c-8b7a-6f5e4d3c2b1a"
        diagram = {"schema": schema([{"id": "a", "type": "Constant", "node": NODE},
                                     {"id": "send", "type": "NetSink", "node": NODE,
                                      "params": {"type": "F64", "stream_id": stream}},
                                     {"id": "receive", "type": "NetSource", "node": OTHER,
                                      "params": {"type": "F64", "stream_id": stream}},
                                     {"id": "c", "type": "Gain", "node": OTHER}],
                                    [("a", "send", 0), ("receive", "c", 0)])}
        consumer = diagrams.extract_node_schema(diagram, OTHER)
        self.assertEqual([e["id"] for e in consumer["elements"]], ["receive", "c"])
        self.assertEqual(consumer["elements"][0]["params"]["producer_node"], NODE)
        diagram["runtime_nodes"] = [{"node_uuid": NODE, "endpoint": "wss://127.0.0.1:9101/control"},
                                    {"node_uuid": OTHER, "endpoint": "wss://127.0.0.1:9102/control",
                                     "data_endpoint": "wss://127.0.0.1:9202/data", "data_security": "mtls"}]
        self.assertEqual([(p.url, p.node_uuid) for p in diagrams.producer_endpoints(diagram, OTHER)],
                         [("wss://127.0.0.1:9101/control", NODE)])
        self.assertEqual(diagrams.producer_endpoints(diagram, NODE), [])
        diagram["runtime_nodes"][1]["data_endpoint"] = "ws://127.0.0.1:9202/data"
        with self.assertRaisesRegex(SchemaError, "conflicts with data_security"):
            diagrams.parse_runtime_nodes(diagram)

    def test_model_time_step(self):
        self.assertEqual(diagrams.model_time_step_ns({"dt": 0.001}), 1_000_000)
        self.assertIsNone(diagrams.model_time_step_ns({}))
        with self.assertRaises(SchemaError):
            diagrams.model_time_step_ns({"dt": 0})


def free_port() -> int:
    import socket

    with socket.socket(type=socket.SOCK_DGRAM) as s:
        s.bind(("127.0.0.1", 0))
        return s.getsockname()[1]


class NodeProcess:
    """An s7node process on a free port with its own state directory."""

    def __init__(self, config: dict, state_dir: Path, *args):
        server = config.setdefault("websocket", {}).setdefault("server", {})
        server.setdefault("tls", {"cert_file": str(CERTS / "s7_runtime_node.cert.pem"),
                                 "key_file": str(CERTS / "s7_runtime_node.key.pem"),
                                 "ca_file": str(CERTS / "s7_root_ca.cert.pem")})
        self.port = free_port()
        config.setdefault("websocket", {}).setdefault("server", {})["port"] = self.port
        path = state_dir.parent / f"{state_dir.name}.json"
        path.write_text(json.dumps(config))
        self.process = subprocess.Popen(
            [sys.executable, "-m", "s7node", "--schema", str(path), "--state-dir", str(state_dir), *args],
            cwd=ROOT, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
        self.lines = []
        for line in self.process.stdout:  # ready once it prints its control URL
            self.lines.append(line)
            if line.startswith("runtime.listen_url="):
                break

    def stop(self) -> str:
        self.process.terminate()
        output, _ = self.process.communicate(timeout=10)
        return "".join(self.lines) + output


def have_cryptography() -> bool:
    try:
        import cryptography  # noqa: F401
    except ImportError:
        return False
    return True


@unittest.skipUnless(have_cryptography() and CERTS.exists(), "needs the cryptography package and s7l2 test certificates")
class ConformanceTest(unittest.TestCase):
    def test_control_fixtures(self):
        """The control protocol conformance script, over mTLS, except its data-stream steps."""
        from check_control_fixtures import run

        from s7node.tls import client_context, load_certificate_file

        studio = load_certificate_file(str(CERTS / "s7_studio.cert.pem"))
        config = {
            "websocket": {"server": {"bind_address": "127.0.0.1", "tls": {
                "cert_file": str(CERTS / "s7_runtime_node.cert.pem"), "key_file": str(CERTS / "s7_runtime_node.key.pem"),
                "ca_file": str(CERTS / "s7_root_ca.cert.pem")}}},
            "control": {"studio_key_purpose_oid": "2.25.4266950079767543379770189370854073200",
                        "studio_certificate_sha256": studio.fingerprint_sha256, "max_configuration_bytes": 2048},
            "clock": {"assume_synchronized": True},
        }
        ca = str(CERTS / "s7_root_ca.cert.pem")
        contexts = {"anonymous": client_context(ca),
                    "studio": client_context(ca, str(CERTS / "s7_studio.cert.pem"), str(CERTS / "s7_studio.key.pem"))}
        with tempfile.TemporaryDirectory() as tmp:
            node = NodeProcess(config, Path(tmp) / "node")
            try:
                failures = asyncio.run(run(f"wss://127.0.0.1:{node.port}", contexts, skip_streams=True))
            finally:
                output = node.stop()
            self.assertEqual(failures, 0, output)
            # The committed revision 1 was persisted and is restored by the next process.
            node = NodeProcess(config, Path(tmp) / "node")
            output = node.stop()
            self.assertIn("deployment.restored deployment_id=fixture-deployment revision=1", output)


@unittest.skipUnless(have_cryptography() and CERTS.exists(), "needs the cryptography package and s7l2 test certificates")
class AuthorizationTest(unittest.TestCase):
    """G3: only the pinned Studio may change a node, over mutual TLS, as in C++ (s7runtime
    deployment_smoke). Every other verified peer is refused with UNAUTHORIZED, and the node logs
    the refusal with the peer's certificate fingerprint."""

    STUDIO_PURPOSE = "2.25.4266950079767543379770189370854073200"

    def refusals(self, control, peers):
        """PREPARE_DEPLOYMENT from each named client context; returns (responses, node log)."""
        from s7node.websocket import connect

        config = {"websocket": {"server": {"bind_address": "127.0.0.1", "tls": {
            "cert_file": str(CERTS / "s7_runtime_node.cert.pem"), "key_file": str(CERTS / "s7_runtime_node.key.pem"),
            "ca_file": str(CERTS / "s7_root_ca.cert.pem")}}}, "clock": {"assume_synchronized": True}}
        if control is not None:
            config["control"] = control

        async def prepare(port, context):
            ws = await connect("127.0.0.1", port, "/control", ssl=context)
            await ws.send(json.dumps({"type": "PREPARE_DEPLOYMENT", "request_id": "p", "protocol_version": 1, "deployment": {}}))
            response = json.loads(await ws.recv())
            await ws.close()
            return response

        with tempfile.TemporaryDirectory() as tmp:
            node = NodeProcess(config, Path(tmp) / "node")
            try:
                responses = {name: asyncio.run(prepare(node.port, context)) for name, context in peers.items()}
            finally:
                output = node.stop()
        return responses, output

    def test_only_the_pinned_studio_may_change_a_node(self):
        from s7node.tls import client_context, load_certificate_file

        ca = str(CERTS / "s7_root_ca.cert.pem")
        studio_cert = load_certificate_file(str(CERTS / "s7_studio.cert.pem"))
        node_cert = load_certificate_file(str(CERTS / "s7_runtime_node_b.cert.pem"))
        studio = client_context(ca, str(CERTS / "s7_studio.cert.pem"), str(CERTS / "s7_studio.key.pem"))
        other_node = client_context(ca, str(CERTS / "s7_runtime_node_b.cert.pem"), str(CERTS / "s7_runtime_node_b.key.pem"))

        def refused(response, reason):
            self.assertEqual((response["type"], response["code"]), ("ERROR", "UNAUTHORIZED"), response)
            self.assertIn(reason, response["message"])

        # Pinned to the Studio certificate: a runtime node's certificate (no Studio key purpose) is
        # authenticated but not authorized; the pinned Studio passes authorization.
        pinned = {"studio_key_purpose_oid": self.STUDIO_PURPOSE, "studio_certificate_sha256": studio_cert.fingerprint_sha256}
        responses, output = self.refusals(pinned, {"node": other_node, "studio": studio})
        refused(responses["node"], "does not carry the control-node key purpose")
        self.assertNotEqual(responses["studio"].get("code"), "UNAUTHORIZED", responses["studio"])
        self.assertIn(f"code=UNAUTHORIZED peer_certificate_sha256={node_cert.fingerprint_sha256}", output)

        # Pinned to another certificate: the Studio's certificate, valid and with the key purpose, is refused.
        responses, output = self.refusals({**pinned, "studio_certificate_sha256": "ab" * 32}, {"studio": studio})
        refused(responses["studio"], "not the authorized Studio certificate")
        self.assertIn(f"code=UNAUTHORIZED peer_certificate_sha256={studio_cert.fingerprint_sha256}", output)

        # No Studio configured: nobody may change the node.
        responses, _ = self.refusals(None, {"studio": studio})
        refused(responses["studio"], "No authorized Studio is configured")


class AnonymousQuicControlTest(unittest.TestCase):
    def test_read_only_requests_and_refused_mutation(self):
        from s7node.websocket import connect

        async def talk(port):
            from s7node.tls import client_context
            ws = await connect("127.0.0.1", port, "/control", ssl=client_context(str(CERTS / "s7_root_ca.cert.pem")))
            responses = []
            for request in ({"type": "HELLO", "request_id": "h", "protocol_version": 1},
                            {"type": "LIST_DEPLOYMENTS", "request_id": "l", "protocol_version": 1},
                            {"type": "GET_NODE_INFO", "request_id": "i", "protocol_version": 1},
                            {"type": "PREPARE_DEPLOYMENT", "request_id": "p", "protocol_version": 1, "deployment": {}}):
                await ws.send(json.dumps(request))
                responses.append(json.loads(await ws.recv()))
            await ws.close()
            return responses

        startup = schema([{"id": "c", "type": "Constant", "params": {"value": 1}},
                          {"id": "acc", "type": "Accumulator", "params": {}}], [("c", "acc", 0)])
        with tempfile.TemporaryDirectory() as tmp:
            node = NodeProcess({**startup, "execution": {"step_rate_hz": 50}}, Path(tmp) / "node")
            try:
                hello, deployments, info, prepare = asyncio.run(talk(node.port))
            finally:
                node.stop()
        self.assertEqual(hello["type"], "HELLO_OK")
        self.assertEqual(hello["status"], "idle")
        self.assertEqual(deployments["execution"], "stepping")
        self.assertEqual(deployments["timing"]["pacing"], "rate")
        self.assertEqual((prepare["type"], prepare["code"]), ("ERROR", "CERTIFICATE_REQUIRED"))
        # Every type the node transports (ADR-023): the original catalog, 0x0001-0x0206, and CI12.
        self.assertEqual(sorted(info["data_protocol"]["signal_types"]), sorted(
            ["I8", "U8", "I12", "U12", "I16", "U16", "I32", "U32", "I64", "U64", "I128", "U128", "F16", "F32", "F64",
             "F128", "C16", "C32", "C64", "C128", "CI8", "CU8", "CI16", "CI32", "CI64", "CI128", "CI12"]))
        # Static causal schedule v1 (ADR-027): without it the deployment client refuses the node.
        self.assertEqual(info["causal_schedule_versions"], [1])


OFFSET_LIBRARY = """
from s7core import Element, Param, Port


class Offset(Element):
    description = "Adds a constant to its input"
    input_ports = (Port("in"),)
    parameters = (Param("offset", "real", 0.5),)

    def __init__(self, element_id, params):
        super().__init__(element_id, params)
        self.offset = self.read(params, "offset")

    def step(self, inputs):
        self.outputs[0] = inputs[0] + self.offset


class _Helper(Element):  # private: not registered
    pass
"""


class LibraryTest(unittest.TestCase):
    def test_loading(self):
        from s7node.elements import NODE_ELEMENT_TYPES
        from s7node.library import LibraryError, load_libraries

        with tempfile.TemporaryDirectory() as tmp:
            found = Path(tmp) / "found.py"
            found.write_text(OFFSET_LIBRARY)
            explicit = Path(tmp) / "explicit.py"
            explicit.write_text(OFFSET_LIBRARY + "\n\ndef register(registry):\n    registry.register(Offset, 'Shift')\n")
            types = load_libraries([str(found)], NODE_ELEMENT_TYPES)
            self.assertEqual(set(types) - set(NODE_ELEMENT_TYPES), {"Offset"})
            self.assertNotIn("Offset", NODE_ELEMENT_TYPES)  # the node's registry is a new one
            self.assertEqual(set(load_libraries([str(explicit)], NODE_ELEMENT_TYPES)) - set(NODE_ELEMENT_TYPES),
                             {"Shift"})
            with self.assertRaisesRegex(LibraryError, "'Offset' is already registered"):
                load_libraries([str(found), str(found)], NODE_ELEMENT_TYPES)
            clash = Path(tmp) / "clash.py"
            clash.write_text("from s7core import Element, Port\n\n\nclass Gain(Element):\n"
                             "    input_ports = (Port('in'),)\n\n    def step(self, inputs):\n        pass\n")
            with self.assertRaisesRegex(LibraryError, "DeclarationError: element type 'Gain' is already registered"):
                load_libraries([str(clash)], NODE_ELEMENT_TYPES)
            with self.assertRaisesRegex(LibraryError, "no such file"):
                load_libraries([str(Path(tmp) / "missing.py")], NODE_ELEMENT_TYPES)

    def test_a_node_runs_and_advertises_a_library_element(self):
        from s7node.websocket import connect

        async def info(port):
            from s7node.tls import client_context
            ws = await connect("127.0.0.1", port, "/control", ssl=client_context(str(CERTS / "s7_root_ca.cert.pem")))
            await ws.send(json.dumps({"type": "GET_NODE_INFO", "request_id": "i", "protocol_version": 1}))
            response = json.loads(await ws.recv())
            await ws.close()
            return response

        startup = schema([{"id": "c", "type": "Constant", "params": {"value": 1}},
                          {"id": "o", "type": "Offset", "params": {"offset": 2}}], [("c", "o", 0)])
        with tempfile.TemporaryDirectory() as tmp:
            library = Path(tmp) / "mylib.py"
            library.write_text(OFFSET_LIBRARY)
            node = NodeProcess({**startup, "execution": {"step_rate_hz": 20}}, Path(tmp) / "node",
                               "--lib", str(library), "--watch", "o")
            try:
                response = asyncio.run(info(node.port))
                time.sleep(1.2)
            finally:
                output = node.stop()
            self.assertIn(f"runtime.library.loaded={library}", output)
            self.assertIn("Offset", [e["type_name"] for e in response["elements"]["catalog"]])
            self.assertRegex(output, r"watch step=\d+ o=3\b")

            bad = Path(tmp) / "bad.py"
            bad.write_text("raise ImportError('broken on purpose')\n")
            node = NodeProcess(dict(startup), Path(tmp) / "node2", "--lib", str(bad))
            output = node.stop()
            self.assertEqual(node.process.returncode, 1)
            self.assertIn(f"error: library '{bad}': ImportError: broken on purpose", output)


if __name__ == "__main__":
    unittest.main()
