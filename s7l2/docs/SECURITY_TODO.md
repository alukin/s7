# S7 Security TODO

Security findings from the 2026-11-25 review of `s7l2`, deferred for later
work. Each item was traced through the code, but none has a reproducing test
yet. Line numbers refer to commit `dfbecd9`. Fix items in order of priority.
Each fix needs a negative test that fails before the change.

**Status on 2026-11-30.** Rechecked against the code; every item is fixed
except SNI, which is deferred (S1):

| Item | Status | Test |
| --- | --- | --- |
| S1 system CAs trusted | Fixed in 951de93: every TLS client trusts only the configured S7 CA | `s7transport_beast_stream_smoke` |
| S1 runtime client without node identity | Fixed 2026-11-30: a `wss://` `websocket.client.url` needs `websocket.client.node_uuid`, and the server's certificate must name that node | `s7runtime_control_smoke`; wrong-node refusal: `s7transport_beast_stream_smoke` |
| S1 hostname verification, SNI | Hostname verification is replaced by node identity: S7 certificates name nodes (`spiffe://s7/node/<uuid>`), not hosts, and every client that knows its peer checks that identity (deployment, Studio, data peers, the runtime client). SNI is not set; S7 has no virtual hosting. Planned for [0.3.0](RELEASE_0.3.0.md#security-work-after-020-maintainer-2026-11-30); needed only behind TLS-terminating proxies | — |
| S2 `PEER_ANNOUNCE` | Fixed 2026-11-30: an announce never changes a configured seed's identity, and `peers.json` is written only when a peer is new or its identity changed | `s7runtime_control_smoke` |
| S3 non-atomic node state | `peers.json` atomic since 951de93; `node_uuid.txt` atomic and an empty file refused 2026-11-30 | `s7runtime_control_smoke` |
| S4 short writes, silent persistence failure | Fixed 2026-11-30: the atomic write continues after partial writes; a commit whose record cannot be written reports it in the deployment history | `s7runtime_deployment_smoke` (the failure report) |
| S5 unbounded consumer buffer | Fixed in 951de93: a packet beyond the producer's send log window faults the consumer (`MALFORMED_PACKET`) | `s7transport_stream_protocol_smoke` |
| S6 compressed libraries | Fixed 2026-11-30: libraries are limited to 64 MiB, after decompression for `.gz` | `s7core_schema_elements_smoke` |

The findings below are kept as they were reported.

## High

### S1. Outbound TLS client does not authenticate the server

- `s7transport/src/transport.cpp:1935` — `make_client_tls` calls
  `set_default_verify_paths()` before `load_verify_file(ca_file)`, so every
  system CA is trusted alongside the S7 CA.
- No hostname verification (`SSL_set1_host` / rfc2818) and no SNI anywhere
  in `s7transport`, `s7net`, `s7runtime`, `s7ctl`, Studio.
- `s7runtime/src/runtime_service.cpp:1471` — the runtime's configured
  `client.url` connection passes no expected node UUID, so the identity check
  at `transport.cpp:1726` is skipped entirely.
- **Scenario:** an on-path attacker holding any publicly trusted certificate,
  even one for its own domain, is accepted as the runtime's `wss://` peer.
  For deployment clients (`s7net/src/deployment_client.cpp:221`, identity
  checked), any system-trusted CA, such as a corporate inspection CA, can issue a
  certificate with `spiffe://s7/node/<uuid>`.
- **Fix:** trust only `ca_file`; require an expected node identity or hostname
  verification for the runtime client; set SNI.
- **Test:** a server certificate from a different CA that is in the default
  trust store must be refused; a correct-CA certificate with the wrong node
  UUID must be refused on every client path.

## Medium

### S2. Unauthenticated `PEER_ANNOUNCE` overwrites configured seed peers

- `s7runtime/src/control_plane.cpp:1005–1015` — any client can replace a seed
  entry's `node_uuid`, `node_name` and certificate fingerprint; every announce
  rewrites `peers.json` (disk write per unauthenticated request).
- Impact is limited: Studio treats peer reports as unverified
  (`s7studio/src/node_discovery.cpp:270`) and re-contacts nodes directly.
- **Fix:** never let an announce change a `configured_seed` identity; coalesce
  or rate-limit persistence; consider requiring a verified peer certificate.

### S3. Non-atomic writes of node state

- `s7runtime/src/runtime_service.cpp:515` (`node_uuid.txt`) and
  `s7runtime/src/control_plane.cpp:1673` (`peers.json`) use a truncating
  `ofstream`, although `platform::write_file_atomically` exists.
- A crash that leaves `node_uuid.txt` empty makes `load_or_create_node_uuid`
  (`runtime_service.cpp:536`) silently mint a new identity for a node without
  a certificate.
- **Fix:** use `write_file_atomically`; treat an existing empty file as an error.

## Low (hardening)

### S4. Atomic write treats a short `write()` as failure

- `s7core/src/platform.cpp:146` — no retry loop for partial writes. The failure
  is only logged at commit (`control_plane.cpp:1429`), so "the active
  deployment survives restarts" does not hold in that case.
- **Fix:** loop until all bytes are written; report persistence failure in the
  commit result or deployment history.

### S5. Remote stream consumer buffer is unbounded

- `s7transport/src/stream_protocol.cpp:414–420` — `on_packet` appends without
  checking a bound and relies on the producer honoring the acknowledgement
  window. Requires an authenticated (or `trusted_plaintext`) producer.
- **Fix:** fault with a resource-limit code when buffered elements exceed the
  configured window.

### S6. Compressed schema libraries have no decompressed-size limit

- `s7core/src/schema_library.cpp:54–80` — a `.gz` library is inflated without
  a cap, so a hostile downloaded library can exhaust memory.
- **Fix:** cap the decompressed size (configurable) and fail with a clear error.
