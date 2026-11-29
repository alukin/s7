#!/usr/bin/env python3
# SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""A TCP proxy that injects network faults on command (stream fault tests).

It forwards bytes unchanged, so TLS stays end to end between the nodes. Put
it on a data path (the consumer connects to the proxy, the proxy to the
producer's data listener) and send commands, one per line, on stdin:

  reset            reset (RST) every open connection; new ones are accepted
  refuse SECONDS   reset every open connection and reset every new one for
                   SECONDS: the peer is unreachable, as after a cable pull
                   followed by a reconnect attempt
  stall SECONDS    stop forwarding in both directions for SECONDS while the
                   connections stay open (a silent, half-open path); TCP
                   backpressure holds the data, nothing is lost
  quit             stop

Every event is written as one JSON line on stdout with the UTC time
(`t`, seconds since the epoch), starting with {"event": "ready"} once it
listens. It touches nothing but its own sockets.

  python3 tools/fault_proxy.py --listen 127.0.0.1:9300 --target 127.0.0.1:9203
"""
import argparse
import asyncio
import json
import socket
import struct
import sys
import time


def endpoint(text):
    host, _, port = text.rpartition(":")
    if not host or not port.isdigit() or not 0 < int(port) < 65536:
        raise argparse.ArgumentTypeError(f"expected HOST:PORT, got {text!r}")
    return host, int(port)


class Proxy:
    def __init__(self, target):
        self.target = target
        self.pairs = set()
        self.flowing = asyncio.Event()
        self.flowing.set()
        self.refuse_until = 0.0
        self.stats = {"accepted": 0, "refused": 0, "resets": 0, "bytes": 0}

    def emit(self, event, **fields):
        print(json.dumps({"t": time.time(), "event": event, **fields}), flush=True)

    async def pipe(self, reader, writer):
        try:
            while True:
                await self.flowing.wait()
                data = await reader.read(65536)
                if not data:
                    break
                await self.flowing.wait()
                self.stats["bytes"] += len(data)
                writer.write(data)
                await writer.drain()
        except (ConnectionError, OSError):
            pass
        finally:
            writer.close()

    @staticmethod
    def abort(writer):
        transport = writer.transport
        if transport is None or transport.is_closing():
            return
        sock = transport.get_extra_info("socket")
        if sock is not None:
            # Linger 0: the close is an RST and the data in flight is lost.
            sock.setsockopt(socket.SOL_SOCKET, socket.SO_LINGER, struct.pack("ii", 1, 0))
        transport.abort()

    async def handle(self, client_reader, client_writer):
        if time.monotonic() < self.refuse_until:
            self.stats["refused"] += 1
            self.abort(client_writer)
            return
        try:
            server_reader, server_writer = await asyncio.open_connection(*self.target)
        except OSError as error:
            self.emit("target_unreachable", error=str(error))
            self.abort(client_writer)
            return
        self.stats["accepted"] += 1
        self.emit("connection", open=len(self.pairs) + 1)
        pair = (client_writer, server_writer)
        self.pairs.add(pair)
        try:
            await asyncio.gather(self.pipe(client_reader, server_writer), self.pipe(server_reader, client_writer))
        finally:
            self.pairs.discard(pair)

    def reset_all(self):
        count = len(self.pairs)
        for pair in list(self.pairs):
            for writer in pair:
                self.abort(writer)
        self.stats["resets"] += count
        return count

    async def command(self, line):
        words = line.split()
        if not words:
            return True
        name, rest = words[0], words[1:]
        try:
            seconds = float(rest[0]) if rest else None
        except ValueError:
            seconds = -1.0
        if name == "quit":
            return False
        if name == "reset" and not rest:
            self.emit("reset", connections=self.reset_all())
        elif name == "refuse" and seconds is not None and 0 < seconds <= 3600:
            self.refuse_until = time.monotonic() + seconds
            self.emit("refuse_start", seconds=seconds, connections=self.reset_all())
            asyncio.get_running_loop().call_later(seconds, lambda: self.emit("refuse_end", **self.stats))
        elif name == "stall" and seconds is not None and 0 < seconds <= 3600:
            self.flowing.clear()
            self.emit("stall_start", seconds=seconds, connections=len(self.pairs))
            asyncio.get_running_loop().call_later(seconds, self.end_stall)
        else:
            self.emit("bad_command", line=line.strip())
        return True

    def end_stall(self):
        self.flowing.set()
        self.emit("stall_end", connections=len(self.pairs), **self.stats)


async def main(args):
    proxy = Proxy(args.target)
    server = await asyncio.start_server(proxy.handle, *args.listen, reuse_address=True)
    proxy.emit("ready", listen=f"{args.listen[0]}:{args.listen[1]}", target=f"{args.target[0]}:{args.target[1]}")
    loop = asyncio.get_running_loop()
    reader = asyncio.StreamReader()
    await loop.connect_read_pipe(lambda: asyncio.StreamReaderProtocol(reader), sys.stdin)
    async with server:
        while line := await reader.readline():
            if not await proxy.command(line.decode(errors="replace")):
                break
        proxy.reset_all()
    proxy.emit("stopped", **proxy.stats)
    return 0


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--listen", type=endpoint, required=True, help="HOST:PORT the consumer connects to")
    parser.add_argument("--target", type=endpoint, required=True, help="HOST:PORT of the producer's data listener")
    sys.exit(asyncio.run(main(parser.parse_args())))
