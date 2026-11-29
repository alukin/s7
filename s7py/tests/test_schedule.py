# SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
# SPDX-License-Identifier: GPL-3.0-or-later

"""Static causal schedules (ADR-027, s7l2/docs/DISTRIBUTED_CAUSAL_SCHEDULE.md).

The fixtures are diagrams planned by the C++ planner (tools/gen_schedule_fixtures.py,
s7ctl check --write) across a C++ node and this Python node. s7py must accept exactly
these plans, execute its node's order, and refuse a stale or malformed one with the
same checks and messages as s7net (validate_schedule) and s7core (the compiler).

Run from s7py: python3 -m unittest discover -s tests
"""
import copy
import json
import sys
import unittest
from fractions import Fraction
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from s7node import diagram as diagrams  # noqa: E402
from s7node.graph import Graph, SchemaError  # noqa: E402

FIXTURES = ROOT / "tests" / "fixtures" / "schedule"
NODE_A = "11111111-2222-3333-4444-555555555555"   # C++
NODE_B = "33333333-4444-5555-6666-777777777777"   # Python


def fixture(name):
    return json.loads((FIXTURES / f"{name}.json").read_text())


def build(part):
    return Graph(part, Fraction(1000))


class PlannedByCppTest(unittest.TestCase):
    def test_python_node_executes_the_planned_order(self):
        for name in ("chain", "feedback"):
            with self.subTest(name):
                planned = fixture(name)
                order = planned["causal_schedule"]["nodes"][NODE_B]
                part = diagrams.extract_node_schema(planned, NODE_B)
                self.assertEqual(part["causal_order"], order)
                graph = build(part)
                self.assertEqual([e.id for e in graph.causal_order], order)
                graph.step()   # a local step: stream ends without peers send and receive nothing

    def test_feedback_memory_is_outside_the_order(self):
        planned = fixture("feedback")
        part = diagrams.extract_node_schema(planned, NODE_B)
        graph = build(part)
        self.assertNotIn("fb", part["causal_order"])
        self.assertEqual([e.id for e in graph.memory_order], ["fb"])

    def test_the_cpp_node_part_is_also_valid_here(self):
        # The same validation runs on every node: the C++ node's order passes the Python checks.
        planned = fixture("feedback")
        part = diagrams.extract_node_schema(planned, NODE_A)
        self.assertEqual(part["causal_order"], planned["causal_schedule"]["nodes"][NODE_A])
        self.assertEqual([e.id for e in build(part).causal_order], part["causal_order"])

    def test_no_schedule_keeps_the_local_order(self):
        planned = fixture("chain")
        del planned["causal_schedule"]
        self.assertNotIn("causal_order", diagrams.extract_node_schema(planned, NODE_B))


class ScheduleRefusalTest(unittest.TestCase):
    """validate_schedule (s7net diagram_deployment.cpp): checked before this node's part is used."""

    def refused(self, change, message):
        planned = fixture("feedback")
        change(planned)
        with self.assertRaisesRegex(SchemaError, message):
            diagrams.extract_node_schema(planned, NODE_B)

    def test_version(self):
        self.refused(lambda d: d["causal_schedule"].update(version=2), "Unsupported causal_schedule version")
        self.refused(lambda d: d["causal_schedule"].update(version=True), "Unsupported causal_schedule version")

    def test_shape(self):
        self.refused(lambda d: d.update(causal_schedule=[]), "causal_schedule must be an object")
        self.refused(lambda d: d["causal_schedule"].update(nodes=[]), "causal_schedule.nodes must be an object")

    def test_membership(self):
        self.refused(lambda d: d["causal_schedule"]["nodes"].pop(NODE_A), "node membership mismatch")
        self.refused(lambda d: d["causal_schedule"]["nodes"].update({"99999999-0000-4000-8000-000000000000": []}),
                     "node membership mismatch")

    def test_duplicate_and_types(self):
        self.refused(lambda d: d["causal_schedule"]["nodes"][NODE_B].append("half"), "Duplicate causal_schedule element: half")
        self.refused(lambda d: d["causal_schedule"]["nodes"][NODE_B].append(7), "element IDs must be strings")

    def test_missing_stream_endpoint(self):
        def drop_source(d):
            d["causal_schedule"]["nodes"][NODE_B] = [i for i in d["causal_schedule"]["nodes"][NODE_B] if not i.endswith("_in")]
        self.refused(drop_source, "missing a stream endpoint")

    def test_cross_node_wait_cycle(self):
        # Planned: A = [one, in(fb), sum, out(sum)], B = [out(fb), in(sum), half]. If B sent fb
        # only after receiving sum, A would wait for B's fb while B waits for A's sum. B's own
        # order stays locally valid (fb is causal memory), so only the joined graph shows it.
        def send_fb_last(d):
            b = d["causal_schedule"]["nodes"][NODE_B]
            sink = next(i for i in b if i.endswith("_out"))
            b.remove(sink)
            b.append(sink)
        self.refused(send_fb_last, "cross-node wait cycle")


class OrderRefusalTest(unittest.TestCase):
    """The compiler's checks of a node's causal_order (s7core compiler.cpp)."""

    def part(self, change):
        part = diagrams.extract_node_schema(fixture("feedback"), NODE_B)
        change(part["causal_order"])
        return part

    def refused(self, change, message):
        with self.assertRaisesRegex(SchemaError, message):
            build(self.part(change))

    def test_incomplete(self):
        self.refused(lambda order: order.pop(), "every flattened direct-feedthrough element exactly once")

    def test_memory_element(self):
        self.refused(lambda order: order.__setitem__(-1, "fb"), "unknown, memory or duplicate element: 'fb'")

    def test_unknown_and_duplicate(self):
        self.refused(lambda order: order.__setitem__(-1, "ghost"), "unknown, memory or duplicate element: 'ghost'")
        self.refused(lambda order: order.__setitem__(0, order[1]), "unknown, memory or duplicate element")

    def test_dependency(self):
        def half_first(order):
            half = order.pop()
            order.insert(0, half)
        self.refused(half_first, "violates dependency '__stream_.*_in' -> 'half'")

    def test_shape(self):
        part = diagrams.extract_node_schema(fixture("chain"), NODE_B)
        part["causal_order"] = "out"
        with self.assertRaisesRegex(SchemaError, "must be an array of element IDs"):
            build(part)

    def test_requested_order_is_executed(self):
        # Two independent elements: the declaration order differs from the requested one.
        schema = {"name": "t", "elements": [{"id": "a", "type": "Constant"}, {"id": "b", "type": "Constant"}],
                  "connections": [], "causal_order": ["b", "a"]}
        self.assertEqual([e.id for e in Graph(schema, Fraction(1)).causal_order], ["b", "a"])
        schema = copy.deepcopy(schema)
        del schema["causal_order"]
        self.assertEqual([e.id for e in Graph(schema, Fraction(1)).causal_order], ["a", "b"])


if __name__ == "__main__":
    unittest.main()
