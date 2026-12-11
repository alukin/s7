# SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Single-owner asyncio binding to S7's OpenSSL HTTP/3 transport."""
import asyncio
import ctypes as c
from ctypes.util import find_library
from functools import cache
import os

_PTR = c.c_void_p
_STR = c.c_char_p
_PORT = c.c_ushort


@cache
def library():
    name = os.getenv("S7_QUIC_LIBRARY") or find_library("s7quic")
    if not name:
        raise OSError("Install libs7quic or set S7_QUIC_LIBRARY to its path")
    lib = c.CDLL(name)
    signatures = {
        "listen": (_PTR, [_STR, _PORT, _STR, _STR, _STR, c.c_int, c.c_int, c.c_int]),
        "dial": (_PTR, [_STR, _PORT, _STR, _STR, _STR, _STR]),
        "accept": (_PTR, [_PTR]), "port": (_PORT, [_PTR]), "stop": (None, [_PTR]),
        "step": (c.c_int, [_PTR]), "path": (_STR, [_PTR]), "error": (_STR, []),
        "read": (c.c_size_t, [_PTR, c.POINTER(_PTR)]), "peer": (c.c_size_t, [_PTR, c.POINTER(_PTR)]),
        "write": (c.c_int, [_PTR, _STR, c.c_size_t]), "drained": (c.c_int, [_PTR]), "close": (None, [_PTR]),
    }
    for suffix, (result, args) in signatures.items():
        method = getattr(lib, "s7q_" + suffix)
        method.argtypes, method.restype = args, result
    return lib


def _failure(lib):
    return ConnectionError(lib.s7q_error().decode() or "QUIC connection closed")


def _bytes(fn, handle):
    pointer = _PTR()
    size = fn(handle, c.byref(pointer))
    return c.string_at(pointer, size)


class Stream:
    def __init__(self, handle):
        self.lib = library()
        self.handle = handle
        self.ready = asyncio.get_running_loop().create_future()
        self.reader = asyncio.StreamReader()
        self.readable = asyncio.Event()
        self.readable.set()
        self.reader.set_transport(self)
        self.pending = b""
        self.der = b""
        self.path = ""
        self.task = asyncio.create_task(self._run())

    async def _run(self):
        deadline = asyncio.get_running_loop().time() + 10
        try:
            while self.handle:
                await self.readable.wait()
                if not self.handle:
                    break
                state = self.lib.s7q_step(self.handle)
                if state < 0:
                    raise _failure(self.lib)
                if state:
                    if not self.ready.done():
                        self.path = self.lib.s7q_path(self.handle).decode()
                        self.der = _bytes(self.lib.s7q_peer, self.handle)
                        self.ready.set_result(None)
                    data = _bytes(self.lib.s7q_read, self.handle)
                    if data:
                        self.reader.feed_data(data)
                    if state == 2:
                        break
                elif asyncio.get_running_loop().time() >= deadline:
                    raise TimeoutError("QUIC handshake timed out")
                await asyncio.sleep(.001)
        except (OSError, ValueError) as error:
            if not self.ready.done():
                self.ready.set_exception(error)
            else:
                self.reader.set_exception(error)
        finally:
            self.close()

    def pause_reading(self):
        self.readable.clear()

    def resume_reading(self):
        self.readable.set()

    def getpeercert(self, *, binary_form):
        assert binary_form
        return self.der

    def get_extra_info(self, name):
        return self if name == "ssl_object" else None

    def write(self, data):
        self.pending += data

    async def drain(self):
        data, self.pending = self.pending, b""
        while self.handle:
            written = self.lib.s7q_write(self.handle, data, len(data))
            if written < 0:
                raise _failure(self.lib)
            if written:
                while self.handle and not self.lib.s7q_drained(self.handle):
                    await asyncio.sleep(.001)
                return
            await asyncio.sleep(.001)
        raise ConnectionError("QUIC stream closed")

    def close(self):
        if self.handle:
            self.lib.s7q_close(self.handle)
            self.handle = None
            self.readable.set()
            self.reader.feed_eof()
            if not self.ready.done():
                self.ready.cancel()

    async def readexactly(self, count):
        return await self.reader.readexactly(count)


async def dial(host, port, path, credentials):
    if credentials is None:
        raise ConnectionError("QUIC requires trusted server roots")
    lib = library()

    def resolve():
        handle = lib.s7q_dial(host.encode(), port, path.encode(), *credentials.files())
        if not handle:
            raise _failure(lib)
        return handle

    stream = Stream(await asyncio.to_thread(resolve))
    try:
        await stream.ready
    except BaseException:
        stream.close()
        raise
    return stream


class Listener:
    def __init__(self, host, port, credentials, paths, callback):
        if credentials is None:
            raise ValueError("QUIC listener requires TLS credentials")
        self.lib = library()
        self.handle = self.lib.s7q_listen(host.encode(), port, *credentials.files(), "/control" in paths,
                                          "/data" in paths, credentials.required)
        if not self.handle:
            raise _failure(self.lib)
        self.port = self.lib.s7q_port(self.handle)
        self.streams = set()
        self.handlers = set()
        self.task = asyncio.create_task(self._accept(callback))

    async def _accept(self, callback):
        async def serve(stream):
            try:
                await stream.ready
                await callback(stream)
            except (OSError, asyncio.IncompleteReadError):
                pass
            finally:
                self.streams.discard(stream)
                stream.close()

        while self.handle:
            handle = self.lib.s7q_accept(self.handle)
            if handle:
                if len(self.streams) >= 128:
                    self.lib.s7q_close(handle)
                    continue
                stream = Stream(handle)
                self.streams.add(stream)
                task = asyncio.create_task(serve(stream))
                self.handlers.add(task)
                task.add_done_callback(self.handlers.discard)
            else:
                await asyncio.sleep(.001)

    def close(self):
        if self.handle:
            for stream in self.streams:
                stream.close()
            self.lib.s7q_stop(self.handle)
            self.handle = None
