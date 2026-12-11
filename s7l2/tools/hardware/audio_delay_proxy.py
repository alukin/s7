# SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
# SPDX-License-Identifier: LGPL-3.0-or-later
"""Loopback-only TCP relay for H0 qualification. Hold peer-to-host traffic once."""

import argparse
import asyncio
import json
import time


async def main(args):
    release = None

    async def connect(peer_reader, peer_writer):
        nonlocal release
        host_reader, host_writer = await asyncio.open_connection("127.0.0.1", args.host_port)
        if release is None:
            release = time.monotonic() + args.after + args.hold_ms / 1000

        async def relay(reader, writer, towards_host):
            try:
                while data := await reader.read(65536):
                    now = time.monotonic()
                    if towards_host and release - args.hold_ms / 1000 <= now < release:
                        print(json.dumps({"hold_started_ns": time.monotonic_ns(),
                                          "release_ns": round(release * 1e9)}), flush=True)
                        await asyncio.sleep(release - now)
                        print(json.dumps({"held_ms": (time.monotonic() - now) * 1000}), flush=True)
                    writer.write(data)
                    await writer.drain()
            except (OSError, asyncio.IncompleteReadError):
                pass
            finally:
                writer.close()

        await asyncio.gather(relay(peer_reader, host_writer, True),
                             relay(host_reader, peer_writer, False))

    server = await asyncio.start_server(connect, "127.0.0.1", 0)
    print(server.sockets[0].getsockname()[1], flush=True)
    async with server:
        await server.serve_forever()


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("host_port", type=int)
    parser.add_argument("--after", type=float, default=4, help="seconds after first connection")
    parser.add_argument("--hold-ms", type=float, required=True)
    asyncio.run(main(parser.parse_args()))
