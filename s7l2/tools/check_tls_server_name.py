# SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Observe the SNI received from the actual control client on loopback."""
import asyncio
import ctypes
from pathlib import Path
import socket
import subprocess
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "s7py"))
from s7node.quic import Listener
from s7node.tls import server_context


async def observe(command, certs, host, address):
    context = server_context(str(certs / "s7_runtime_node.cert.pem"), str(certs / "s7_runtime_node.key.pem"),
                             str(certs / "s7_root_ca.cert.pem"))
    context.required = True
    result = asyncio.get_running_loop().create_future()

    async def connected(stream):
        sni = stream.lib.s7q_server_name
        sni.argtypes, sni.restype = [ctypes.c_void_p], ctypes.c_char_p
        name = sni(stream.handle)
        result.set_result(name.decode() if name else None)

    listener = Listener(address, 0, context, ("/control",), connected)
    try:
        process = subprocess.Popen(command(f"wss://{host}:{listener.port}"),
                                   stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        try:
            return await asyncio.wait_for(result, 5)
        finally:
            process.terminate()
            process.wait(timeout=3)
    finally:
        listener.close()


def check(command, certs, host, address, family, expected):
    name = asyncio.run(observe(command, certs, host, address))
    assert name == expected, (host, name, expected)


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
            with socket.socket(socket.AF_INET6, socket.SOCK_DGRAM) as probe:
                probe.bind(("::1", 0))
        except OSError:
            pass
        else:
            check(command, certs, "[::1]", "::1", socket.AF_INET6, None)
