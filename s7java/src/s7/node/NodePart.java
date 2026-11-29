// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: GPL-3.0-or-later

package s7.node;

import java.util.ArrayList;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;

import s7.net.DataEndpoint.DataPeer;
import s7.wire.WireFormat;

/**
 * A node's part of a deployed diagram, as s7net's diagram_deployment.cpp extract_node_schema() and
 * producer_endpoints() derive it: its elements and the connections between them, with its explicit
 * network boundaries (NetSink / NetSource paired by stream_id) given the pairing's
 * producer_node / consumer_nodes, and the producer nodes it connects to. Nothing is inserted: a
 * connection between nodes, or a 'streams' list from an earlier version, is refused.
 */
public final class NodePart {
    public final Map<String, Object> schema = new LinkedHashMap<>();
    public final List<DataPeer> dataPeers = new ArrayList<>();
    public final Long stepNs; // the diagram's model-time step

    /** One sink and its sources on other nodes, by stream_id. */
    private record Pair(String sinkNode, String sinkId, List<String> sourceNodes) {
    }

    @SuppressWarnings("unchecked")
    public NodePart(Map<String, Object> diagram, String node) {
        Map<String, Object> source = (Map<String, Object>) diagram.getOrDefault("schema", diagram);
        if (diagram.get("streams") instanceof List<?> streams && !streams.isEmpty()) {
            throw new IllegalArgumentException("The diagram has a 'streams' list: generated network streams are no longer "
                    + "supported; place NetSink / NetSource elements explicitly (tools/update_diagrams.py migrates).");
        }
        Map<String, String> placement = new LinkedHashMap<>();
        Map<String, Pair> pairs = new LinkedHashMap<>();
        for (Object item : (List<Object>) source.get("elements")) {
            Map<String, Object> e = (Map<String, Object>) item;
            String where = e.get("node") instanceof String s ? s : "";
            placement.put((String) e.get("id"), where);
            String type = String.valueOf(e.get("type"));
            Map<String, Object> params = e.get("params") instanceof Map<?, ?> m ? (Map<String, Object>) m : Map.of();
            if (where.isEmpty() || !(type.equals("NetSink") || type.equals("NetSource")) || !(params.get("stream_id") instanceof String id)) {
                continue;
            }
            String key = WireFormat.streamIdText(WireFormat.parseStreamId(id));
            Pair pair = pairs.computeIfAbsent(key, k -> new Pair(null, null, new ArrayList<>()));
            if (type.equals("NetSink")) {
                if (pair.sinkNode() != null) {
                    throw new IllegalArgumentException("Network boundary " + key + " has more than one sink.");
                }
                pairs.put(key, new Pair(where, (String) e.get("id"), pair.sourceNodes()));
            } else {
                pair.sourceNodes().add(where);
            }
        }
        pairs.values().removeIf(p -> p.sinkNode() == null || p.sourceNodes().isEmpty()); // external streams
        List<Object> elements = new ArrayList<>();
        for (Object item : (List<Object>) source.get("elements")) {
            Map<String, Object> e = (Map<String, Object>) item;
            if (!node.equals(placement.get(e.get("id")))) {
                continue;
            }
            Map<String, Object> copy = new LinkedHashMap<>(e);
            copy.remove("node");
            Map<String, Object> params = e.get("params") instanceof Map<?, ?> m ? new LinkedHashMap<>((Map<String, Object>) m) : null;
            if (params != null && params.get("stream_id") instanceof String id) {
                String key = WireFormat.streamIdText(WireFormat.parseStreamId(id));
                Pair pair = pairs.get(key);
                if (pair != null && "NetSink".equals(e.get("type"))) {
                    List<Object> consumers = new ArrayList<>();
                    pair.sourceNodes().forEach(n -> { if (!consumers.contains(n)) consumers.add(n); });
                    params.put("consumer_nodes", consumers); // set by deployment
                } else if (pair != null && "NetSource".equals(e.get("type"))) {
                    params.put("producer_node", pair.sinkNode()); // set by deployment
                    DataPeer peer = peerOf(diagram, pair.sinkNode(), key);
                    if (!dataPeers.contains(peer)) {
                        dataPeers.add(peer);
                    }
                }
                copy.put("params", params);
            }
            elements.add(copy);
        }
        List<Object> connections = new ArrayList<>();
        for (Object item : (List<Object>) source.getOrDefault("connections", List.of())) {
            Map<String, Object> c = (Map<String, Object>) item;
            String from = placement.getOrDefault(c.get("from_element"), "");
            String to = placement.getOrDefault(c.get("to_element"), "");
            String link = c.get("from_element") + ":" + c.get("from_port") + " -> " + c.get("to_element") + ":" + c.get("to_port");
            if (!from.equals(to) && (from.equals(node) || to.equals(node))) {
                throw new IllegalArgumentException("Connection " + link + " crosses nodes: network communication needs "
                        + "explicit NetSink / NetSource elements.");
            }
            if (from.equals(node)) {
                connections.add(new LinkedHashMap<>(c));
            }
        }
        schema.put("name", source.getOrDefault("name", "diagram") + "@" + node);
        schema.put("elements", elements);
        schema.put("connections", connections);
        stepNs = diagram.containsKey("dt") ? stepNs(diagram.get("dt")) : null;
    }

    /** The model-time step in whole nanoseconds; a step that would not advance the grid is refused. */
    private static long stepNs(Object dt) {
        if (!(dt instanceof Number n) || dt instanceof Boolean || !Double.isFinite(n.doubleValue()) || n.doubleValue() <= 0) {
            throw new IllegalArgumentException("The diagram's dt must be a positive finite number of seconds.");
        }
        long ns = Math.round(n.doubleValue() * 1e9);
        if (ns < 1) {
            throw new IllegalArgumentException("The diagram's dt (" + dt + " s) is shorter than one nanosecond.");
        }
        return ns;
    }

    /**
     * The data peer of a stream's producer node, checked as the C++ node's {@code parse_runtime_nodes}:
     * {@code data_endpoint} and {@code data_security} come together, and the URL scheme must match the
     * security mode. This node speaks mTLS only, so the peer must be {@code wss://} with {@code mtls}.
     */
    @SuppressWarnings("unchecked")
    private static DataPeer peerOf(Map<String, Object> diagram, String producerNode, String streamId) {
        for (Object item : (List<Object>) diagram.getOrDefault("runtime_nodes", List.of())) {
            Map<String, Object> n = (Map<String, Object>) item;
            if (!producerNode.equals(n.get("node_uuid"))) {
                continue;
            }
            String where = "Stream " + streamId + ": producer node " + producerNode;
            Object url;
            if (n.containsKey("data_endpoint") || n.containsKey("data_security")) {
                if (!(n.get("data_endpoint") instanceof String) || !(n.get("data_security") instanceof String security)) {
                    throw new IllegalArgumentException(where + " needs both 'data_endpoint' and 'data_security' as strings.");
                }
                if (!security.equals("mtls") && !security.equals("trusted_plaintext")) {
                    throw new IllegalArgumentException(where + ": data_security must be 'mtls' or 'trusted_plaintext'.");
                }
                url = n.get("data_endpoint");
                if (((String) url).startsWith("wss://") != security.equals("mtls")) {
                    throw new IllegalArgumentException(where + ": data_endpoint scheme conflicts with data_security.");
                }
                if (!security.equals("mtls")) {
                    throw new IllegalArgumentException(where + ": data_security 'trusted_plaintext' is not supported by s7java (mTLS only).");
                }
            } else {
                url = n.get("endpoint");
            }
            if (url instanceof String s && !s.isEmpty()) {
                if (!s.startsWith("wss://")) {
                    throw new IllegalArgumentException(where + ": endpoint " + s + " is not wss://; s7java exchanges streams over mTLS only.");
                }
                return new DataPeer(s, producerNode);
            }
        }
        throw new IllegalArgumentException("Stream " + streamId + ": producer node " + producerNode + " has no endpoint in 'runtime_nodes'.");
    }
}
