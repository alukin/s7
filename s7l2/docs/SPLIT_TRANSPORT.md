# Separate control and data listeners

Nodes can expose control and data on separate UDP ports. Both use WebSockets over HTTP/3 and QUIC. Network data requires mutual TLS.

## Node configuration

The existing shared listener remains available. To use separate listeners,
add `websocket.data_server` to the runtime node's schema:

```json
{
  "websocket": {
    "server": {
      "enabled": true,
      "port": 9002,
      "bind_address": "127.0.0.1",
      "tls": {
        "enabled": true,
        "cert_file": "s7runtime/examples/certs/s7_runtime_node.cert.pem",
        "key_file": "s7runtime/examples/certs/s7_runtime_node.key.pem",
        "ca_file": "s7runtime/examples/certs/s7_root_ca.cert.pem",
        "require_client_cert": true
      }
    },
    "data_server": {
      "enabled": true,
      "port": 9003,
      "bind_address": "127.0.0.1",
      "security": "mtls"
    }
  }
}
```

Configure the control-node key purpose and pinned Studio fingerprint alongside the listener settings. The verified node advertises its `data_listen_url` in `NODE_INFO.network`. Set the diagram's `data_endpoint` to this `wss://` URL and its `data_security` to `mtls`. Omit both fields to use a shared listener. Existing `trusted_plaintext` configurations are rejected.

Studio learns separate endpoints only by directly contacting a node whose
certificate verifies its claimed UUID, and includes those endpoints when
deploying. `s7ctl deploy` uses the endpoints in the diagram. Changing transport
routes alone preserves stream IDs and sequence state.

Split-mode data peers are configured by the committed diagram. In this mode,
`websocket.client.url` establishes control only; it does not infer or open a
data connection to the control listener.

A `wss://` `websocket.client.url` also needs `websocket.client.node_uuid`, the
node the client connects to: the server's certificate must name it
(`spiffe://s7/node/<uuid>`). The S7 CA alone would accept any node's
certificate (SECURITY_TODO S1, 2026-11-30).

## Other implementations and observation

A control client connects only to `/control`; it does not need to open a data
socket. In C++, use `configure_client(url, tls, false)` or `BeastControlRequester`.
Other implementations can implement control before adding a data plane.
The Python node implements both listeners. The Java data node exposes the data listener. These clients use the same OpenSSL and nghttp3 transport library. Studio observes its embedded runtime in memory.

## Verification

Run the shared and split deployment scenarios from the C++ checkout.

```sh
ctest --test-dir build --no-tests=error --output-on-failure -R '^s7_two_node_'
```

The trusted-plaintext cases check that nodes reject the old policy.
