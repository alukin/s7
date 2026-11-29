# SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
# SPDX-License-Identifier: GPL-3.0-or-later

"""A node's part of a deployed diagram (s7net/src/diagram_deployment.cpp).

A diagram's schema places each element on a node ("node": node_uuid). The part of a
node is its elements, the connections between them, and an end of each data stream
it takes part in: a NetSink for a stream it produces, a NetSource for one it consumes,
connected where the connection between nodes was (S7_Network_Wire_Protocol_v1.md,
section 12.1 item 6). A connection between nodes without a stream is refused.
"""
from dataclasses import dataclass

from s7core.errors import SchemaError

from . import wire
from .stream import StreamDescriptor


def diagram_schema(diagram: dict) -> dict:
    schema = diagram.get("schema", diagram)
    if not isinstance(schema, dict):
        raise SchemaError("'schema' must be an object")
    return schema


def _elements(schema: dict) -> list:
    elements = schema.get("elements", [])
    if not isinstance(elements, list) or not all(isinstance(e, dict) for e in elements):
        raise SchemaError("schema: 'elements' must be an array of objects")
    return elements


def placed_nodes(diagram: dict) -> list[str]:
    nodes = []
    for element in _elements(diagram_schema(diagram)):
        node = element.get("node")
        if isinstance(node, str) and node not in nodes:
            nodes.append(node)
    return nodes


def model_time_step_ns(diagram: dict) -> int | None:
    """The model-time step `dt` (seconds) in whole nanoseconds, or None."""
    dt = diagram.get("dt")
    if dt is None:
        return None
    if isinstance(dt, bool) or not isinstance(dt, (int, float)) or not (1.0 <= dt * 1e9 <= 9e18):
        raise SchemaError("'dt' must be a positive number of seconds (at least 1 ns)")
    return round(dt * 1e9)


def parse_streams(diagram: dict) -> list[StreamDescriptor]:
    streams = diagram.get("streams", [])
    if not isinstance(streams, list):
        raise SchemaError("'streams' must be an array.")
    try:
        return [StreamDescriptor.from_json(entry) for entry in streams]
    except ValueError as error:
        raise SchemaError(str(error)) from None


@dataclass
class RuntimeNode:
    node_uuid: str
    name: str = ""
    endpoint: str = ""
    data_endpoint: str = ""
    data_security: str = ""


def parse_runtime_nodes(diagram: dict) -> list[RuntimeNode]:
    """runtime_nodes, with the split-transport data_endpoint / data_security checked (ADR-020)."""
    from .transport import _parse_ws_url

    entries = diagram.get("runtime_nodes", [])
    if not isinstance(entries, list):
        raise SchemaError("'runtime_nodes' must be an array.")
    nodes = []
    for entry in entries:
        if not isinstance(entry, dict):
            raise SchemaError("runtime_nodes: an entry must be an object.")
        if not isinstance(entry.get("node_uuid"), str):
            raise SchemaError("runtime node: 'node_uuid' must be a string.")
        node = RuntimeNode(entry["node_uuid"])
        if isinstance(entry.get("name"), str):
            node.name = entry["name"]
        if isinstance(entry.get("endpoint"), str):
            node.endpoint = entry["endpoint"]
        if "data_endpoint" in entry or "data_security" in entry:
            for key in ("data_endpoint", "data_security"):
                if not isinstance(entry.get(key), str):
                    raise SchemaError(f"runtime node: '{key}' must be a string.")
            node.data_endpoint, node.data_security = entry["data_endpoint"], entry["data_security"]
            try:
                secure = _parse_ws_url(node.data_endpoint)[0]
            except ValueError as error:
                raise SchemaError(str(error)) from None
            if node.data_security not in ("mtls", "trusted_plaintext"):
                raise SchemaError("runtime node data_security must be 'mtls' or 'trusted_plaintext'.")
            if secure != (node.data_security == "mtls"):
                raise SchemaError("runtime node data_endpoint scheme conflicts with data_security.")
        nodes.append(node)
    return nodes


# Explicit network boundaries (S7_Architecture_Overview.md): sink/source elements placed in the
# diagram, paired by stream_id as s7net's explicit_boundaries does.
_BOUNDARIES = {"NetSink": ("packet", True), "NetSource": ("packet", False),
               "NetFrameSink": ("frame", True), "NetFrameSource": ("frame", False),
               "NetArraySink": ("array", True), "NetArraySource": ("array", False)}
_SHARED = {"packet": ("type", "max_elements_per_packet", "sample_rate", "timestamps"),
           "frame": ("type", "channels", "frame_rate", "encoding", "max_frames_per_packet"),
           "array": ("type", "shape", "max_arrays_per_packet", "sample_rate")}


@dataclass
class BoundaryPair:
    stream_id: str
    kind: str
    producer: tuple[str, str]           # (node, element)
    consumers: list[tuple[str, str]]


def explicit_boundaries(diagram: dict) -> list[BoundaryPair]:
    """One sink and its sources per stream_id, on other nodes (one source per node), agreeing on
    kind, type, shape and packet settings; a boundary whose partner is outside the diagram is an
    external stream and is not returned. Raises SchemaError naming the elements. The pairing's
    nodes are set by deployment (producer_node / consumer_nodes, overwritten)."""
    by_stream: dict[str, list] = {}
    for element in _elements(diagram_schema(diagram)):
        kind = _BOUNDARIES.get(element.get("type")) if isinstance(element, dict) else None
        if kind is None or not isinstance(element.get("node"), str):
            continue
        params = element.get("params") if isinstance(element.get("params"), dict) else {}
        if not isinstance(params.get("stream_id"), str):
            raise SchemaError(f"Network boundary '{element.get('id')}' needs a 'stream_id'.")
        key = wire.stream_id_text(wire.parse_stream_id(params["stream_id"]))
        by_stream.setdefault(key, []).append((element["id"], element["node"], kind, params))
    pairs = []
    for key, ends in sorted(by_stream.items()):
        sinks = [e for e in ends if e[2][1]]
        sources = [e for e in ends if not e[2][1]]
        what = f"Stream {key}"
        if len(sinks) > 1:
            raise SchemaError(f"{what} has more than one sink: '{sinks[0][0]}' and '{sinks[1][0]}'.")
        if not sinks or not sources:
            continue
        sink_id, sink_node, (kind, _), sink_params = sinks[0]
        nodes = set()
        for source_id, node, (source_kind, _), params in sources:
            if source_kind != kind:
                raise SchemaError(f"{what}: sink '{sink_id}' and source '{source_id}' are of different kinds.")
            if node == sink_node:
                raise SchemaError(f"{what}: source '{source_id}' is on the sink's node; a network boundary connects two nodes.")
            if node in nodes:
                raise SchemaError(f"{what} has two sources on node {node}.")
            nodes.add(node)
            for name in _SHARED[kind]:
                a, b = sink_params.get(name), params.get(name)
                if a is not None and b is not None and a != b:
                    raise SchemaError(f"{what}: '{sink_id}' and '{source_id}' differ in '{name}'.")
        # producer_node / consumer_nodes are set by deployment (extract_node_schema overwrites them).
        pairs.append(BoundaryPair(key, kind, (sink_node, sink_id), [(s[1], s[0]) for s in sources]))
    return pairs


def _connection(from_element, from_port, to_element, to_port) -> dict:
    return {"from_element": from_element, "from_port": from_port, "to_element": to_element, "to_port": to_port}


def _index(connection: dict, key: str) -> int:
    value = connection.get(key)
    if isinstance(value, bool) or not isinstance(value, int) or value < 0:
        raise SchemaError(f"connection: '{key}' must be a non-negative integer.")
    return value


def extract_node_schema(diagram: dict, node_uuid: str) -> dict:
    schema = diagram_schema(diagram)
    placement = {}
    for element in _elements(schema):
        if not isinstance(element.get("id"), str):
            raise SchemaError("element: 'id' must be a string.")
        node = element.get("node")
        placement[element["id"]] = node if isinstance(node, str) else ""
    if diagram.get("streams"):
        raise SchemaError("The diagram has a 'streams' list: generated network streams are no longer supported; "
                          "place NetSink / NetSource elements explicitly (s7l2/tools/update_diagrams.py migrates).")

    def on_node(element: str) -> bool:
        return placement.get(element) == node_uuid

    name = schema.get("name") if isinstance(schema.get("name"), str) else "diagram"
    elements = [{key: value for key, value in e.items() if key != "node"} for e in _elements(schema) if on_node(e["id"])]
    # Explicit boundaries on this node: the pairing names their peers; producer_node /
    # consumer_nodes are set by deployment, overwriting any value (never inserted elements).
    complete = {}
    for pair in explicit_boundaries(diagram):
        complete[pair.producer[1]] = ("consumer_nodes", [node for node, _ in pair.consumers])
        for _, element in pair.consumers:
            complete[element] = ("producer_node", pair.producer[0])
    for element in elements:
        if element["id"] in complete:
            key, value = complete[element["id"]]
            element["params"] = {**(element.get("params") or {}), key: value}
    connections = []

    raw = schema.get("connections", [])
    if not isinstance(raw, list):
        raise SchemaError("schema: 'connections' must be an array.")
    for c in raw:
        if not isinstance(c, dict):
            raise SchemaError("schema: a connection must be an object")
        for key in ("from_element", "to_element"):
            if not isinstance(c.get(key), str):
                raise SchemaError(f"connection: '{key}' must be a string.")
        link = (c["from_element"], _index(c, "from_port"), c["to_element"], _index(c, "to_port"))
        from_here, to_here = on_node(link[0]), on_node(link[2])
        described = f"{link[0]}:{link[1]} -> {link[2]}:{link[3]}"
        if from_here and to_here:
            connections.append(_connection(*link))
        elif from_here or to_here:
            raise SchemaError(f"Connection {described} crosses nodes: network communication needs explicit "
                              "NetSink / NetSource elements.")
    part = {"name": f"{name}@{node_uuid}", "elements": elements, "connections": connections}
    if "causal_schedule" in diagram:
        validate_schedule(diagram)
        order = diagram["causal_schedule"]["nodes"].get(node_uuid)
        if not isinstance(order, list):
            raise SchemaError(f"causal_schedule has no element order for node {node_uuid}")
        part["causal_order"] = order
    return part


def validate_schedule(diagram: dict) -> None:
    """The diagram's causal_schedule (ADR-027) as s7net checks it: version 1, one order per placed
    node, no element twice, and no cycle in the serial orders joined by every stream (a
    stream's sink before its sources)."""
    schedule = diagram["causal_schedule"]
    if not isinstance(schedule, dict):
        raise SchemaError("causal_schedule must be an object.")
    version = schedule.get("version")
    if isinstance(version, bool) or not isinstance(version, int) or version != 1:
        raise SchemaError("Unsupported causal_schedule version.")
    nodes = schedule.get("nodes")
    if not isinstance(nodes, dict):
        raise SchemaError("causal_schedule.nodes must be an object.")
    placed = placed_nodes(diagram)
    if len(nodes) != len(placed):
        raise SchemaError("causal_schedule node membership mismatch.")
    index: dict[tuple[str, str], int] = {}
    edges: list[list[int]] = []
    degree: list[int] = []

    def add_edge(source, target):
        if source not in index or target not in index:
            raise SchemaError("causal_schedule is missing a stream endpoint.")
        edges[index[source]].append(index[target])
        degree[index[target]] += 1

    for node in placed:
        order = nodes.get(node)
        if not isinstance(order, list):
            raise SchemaError(f"causal_schedule has no order for node {node}")
        previous = None
        for element_id in order:
            if not isinstance(element_id, str):
                raise SchemaError("causal_schedule element IDs must be strings.")
            key = (node, element_id)
            if key in index:
                raise SchemaError(f"Duplicate causal_schedule element: {element_id}")
            index[key] = len(index)
            edges.append([])
            degree.append(0)
            if previous is not None:
                add_edge(previous, key)
            previous = key
    for pair in explicit_boundaries(diagram):
        for consumer in pair.consumers:
            add_edge(pair.producer, consumer)
    ready = [i for i, d in enumerate(degree) if d == 0]
    visited = 0
    while ready:
        n = ready.pop()
        visited += 1
        for child in edges[n]:
            degree[child] -= 1
            if degree[child] == 0:
                ready.append(child)
    if visited != len(degree):
        raise SchemaError("causal_schedule introduces a cross-node wait cycle.")


def producer_endpoints(diagram: dict, node_uuid: str) -> list:
    """The data peers this node connects to: the producer node of every explicit boundary pair it
    consumes from, at its data_endpoint (or its endpoint)."""
    from .transport import DataPeer

    endpoints = {node.node_uuid: DataPeer(node.data_endpoint or node.endpoint, node.node_uuid,
                                          node.data_security == "trusted_plaintext")
                 for node in parse_runtime_nodes(diagram)}
    result = []
    for pair in explicit_boundaries(diagram):
        if not any(node == node_uuid for node, _ in pair.consumers):
            continue
        peer = endpoints.get(pair.producer[0])
        if peer is None or not peer.url:
            raise SchemaError(f"Stream {pair.stream_id}: producer node {pair.producer[0]} (sink '{pair.producer[1]}') "
                              "has no endpoint in 'runtime_nodes'.")
        if peer not in result:
            result.append(peer)
    return result
