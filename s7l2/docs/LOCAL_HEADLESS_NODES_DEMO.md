# Local Headless Nodes Demo

Run two local headless `s7runtime` nodes and discover them in `s7studio`. Commands are run from the `s7l2` directory.

## 1) Build

```bash
cmake -S . -B build
cmake --build build --parallel
```

## 2) Start two local nodes over QUIC

The starter schemas keep networking disabled until you supply credentials. From the `s7l2` directory, generate two loopback configurations using the repository's development certificates. Each runtime needs its own state directory.

```bash
mkdir -p /tmp/s7-quic-demo
python3 - <<'DEMO'
from pathlib import Path
import json
examples = Path("s7runtime/examples").resolve()
for role, schema, identity in (("a", "schema_minimal", "s7_runtime_node"),
                               ("b", "schema_minimal_node2", "s7_runtime_node_b")):
    node = json.loads((examples / (schema + ".json")).read_text())
    certs = examples / "certs"
    credentials = {"enabled": True, "ca_file": str(certs / "s7_root_ca.cert.pem"),
                   "cert_file": str(certs / (identity + ".cert.pem")),
                   "key_file": str(certs / (identity + ".key.pem")), "require_client_cert": True}
    node["websocket"]["server"].update(enabled=True, bind_address="127.0.0.1", tls=credentials)
    if role == "b":
        node["websocket"]["client"].update(enabled=True, tls=credentials)
    Path("/tmp/s7-quic-demo", role + ".json").write_text(json.dumps(node))
DEMO
```

Start the producer and consumer in separate terminals.

```bash
./build/s7runtime/s7runtime --schema /tmp/s7-quic-demo/a.json --state-dir /tmp/s7-node-a --start-net --serve-forever
```

```bash
./build/s7runtime/s7runtime --schema /tmp/s7-quic-demo/b.json --state-dir /tmp/s7-node-b --start-net --serve-forever
```

Both schemas set `"execution": { "step_rate_hz": 10 }`, so each node steps its startup graph 10 times per second while serving (a deployed diagram with a model-time step `dt` runs in real time, one step every `dt`); `--step-rate <hz>` overrides it (`0` serves the control plane without stepping). The stream is lossless: A keeps what it sent until B acknowledges it, so B, started later, first receives everything A produced before it connected, and a dropped connection is re-established and resumed. A's `NetSink` blocks when its send log is full (B gone for long), and B's `NetSource` waits for data; either side faults after its configured limit (2 s by default). A faulted step stops stepping (`runtime.execution.stopped=error`) while the node keeps serving; `GET_STREAM_STATUS` shows the fault and `RECOVER_STREAM` (mTLS Studio only) clears it and resumes stepping.

Ctrl+C stops a node and prints `runtime.execution.steps`, `runtime.execution.achieved_rate_hz`, the transport counters (`runtime.transport.*`) and one `runtime.stream.<stream_id>` line per stream (role, type, state, fault, packets, sequence).

## 3) Open Studio and discover nodes

```bash
./build/s7studio/s7studio
```

In Studio:

1. Open the `Headless Nodes` dock.
2. Select the test CA, Studio certificate and Studio private key from `s7runtime/examples/certs`.
3. Add `wss://127.0.0.1:9002` and `wss://127.0.0.1:9003` as seeds, then click **Refresh**.
4. Check the verified UUID for each node. Double-click a node to inspect it.

## 5) Deploy one diagram across two nodes (mTLS)

Deployments need mTLS and the pinned Studio certificate. `tools/test_two_node_deployment.sh build .` runs the whole sequence: it starts two nodes with `s7_runtime_node` and `s7_runtime_node_b` (startup schemas with `websocket.server.tls` and a `control` block pinning `s7_studio`), deploys a diagram whose elements are placed on both, and redeploys a change. By hand:

```bash
TLS="--cert s7runtime/examples/certs/s7_studio.cert.pem --key s7runtime/examples/certs/s7_studio.key.pem --ca s7runtime/examples/certs/s7_root_ca.cert.pem"
./build/s7ctl/s7ctl check  my_diagram.s7diagram             # explicit boundary pairs and each node's part, offline
./build/s7ctl/s7ctl insert-boundaries wired.s7diagram --write my_diagram.s7diagram  # wires between nodes -> boundary pairs
./build/s7ctl/s7ctl deploy my_diagram.s7diagram $TLS --write my_diagram.deployed.s7diagram
./build/s7ctl/s7ctl streams wss://127.0.0.1:9002 $TLS     # GET_STREAM_STATUS
./build/s7ctl/s7ctl config  wss://127.0.0.1:9003 $TLS     # the deployed diagram and the node's part
./build/s7ctl/s7ctl info    wss://127.0.0.1:9003 $TLS     # NODE_INFO: clock synchronization, pacing (state.timing)
```

In the diagram every schema element has `"node": "<node_uuid>"`, and `runtime_nodes` gives each node's endpoint. Network boundaries are explicit: a `NetSink` on the producing node and a `NetSource` with the same `stream_id` on each consuming node; a wire between elements on different nodes is refused. `s7ctl insert-boundaries` (and Studio's Insert Network Boundary on a wire) places such a pair, typed from the element types `s7ctl` knows: the built-in ones, plugins found where `s7runtime` looks for them, and those given with `--plugin <file>`, `--plugin-dir <dir>` or `--library <file>`. A redeployment keeps a stream when its boundary elements keep their `stream_id`. In Studio: place elements with the Node field of the element properties (nodes from the Headless Nodes tool window, Alt+2), set the Studio certificate there, then use Run > Deploy to Nodes...; Run > Open Deployed Diagram... shows what a node runs.

## 6) Stop nodes

Press `Ctrl+C` in each runtime terminal.
