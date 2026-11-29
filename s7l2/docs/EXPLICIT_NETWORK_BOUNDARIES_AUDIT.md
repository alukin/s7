# Audit: explicit network boundaries (2026-11-29)

**Requirement** (`doc/S7_Architecture_Overview.md`, "Explicit Network
Boundaries"; also `S7_Terminology.md`, `S7_VISION.md` and the ADR "Explicit
Network Boundaries"):
- Distributed execution stays visible in the model.
- Network communication is represented by explicit network I/O elements:
  - **packet streams:** `NetSink` / `NetSource` (typed scalar values,
    batched into packets);
  - **vector / frame streams:** `NetFrameSink` / `NetFrameSource`
    (multichannel frames).
- Network communication "is never inserted implicitly by deployment tools".

**Result (at the time of the audit):** the deployed-diagram path did the
opposite. It inserted the network boundaries itself, and an explicitly placed
boundary pair was accepted but could not work. Sections 1–4 record that state.

**Resolved, 2026-11-29 (maintainer decisions, implemented the same day):**
- **Deployment pairs every explicit boundary** (packet, frame and array)
  by `stream_id`. It checks the pair, derives the data connections, adds the
  schedule edges and runs the capability checks (section 2 fixed:
  `tools/test_explicit_boundaries.py`, ctest `s7_explicit_*`, and
  `s7net_diagram_deployment_smoke`).
- **New elements for array-valued wires:** `NetArraySink` /
  `NetArraySource`, over packet streams, whole arrays per packet.
- **Bindings set by deployment:** a boundary's `producer_node` /
  `consumer_nodes` are ignored in the diagram and overwritten. Studio shows
  them read-only, with the Nil UUID `00000000-0000-0000-0000-000000000000`
  until deployment.
- **Generated stream ends removed** (section 5, items 1–4):
  - `check_network_boundaries` (Studio, `s7ctl`, the deployment client) and
    every node part (C++ `extract_node_schema`, s7py, s7java) refuse a
    connection between nodes and a `streams` list, with the hint to place a
    boundary; nothing is inserted. A node in a pair requires the causal
    schedule.
  - Explicit user actions place a pair: Studio's **Insert Network Boundary**
    on a wire (`wire_context_menu.cpp`, one undoable edit, sink reused for a
    second wire from the same output), `s7ctl insert-boundaries`
    (`insert_network_boundaries`) and `tools/update_diagrams.py --s7ctl` for
    saved files; a saved stream keeps its id and settings.
  - Studio's Run uses its embedded node, built from the headless node's code
    (ADR-030): it runs the part placed on "this Studio"; a `NetSink` there
    discards, a `NetSource` there receives from its deployed producer. A
    boundary is never turned into a wire.
  - Migrated: the G2 example (`programme_send` / `programme_receive`) and its
    generator and tools, the C++, Studio, s7py and s7java tests and
    fixtures, the two-node and mixed scripts, the transport lab, and the
    documents in section 4.

## 1. Confirmed: deployment tools insert network communication

- **The generation itself:** `s7net/src/diagram_deployment.cpp`.
  - `assign_streams` turns every connection between elements placed on
    different nodes into a stream in the diagram's `streams`.
  - `extract_node_schema` adds generated `__stream_<id>_out` (`NetSink`) and
    `__stream_<id>_in` (`NetSource`) elements to each node's part, around
    lines 540–590.
- **Callers:**
  - Studio, "Deploy to Nodes": `s7studio/src/main.cpp:430`,
    `studio_network_service.cpp:35` (`deploy_diagram`);
  - the deployment client: `s7net/src/deployment_client.cpp:231`;
  - `s7ctl check` and `s7ctl deploy`: `s7ctl/src/main.cpp:152`.
- **Runtimes that build node parts with the generated ends:**
  - C++: `s7runtime/src/control_plane.cpp:34, 711, 1318`;
  - s7py: `s7py/s7node/diagram.py` (`extract_node_schema`);
  - s7java: `s7java/src/s7/node/NodePart.java`.
- **The static causal schedule (ADR-027) is built on the generated ends.**
  Planning (`plan_causal_schedule`) adds cross-node edges only for generated
  streams (`diagram_deployment.cpp` around 686–694). The runtime requires a
  `causal_order` only for `__stream_` ids (`runtime_service.cpp` around 763).

## 2. Confirmed: explicitly placed boundaries are accepted but do not work

**Experiment:** two local `s7runtime` nodes and a diagram with an explicit
`NetSink` on node A (`consumer_nodes: [B]`) and an explicit `NetSource` on
node B (`producer_node: A`), with the same `stream_id` and no wire between
nodes, deployed with `s7ctl deploy`.
- `s7ctl deploy` succeeded (exit code 0).
- Node A's producer published (277 elements after 3 s).
- Node B's consumer received nothing: `UNDERRUN`, 0 elements.

**Causes:**
- **No data connection:** `producer_endpoints`
  (`diagram_deployment.cpp:723–747`) derives a node's data connections only
  from the generated `streams` list. Only the old per-node
  `websocket.client` configuration (`s7runtime/examples/schema_minimal*.json`)
  can connect an explicit pair.
- **No stream checks:** no descriptor is built for an explicit pair. Type,
  `data_protocol`, timestamp profile, producer/consumer binding and data
  policy are never checked before PREPARE; the deployment client checks
  capabilities over the generated streams only.
- **No schedule:** a diagram whose only boundaries are explicit gets no
  causal schedule at all (`if (streams.empty())` in `plan_causal_schedule`).
  A feedback loop through explicit boundaries is neither scheduled nor
  validated.

## 3. Examples, tests and tools

- **Bundled multi-node example:** only
  `examples/audio/two_node_equalizer.s7diagram` (G2), and it relies on wires
  between nodes, generated by `tools/generate_g2_audio_example.py`.
  `s7py/examples/damped_oscillator.s7diagram` deploys to a single node.
- **No example deploys a multi-node diagram with explicit boundaries.** The
  only explicit uses are the old per-node schemas
  `s7runtime/examples/schema_minimal.json`, `schema_minimal_node2.json`,
  `schema_frame_sink.json` and `schema_frame_source.json`, which connect by
  node configuration, not by a deployed diagram.
- **Tests and tools that rely on generated boundaries:**
  - C++ tests: `s7net/tests/diagram_deployment_smoke.cpp`,
    `causal_schedule_smoke.cpp`, `s7runtime/tests/deployment_smoke.cpp`,
    `s7tests/cross_node_scheduling_spike.cpp`;
  - Studio tests: `s7studio/tests/deployment_diagram_test.sh`,
    `studio_network_service_test.cpp`, `gui/workflows_test.cpp`,
    `deployment_diagram.json`;
  - scripts: `s7ctl/tests/plugin_types_test.sh`,
    `tools/test_two_node_deployment.sh`, `tools/test_mixed_streams.py`,
    `tools/run_g2_audio_demo.py`, `tools/measure_g2_audio_rate.py`,
    `tools/gen_control_fixtures.py`;
  - s7py: `s7py/tests/test_node.py`, `test_split.py`, `test_schedule.py`
    (and its fixtures, from `tools/gen_schedule_fixtures.py`), and
    `tools/transport_lab/run_pair.py`.
- **Missing test:** no test deploys explicitly placed boundary elements. The
  failure in section 2 is therefore uncovered.

## 4. Documents that describe the implicit insertion

- `doc/S7_Network_Wire_Protocol_v1.md`, section 12.1 item 6 ("each
  connection between elements on different nodes becomes a stream").
- `doc/S7_Control_Protocol_MVP.md`.
- `docs/DISTRIBUTED_CAUSAL_SCHEDULE.md`, `docs/STUDIO_DIAGRAM_EDITOR.md`,
  `docs/LOCAL_HEADLESS_NODES_DEMO.md` and `s7l2/README.md`.
- `docs/DISTRIBUTED_SUPPORT_MATRIX_0.2.0.md`, `s7py/README.md` and
  `docs/G2_AUDIO_CHAIN.md`.

## 5. Possible remedy (for the maintainer's decision)

1. **Deployment validates instead of inserting.**
   - A wire between elements on different nodes is refused, naming it, with
     the hint to place a `NetSink` / `NetSource` (or frame) pair.
   - The planner pairs explicit boundaries by `stream_id` and builds from
     them, with the element parameters as the source of truth: the stream
     descriptor, the producer/consumer binding, data connections
     (`producer_endpoints`), capability and data-policy checks, and the
     causal schedule's cross-node edges.
2. **The runtimes run node parts as drawn.** C++, s7py and later s7java run
   each node's part exactly as drawn, and the schedule names the explicit
   boundary elements.
3. **Studio offers an explicit user action** to place a boundary pair on a
   selected wire between nodes. The elements are then visible and saved in
   the document, and Deploy never adds any.
4. **Migration:** `tools/update_diagrams.py` converts saved diagrams that
   still wire across nodes into explicit pairs, in the file. Then update the
   G2 example and its generator, the tests and tools in section 3, the
   documents in section 4, and add a test for explicitly placed boundaries.

**Effort estimate:** about 4–6 days across s7net, both runtimes, Studio, the
tools, the tests and the documents. The scope is a maintainer decision:
whether the remedy is a 0.2.0 gate (the support matrix's claims rest on it),
and whether s7java follows.
