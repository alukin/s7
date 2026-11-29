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
        self.refused(half_first, "violates dependency 'sum_in' -> 'half'")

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


class ExplicitBoundaryTest(unittest.TestCase):
    """Explicit network boundaries (S7_Architecture_Overview.md): NetSink / NetSource placed in
    the diagram, paired by stream_id as s7net does, planned by the C++ planner (fixture)."""

    def test_python_node_runs_the_planned_explicit_boundary(self):
        planned = fixture("explicit")
        self.assertNotIn("streams", planned, "no stream is generated")
        pairs = diagrams.explicit_boundaries(planned)
        self.assertEqual(len(pairs), 1)
        self.assertEqual((pairs[0].producer, pairs[0].consumers), ((NODE_A, "send"), [(NODE_B, "receive")]))
        part = diagrams.extract_node_schema(planned, NODE_B)
        self.assertEqual(part["causal_order"], ["receive", "out"])
        receive = next(e for e in part["elements"] if e["id"] == "receive")
        self.assertEqual(receive["params"]["producer_node"], NODE_A, "the pairing completes the binding")
        self.assertEqual([e["id"] for e in part["elements"]], ["receive", "out"], "nothing added")
        planned["runtime_nodes"][0]["endpoint"] = "wss://127.0.0.1:9201"
        self.assertEqual([(p.url, p.node_uuid) for p in diagrams.producer_endpoints(planned, NODE_B)],
                         [("wss://127.0.0.1:9201", NODE_A)])
        self.assertEqual(diagrams.producer_endpoints(planned, NODE_A), [])
        self.assertEqual([e.id for e in build(part).causal_order], ["receive", "out"])
        a_part = diagrams.extract_node_schema(planned, NODE_A)
        send = next(e for e in a_part["elements"] if e["id"] == "send")
        self.assertEqual(send["params"]["consumer_nodes"], [NODE_B])

    def test_refusals(self):
        def refused(change, message):
            planned = fixture("explicit")
            del planned["causal_schedule"]
            change({e["id"]: e for e in planned["schema"]["elements"]}, planned["schema"]["elements"])
            with self.assertRaisesRegex(SchemaError, message):
                diagrams.explicit_boundaries(planned)
        refused(lambda el, _: el["receive"]["params"].update(type="F32"), "differ in 'type'")
        refused(lambda el, _: el["receive"].update(node=NODE_A), "on the sink's node")
        refused(lambda _, lst: lst.append(dict(lst[2], id="send2")), "more than one sink")
        refused(lambda el, _: el["receive"].update(type="NetArraySource"), "different kinds")

    def test_bindings_are_set_by_deployment(self):
        # producer_node / consumer_nodes in the diagram are ignored and overwritten from the pairing;
        # the Nil UUID stands for "not deployed yet".
        planned = fixture("explicit")
        elements = {e["id"]: e for e in planned["schema"]["elements"]}
        elements["receive"]["params"]["producer_node"] = NODE_B
        elements["send"]["params"]["consumer_nodes"] = ["00000000-0000-0000-0000-000000000000"]
        receive = next(e for e in diagrams.extract_node_schema(planned, NODE_B)["elements"] if e["id"] == "receive")
        send = next(e for e in diagrams.extract_node_schema(planned, NODE_A)["elements"] if e["id"] == "send")
        self.assertEqual((receive["params"]["producer_node"], send["params"]["consumer_nodes"]), (NODE_A, [NODE_B]))
        from s7node.net import UNDEPLOYED_NODE, _net_config
        config = _net_config({"stream_id": "6a5b4c3d-2e1f-4a0b-9c8d-7e6f5a4b3c2d", "producer_node": UNDEPLOYED_NODE,
                              "consumer_nodes": [UNDEPLOYED_NODE]}, "NetSource")
        self.assertEqual((config.producer_node, config.consumer_nodes), ("", []), "the Nil UUID is not a node")

    def test_a_wait_cycle_through_explicit_boundaries_is_refused(self):
        planned = fixture("explicit")
        # B's order receives last after sending nothing: still valid. Reverse A's to send before
        # computing: send depends on count, so the local order check refuses it on the node.
        part = diagrams.extract_node_schema(planned, NODE_A)
        part["causal_order"] = ["send", "one", "count"]
        with self.assertRaisesRegex(SchemaError, "violates dependency 'count' -> 'send'"):
            build(part)


if __name__ == "__main__":
    unittest.main()
