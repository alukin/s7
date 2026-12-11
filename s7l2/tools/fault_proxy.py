#!/usr/bin/env python3
# SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Forward QUIC UDP datagrams and inject data-path loss. TLS stays end to end.

Commands on stdin: reset drops the next datagram, refuse SECONDS and stall
SECONDS blackhole datagrams for that interval, and quit terminates the relay.
Events and byte counts are written to stdout as JSON lines.
"""
import argparse
import asyncio
import json
import socket
import sys
import time


def endpoint(text):
    host, _, port = text.rpartition(":")
    if not host or not port.isdigit() or not 0 < int(port) < 65536:
        raise argparse.ArgumentTypeError(f"expected HOST:PORT, got {text!r}")
    return host, int(port)


class Proxy(asyncio.DatagramProtocol):
    """One upstream socket per client address keeps simultaneous QUIC paths distinct."""
    def __init__(self, target):
        self.target = target
        self.pairs = {}
        self.flowing = asyncio.Event()
        self.flowing.set()
        self.refuse_until = 0.0
        self.drop_next = False
        self.stats = {"accepted": 0, "refused": 0, "resets": 0, "bytes": 0}

    def emit(self, event, **fields):
        print(json.dumps({"t": time.time(), "event": event, **fields}), flush=True)

    def connection_made(self, transport):
        self.transport = transport

    def allowed(self):
        if self.drop_next or not self.flowing.is_set() or time.monotonic() < self.refuse_until:
            self.drop_next = False
            self.stats["refused"] += 1
            return False
        return True

    def datagram_received(self, data, addr):
        if not self.allowed():
            return
        pair = self.pairs.get(addr)
        if pair is None:
            upstream = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
            upstream.setblocking(False)
            upstream.connect(self.target)
            task = asyncio.create_task(self.reply(upstream, addr))
            pair = self.pairs[addr] = (upstream, task)
            self.stats["accepted"] += 1
            self.emit("connection", open=len(self.pairs))
        try:
            pair[0].send(data)
            self.stats["bytes"] += len(data)
        except (ConnectionRefusedError, BlockingIOError):
            pass

    async def reply(self, upstream, addr):
        loop = asyncio.get_running_loop()
        while True:
            try:
                data = await loop.sock_recv(upstream, 65536)
            except ConnectionRefusedError:
                continue
            if self.allowed():
                self.transport.sendto(data, addr)
                self.stats["bytes"] += len(data)

    def reset_all(self):
        self.drop_next = True
        self.stats["resets"] += len(self.pairs)
        return len(self.pairs)

    def close(self):
        for sock, task in self.pairs.values():
            task.cancel()
            sock.close()
        self.transport.close()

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
    await asyncio.get_running_loop().create_datagram_endpoint(lambda: proxy, local_addr=args.listen)
    proxy.emit("ready", listen=f"{args.listen[0]}:{args.listen[1]}", target=f"{args.target[0]}:{args.target[1]}")
    loop = asyncio.get_running_loop()
    reader = asyncio.StreamReader()
    await loop.connect_read_pipe(lambda: asyncio.StreamReaderProtocol(reader), sys.stdin)
    try:
        while line := await reader.readline():
            if not await proxy.command(line.decode(errors="replace")):
                break
    finally:
        proxy.close()
    proxy.emit("stopped", **proxy.stats)
    return 0


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--listen", type=endpoint, required=True, help="HOST:PORT the consumer connects to")
    parser.add_argument("--target", type=endpoint, required=True, help="HOST:PORT of the producer's data listener")
    sys.exit(asyncio.run(main(parser.parse_args())))
