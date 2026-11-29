# SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
# SPDX-License-Identifier: GPL-3.0-or-later

"""Separate data listeners and the trusted_plaintext profile (s7l2/docs/SPLIT_TRANSPORT.md, ADR-020).

Configuration, advertised URLs and the checks a node makes before it stages a network graph,
with the messages of s7runtime (runtime_service.cpp). The live listeners, isolation and
transport against C++ nodes are covered by s7l2/tools/test_two_node_deployment.sh
(ctest s7_two_node_split_*_py*).

Run from s7py: python3 -m unittest discover -s tests
"""
import sys
import unittest
from pathlib import Path
from types import SimpleNamespace

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from s7core.errors import SchemaError  # noqa: E402
from s7node.control import ControlPlane  # noqa: E402
from s7node.node import NodeConfig, listener_url  # noqa: E402
from s7node.transport import DataEndpoint, DataPeer, StreamTable  # noqa: E402

CERTS = ROOT.parent / "s7l2" / "s7runtime" / "examples" / "certs"
NODE = "11111111-2222-3333-4444-555555555555"
OTHER = "33333333-4444-5555-6666-777777777777"


def config(data=None, require_client_cert=True, port=9002):
    tls = {"cert_file": str(CERTS / "s7_runtime_node.cert.pem"), "key_file": str(CERTS / "s7_runtime_node.key.pem"),
           "ca_file": str(CERTS / "s7_root_ca.cert.pem"), "require_client_cert": require_client_cert}
    websocket = {"server": {"port": port, "tls": tls}}
    if data is not None:
        websocket["data_server"] = data
    return {"websocket": websocket}


class ConfigurationTest(unittest.TestCase):
    def test_data_server(self):
        c = NodeConfig(config({"enabled": True, "port": 9004, "security": "trusted_plaintext"}))
        self.assertEqual((c.data_enabled, c.data_port, c.data_security, c.data_bind_address),
                         (True, 9004, "trusted_plaintext", "127.0.0.1"))   # an empty bind address is loopback
        c = NodeConfig(config({"enabled": True}))
        self.assertEqual(c.data_security, "mtls")   # the default
        self.assertFalse(NodeConfig(config()).data_enabled)

    def test_refusals(self):
        cases = {
            "security must be 'mtls' or 'trusted_plaintext'": config({"enabled": True, "security": "none"}),
            "requires an enabled mTLS control server with required client certificates":
                config({"enabled": True}, require_client_cert=False),
            "must use different ports": config({"enabled": True, "port": 9002}),
        }
        for message, document in cases.items():
            with self.subTest(message), self.assertRaisesRegex(ValueError, message):
                NodeConfig(document)
        # A data listener needs the mTLS control server: without TLS it is refused.
        with self.assertRaisesRegex(ValueError, "requires an enabled mTLS control server"):
            NodeConfig({"websocket": {"server": {}, "data_server": {"enabled": True, "security": "trusted_plaintext"}}})

    def test_listener_url(self):
        # runtime_service.cpp listener_url: advertised else bound; wildcards advertise loopback.
        self.assertEqual(listener_url(True, "0.0.0.0", "", 9002), "wss://127.0.0.1:9002")
        self.assertEqual(listener_url(False, "::", "", 9003), "ws://[::1]:9003")
        self.assertEqual(listener_url(False, "0.0.0.0", "node-a.lan", 9003), "ws://node-a.lan:9003")
        self.assertEqual(listener_url(True, "fe80::1", "", 9002), "wss://[fe80::1]:9002")
        self.assertEqual(listener_url(True, "", "", 9002), "wss://127.0.0.1:9002")


def endpoint(policy, tls=True):
    return DataEndpoint(StreamTable(None), NODE, tls_enabled=tls, data_security=policy, log=lambda _: None)


class PeerPolicyTest(unittest.TestCase):
    """Which producer endpoints a consumer accepts (GraphHost::stage)."""

    def test_trusted_plaintext_needs_the_local_opt_in(self):
        peer = DataPeer("ws://127.0.0.1:9103", OTHER, True)
        for policy in (None, "mtls"):
            with self.subTest(policy), self.assertRaisesRegex(ValueError, "has not enabled trusted_plaintext"):
                endpoint(policy).check_peers([peer])
        endpoint("trusted_plaintext").check_peers([peer])

    def test_no_downgrade_without_the_policy(self):
        # A plaintext URL that the diagram does not declare trusted_plaintext is refused, with or
        # without a local plaintext listener: an encrypted path never falls back to plaintext.
        peer = DataPeer("ws://127.0.0.1:9103", OTHER, False)
        for policy in (None, "mtls", "trusted_plaintext"):
            with self.subTest(policy), self.assertRaisesRegex(ValueError, "require explicit trusted_plaintext policy"):
                endpoint(policy).check_peers([peer])
        endpoint(None).check_peers([DataPeer("wss://127.0.0.1:9103", OTHER, False)])


STREAM = "5d4c3b2a-1f0e-4d9c-8b7a-6f5e4d3c2b1a"


def network_part(order=True):
    elements = [{"id": "receive", "type": "NetSource"}, {"id": "g", "type": "Gain"}]
    part = {"elements": elements, "connections": []}
    if order:
        part["causal_order"] = [e["id"] for e in elements]
    return part


def diagram(security=None, endpoint_url=None, paired=False):
    node = {"node_uuid": NODE, "endpoint": "wss://127.0.0.1:9002"}
    if security:
        node["data_endpoint"], node["data_security"] = endpoint_url, security
    nodes, elements = [node], []
    if paired:  # an explicit boundary pair: OTHER sends, NODE receives
        nodes.append({"node_uuid": OTHER, "endpoint": "wss://127.0.0.1:9003"})
        elements = [{"id": "send", "type": "NetSink", "node": OTHER, "params": {"type": "F64", "stream_id": STREAM}},
                    {"id": "receive", "type": "NetSource", "node": NODE, "params": {"type": "F64", "stream_id": STREAM}}]
    return {"runtime_nodes": nodes, "schema": {"elements": elements, "connections": []}}


class StagePolicyTest(unittest.TestCase):
    """ControlPlane.check_network_part: a split node runs only graphs that declare its listener."""

    def check(self, policy, d, part=None):
        plane = SimpleNamespace(data=endpoint(policy), descriptor=SimpleNamespace(node_uuid=NODE))
        ControlPlane.check_network_part(plane, d, part or network_part(), [])

    def test_declared_policy_must_match_the_listener(self):
        self.check("trusted_plaintext", diagram("trusted_plaintext", "ws://127.0.0.1:9004"))
        self.check(None, diagram())   # a shared listener: no declaration needed
        message = "data_endpoint/data_security must match its separate data listener policy"
        for d in (diagram(), diagram("mtls", "wss://127.0.0.1:9004")):
            with self.subTest(d["runtime_nodes"][0].get("data_security")), self.assertRaisesRegex(SchemaError, message):
                self.check("trusted_plaintext", d)
        # A graph without streams does not touch the data plane.
        self.check("trusted_plaintext", diagram(), {"elements": [{"id": "c", "type": "Constant"}], "connections": []})

    def test_paired_boundaries_need_a_causal_schedule(self):
        with self.assertRaisesRegex(SchemaError, "requires a validated causal schedule"):
            self.check(None, diagram(paired=True), network_part(order=False))
        self.check(None, diagram(paired=True), network_part())
        # An unpaired boundary is an external stream: no schedule spans it.
        self.check(None, diagram(), network_part(order=False))


if __name__ == "__main__":
    unittest.main()
