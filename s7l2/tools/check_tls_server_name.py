# SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Observe the SNI received from the actual control client on loopback."""
from pathlib import Path
import socket
import ssl
import subprocess
import sys


def check(command, certs, host, address, family, expected):
    context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    context.set_alpn_protocols(["h2"])
    context.load_cert_chain(certs / "s7_runtime_node.cert.pem", certs / "s7_runtime_node.key.pem")
    context.verify_mode = ssl.CERT_REQUIRED
    context.load_verify_locations(certs / "s7_root_ca.cert.pem")
    names = []
    context.set_servername_callback(lambda stream, name, ctx: names.append(name))
    with socket.socket(family, socket.SOCK_STREAM) as listener:
        listener.settimeout(5)
        listener.bind((address, 0))
        listener.listen()
        url = f"wss://{host}:{listener.getsockname()[1]}"
        args = command(url)
        with subprocess.Popen(args, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL) as process:
            try:
                raw, _ = listener.accept()
                with raw:
                    raw.settimeout(5)
                    with context.wrap_socket(raw, server_side=True) as peer:
                        assert peer.getpeercert() and peer.selected_alpn_protocol() == "h2"
            finally:
                # This TLS-only listener has no WebSocket service.
                process.terminate()
    assert names == [expected], (host, names, expected)


if __name__ == "__main__":
    client, certs = sys.argv[1], Path(sys.argv[2])
    def command(url):
        if sys.argv[3:] == ["--studio"]:
            return [client, "--probe-tls", url]
        return [client, "info", url, "--ca", certs / "s7_root_ca.cert.pem",
                "--cert", certs / "s7_studio.cert.pem", "--key", certs / "s7_studio.key.pem"]

    check(command, certs, "localhost.", "127.0.0.1", socket.AF_INET, "localhost")
    check(command, certs, "localhost", "127.0.0.1", socket.AF_INET, "localhost")
    check(command, certs, "127.0.0.1", "127.0.0.1", socket.AF_INET, None)
    if socket.has_ipv6:
        try:
            with socket.socket(socket.AF_INET6, socket.SOCK_STREAM) as probe:
                probe.bind(("::1", 0))
        except OSError:
            pass
        else:
            check(command, certs, "[::1]", "::1", socket.AF_INET6, None)
