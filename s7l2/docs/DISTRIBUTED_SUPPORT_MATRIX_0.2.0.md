# Distributed support matrix for 0.2.0 (G3/D0)

**Status: frozen for 0.2.0 by the maintainer on 2026-12-01** (drafted
2026-11-29; release candidate `v0.2.0-rc1`). It fixes what 0.2.0 claims for
distributed operation across implementations, and names the test behind
every claim. Changing a claim needs the maintainer's approval. A claim not listed here, or listed as not supported,
is not part of 0.2.0.

**Implementations:**
- **C++ `s7runtime`** (`s7l2/`) is the reference for execution semantics.
- **Python `s7py`** (`s7py/`) is a headless node with the core elements, F64
  signals only. The maintainer decided on 2026-11-29 that it should pass the
  0.2.0 gates without full C++ parity.
- **Java `s7java`** (`s7java/`) is a data-plane research implementation with
  no control plane. It is outside the 0.2.0 claims; the transport lab
  (`s7py/tools/transport_lab`) can still run it by hand.

## 1. Topology and profiles

| Supported in 0.2.0 | Tested as |
| --- | --- |
| Forward chain across 2 nodes | `s7_two_node_*`, G2 (`s7_g2_*`), transport lab |
| Fan-out: one stream, two consumer nodes | `s7_mixed_fanout_*` (3 nodes) |
| A feedback loop across 2 nodes, through explicit causal memory (static causal schedule, ADR-027) | `s7_two_node_*` section 4 |
| Up to 3 nodes; one rate domain per distributed diagram | as above; planner limit in [the schedule contract](DISTRIBUTED_CAUSAL_SCHEDULE.md) |
| Hosts: localhost; the development host plus a VM for C++ (maintainer, 2026-11-29: no physical second host required): the Fedora 45 VM from the release candidate on (maintainer, 2026-12-01); runs up to 2026-11-30 used the Oracle Linux 10 VM | [G2 audio chain](G2_AUDIO_CHAIN.md) |

| Data profile | C++ ↔ C++ | C++ ↔ s7py | s7py ↔ s7py |
| --- | --- | --- | --- |
| Shared listener, mTLS | supported | supported | supported |
| Separate data listener, mTLS | supported | supported | supported |
| Separate data listener, `trusted_plaintext` | supported | supported | supported |

Each cell is the full two-node scenario in both directions, run by
`tools/test_two_node_deployment.sh <profile> <kinds>` (ctest
`s7_two_node_split_<profile>` for C++ only, `s7_two_node_<profile>_<cpp-py|py-cpp|py-py>`
with s7py nodes):
- identity and policy refusals;
- deployment with `s7ctl`, and the independent split-listener peer
  (`tools/check_split_listeners.py`) against both nodes;
- a shared UTC grid;
- a redeployment that keeps the stream;
- a producer restart with `SEQUENCE_GAP` and `RECOVER_STREAM`;
- an invalid loop refused;
- a cross-node feedback loop, with its values checked on the C++ nodes.

## 2. Features by implementation

| Feature | C++ | s7py | Evidence for s7py |
| --- | --- | --- | --- |
| Control protocol v1, mTLS authorization, pinned Studio key | yes | yes | `ConformanceTest` (control fixtures), two-node runs |
| Static causal schedule v1 (`causal_schedule_versions: [1]`) | yes | yes | `tests/test_schedule.py` on plans from the C++ planner; refused without it |
| Rate model: elements follow the run's rate (`adopt_rate`) | yes | yes | `tests/test_conformance.py`: 11 graphs, bitwise against `s7runtime` |
| Stream wire format, all section 8 types (codec) | yes | yes | wire fixtures (`test_wire.py`) |
| Graph signals | all types | F64 only | the two-node runs use F64 with s7py |
| Lossless delivery across reconnects (ACK, RESUME, replay) | yes | yes | transport lab with drops every 2 s; `s7_g2_failure_disconnect` (C++) |
| Producer restart: sequence reservation, visible gap | yes | yes | two-node section 3 |
| `RECOVER_STREAM`; resume at the next grid slot | yes | yes (fixed 2026-11-29) | two-node section 3, `s7_mixed_*` |
| Backpressure: a slow consumer blocks the producer without loss | yes | yes | `s7_mixed_backpressure_*` |
| A retried step after a fault: one value per committed step, neither sent twice nor skipped (ADR-029, amended 2026-11-30) | yes | yes | C++ `s7net_smoke` (packet and array boundaries), `s7core_smoke`; s7py `RetriedStepTest` |
| `SEND_LOG_OVERFLOW` reported after `max_block_ms`; recovery resumes from the consumer's position | yes | yes | `s7_mixed_overflow_*`, section 4 |
| Separate data listener, `trusted_plaintext` | yes | yes | `tests/test_split.py`, two-node runs |
| Nested schemas, plugins, schema libraries | yes | no: refused | — |
| Element set | full | core: `Constant`, `Gain`, `Adder`, `Multiply`, `Delay`, `PreviousValue`, `Accumulator`, integrators, sources, math and control elements (`s7py/README.md`) | refusal of unknown types |
| Frame transport service | yes | opt-in service, not advertised | `test_frames.py` |
| Windows | Wine cross-build only (native in 0.2.1) | not tested | — |

## 3. Expected refusals (negative matrix)

What the operator does after each failure: [operator recovery](OPERATOR_RECOVERY.md).

| Case | Expected | Covered by |
| --- | --- | --- |
| Endpoints swapped (certificate names the other node) | nothing prepared; identity mismatch reported | two-node section 0 |
| A changing request from anyone but the pinned Studio: no TLS, no client certificate, a runtime node's certificate (no Studio key purpose), a Studio certificate other than the pinned one, or a node with no Studio configured | `UNAUTHORIZED` (`CERTIFICATE_REQUIRED` without a client certificate); the node logs the refusal with the peer's certificate fingerprint | C++ `s7runtime_deployment_smoke`; s7py `AuthorizationTest`, control fixtures (`ConformanceTest`) |
| Stream recovery or a configuration transfer from a peer that is not the Studio | `UNAUTHORIZED` | C++ `s7runtime_deployment_smoke` |
| A missing value: no data within `max_wait_ms` | the stream faults (`UNDERRUN`) and the step fails; no value is invented | C++ `s7net_smoke`, `s7runtime_deployment_smoke`; s7py `test_transport.py` |
| Diagram declares a data policy the node's listener does not have | PREPARE refused ("must match its separate data listener policy" / "not enabled trusted_plaintext") | two-node, `test_split.py` |
| Plaintext endpoint without the `trusted_plaintext` policy | refused; no fallback from encrypted to plaintext | `test_split.py` |
| JSON control on `/data`, `/data` on the control listener, plaintext to the control listener | refused | `check_split_listeners.py` on both nodes |
| A plaintext peer claiming another node | identity mismatch, connection closed | s7py `test_transport.py`, C++ `beast_stream_smoke` |
| A loop without causal memory | refused by `s7ctl check` and `deploy` before PREPARE | two-node section 4 |
| A network graph without its causal schedule | PREPARE refused | `test_split.py`, C++ runtime |
| A node without schedule v1 | refused by the deployment client | checked by removing s7py's capability (commit beaccf2) |
| Unknown element parameter (e.g. a former `dt`) | refused, naming the parameter | `test_node.py`, C++ validation |

## 4. Recovery after an overflow caused by a faulted consumer

**Found and fixed on 2026-11-29**, with `tools/test_mixed_streams.py overflow`
(the maintainer approved the protocol amendment that day).

- **What happened:**
  1. A consumer was frozen until the producer's send log filled and the
     producer faulted with `SEND_LOG_OVERFLOW`.
  2. The consumer could also fault (`UNDERRUN`) when it resumed. Its graph's
     deadline passed while it was frozen.
  3. The faulted consumer dropped packets without acknowledging them, so its
     position kept the producer's log full.
  4. After `RECOVER_STREAM`, it waited for a "next packet" that the producer
     had already sent and could never send again, so the producer faulted
     again.
- **Before the fix:** 3 of 7 runs failed with an s7py producer.
- **Fix, in both implementations:** a recovered consumer RESUMEs from its
  position (wire protocol section 12.1 items 2 and 3), so the producer
  resends what it still holds.
- **Tests:** `s7transport_beast_stream_smoke` (`test_recovered_consumer_resumes`)
  and s7py's `test_recovered_consumer_resumes_from_its_position`. Both fail
  without the fix.
- **After the fix:** 24 of 24 overflow runs pass across producer and
  consumer kinds, including runs where every end faulted (no loss at all
  then). The G2 `outage` scenario became lossless.
- **Not updated:** s7java, outside the 0.2.0 claims.

## 5. Continuous integration

- The headless CI job installs `python3-cryptography`
  (`tools/install_deps_fedora.sh`).
- ctest registers:
  - s7py's unit and conformance tests (`s7py_unit_tests`);
  - the fixture checks against this build (`s7py_schedule_fixtures_current`,
    `s7py_element_fixtures_current`);
  - 9 two-node and 8 three-node mixed-implementation scenarios.
- Without the package, the scenarios with s7py nodes are not registered, and
  CMake says so.
- The tests that bind ports use separate port ranges and retry a node that
  loses its port to another process:
  - `test_two_node_deployment.sh`: 20000–24799;
  - G2: 25000–29999;
  - mixed streams: 30000–31999.

## 6. Envelopes

Performance figures are measurements, not guarantees:
- **G2:** 48 kHz with 100 ms packets; CPU, RSS, lag and latency in
  [G2 audio chain](G2_AUDIO_CHAIN.md).
- **Transport lab:** 1 kHz with drops every 2 s.
- **s7py:** it steps in Python, so its sustainable rate is far below C++'s.
  The mixed tests run at 50–100 Hz. Diagrams for s7py nodes should stay
  within that range until measured otherwise.

## 7. Explicit network boundaries (resolved 2026-11-29)

Reported on 2026-11-29 as a discrepancy: deployment generated the network
boundaries itself, against `S7_Architecture_Overview.md` ("Network
communication is never inserted implicitly by deployment tools"). Audit:
[EXPLICIT_NETWORK_BOUNDARIES_AUDIT.md](EXPLICIT_NETWORK_BOUNDARIES_AUDIT.md).

**Resolved the same day (maintainer decisions):**
- Deployment pairs explicitly placed boundaries (packet, frame and array) by
  `stream_id`, connects and schedules them, and sets their node bindings.
- Generated stream ends are removed: a wire between nodes, or a `streams`
  list from an earlier version, is refused before anything is prepared
  (C++ `check_network_boundaries` / `extract_node_schema`, s7py and s7java
  node parts).
- `NetArraySink` / `NetArraySource` carry array-valued wires (C++ nodes
  only).
- Placing a boundary is an explicit user action: Studio's Insert Network
  Boundary on a wire, `s7ctl insert-boundaries`, and
  `tools/update_diagrams.py --s7ctl` for saved files.
- Studio's Run uses its embedded node (ADR-030): a diagram placed on nodes runs its part placed on "this Studio"; a `NetSink` there discards, a `NetSource` there receives from its deployed producer (`s7runtime_embedded_node_smoke`).
- Migrated: the G2 example and its tools, `test_two_node_deployment.sh`,
  `test_mixed_streams.py`, the s7py schedule fixtures and transport lab, and
  the C++, Studio and Java tests.
- Tests: `s7_explicit_*` (scalar pairs across C++/s7py, array pairs, a
  vector loop across nodes, refusals) and the rows above, which now deploy
  explicit pairs.

