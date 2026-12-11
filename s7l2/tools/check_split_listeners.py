#!/usr/bin/env python3
# SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
# SPDX-License-Identifier: GPL-3.0-or-later

"""Independent Python WebSocket peer checking split-listener isolation (s7runtime or s7py node)."""


import asyncio
import json
import sys
from pathlib import Path
from urllib.parse import urlparse

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "s7py"))
from s7node.tls import certificate_node_uuid, client_context, control_peer
from s7node.websocket import connect


async def main():
    control_url, cert_dir, node_uuid = sys.argv[1:]
    certs = Path(cert_dir)
    credentials = client_context(str(certs / "s7_root_ca.cert.pem"), str(certs / "s7_studio.cert.pem"),
                                 str(certs / "s7_studio.key.pem"))

    async def open_path(url, path, identity=credentials):
        target = urlparse(url)
        ws = await connect(target.hostname, target.port, path, ssl=identity)
        peer = control_peer(ws.ssl_object)
        assert certificate_node_uuid(peer.certificate) == node_uuid
        return ws

    control = await open_path(control_url, "/control")
    await control.send(json.dumps({"type": "GET_NODE_INFO", "request_id": "split", "protocol_version": 1}))
    info = json.loads(await control.recv())
    await control.close()
    assert info["type"] == "NODE_INFO"
    network = info["network"]
    data_url = network["data_listen_url"]
    assert network["separate_data_listener"] and data_url != control_url
    assert network["data_security"] == "mtls" and urlparse(data_url).scheme == "wss"
    data = await open_path(data_url, "/data")
    await data.close()
    for url, path, identity in ((data_url, "/control", credentials), (control_url, "/data", credentials),
                                (data_url, "/data", client_context(str(certs / "s7_root_ca.cert.pem")))):
        try:
            ws = await open_path(url, path, identity)
        except (OSError, EOFError):
            continue
        await ws.close()
        raise AssertionError(f"unexpected QUIC admission on {url}{path}")


if __name__ == "__main__":
    asyncio.run(main())
