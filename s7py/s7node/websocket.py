# SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
# SPDX-License-Identifier: GPL-3.0-or-later

"""RFC 6455 WebSocket over an HTTP/2 Extended CONNECT stream (server and client).

Enough for the S7 control protocol: text and binary messages, fragmentation,
ping/pong and the closing handshake. No extensions (no permessage-deflate).
"""
import asyncio
import os
import struct

from .http2 import Tunnel
_MAX_HEADER_BYTES = 16 * 1024

OP_CONTINUATION, OP_TEXT, OP_BINARY, OP_CLOSE, OP_PING, OP_PONG = 0x0, 0x1, 0x2, 0x8, 0x9, 0xA


class WebSocketError(Exception):
    pass


def _apply_mask(payload: bytes, mask: bytes) -> bytes:
    size = len(payload)
    key = (mask * (size // 4 + 1))[:size]
    return (int.from_bytes(payload, "little") ^ int.from_bytes(key, "little")).to_bytes(size, "little")


class WebSocket:
    def __init__(self, reader, writer, *, is_client: bool, max_message_bytes: int, path: str = "/",
                 headers: dict[str, str] | None = None):
        self.headers = headers or {}  # the peer's handshake headers, lower-case names
        self.reader = reader
        self.writer = writer
        self.is_client = is_client
        self.max_message_bytes = max_message_bytes
        self.path = path
        self.closed = False
        self._send_lock = asyncio.Lock()

    @property
    def ssl_object(self):
        return self.writer.get_extra_info("ssl_object")

    async def _send_frame(self, opcode: int, payload: bytes) -> None:
        header = bytearray([0x80 | opcode])
        mask_bit = 0x80 if self.is_client else 0
        length = len(payload)
        if length < 126:
            header.append(mask_bit | length)
        elif length < 1 << 16:
            header.append(mask_bit | 126)
            header += struct.pack("!H", length)
        else:
            header.append(mask_bit | 127)
            header += struct.pack("!Q", length)
        if self.is_client:
            mask = os.urandom(4)
            header += mask
            payload = _apply_mask(payload, mask)
        async with self._send_lock:
            await self.reader.send(bytes(header) + payload, end_stream=opcode == OP_CLOSE)

    async def send(self, message: str | bytes) -> None:
        if self.closed:
            raise WebSocketError("connection is closed")
        if isinstance(message, str):
            await self._send_frame(OP_TEXT, message.encode("utf-8"))
        else:
            await self._send_frame(OP_BINARY, message)

    async def close(self, code: int = 1000, reason: str = "") -> None:
        if not self.closed:
            self.closed = True
            try:
                await self._send_frame(OP_CLOSE, struct.pack("!H", code) + reason.encode("utf-8")[:120])
            except (ConnectionError, OSError):
                pass
        self.writer.close()

    async def _read_frame(self):
        first, second = await self.reader.readexactly(2)
        fin, opcode = bool(first & 0x80), first & 0x0F
        if first & 0x70:
            raise WebSocketError("reserved bits set (no extension was negotiated)")
        masked, length = bool(second & 0x80), second & 0x7F
        if masked == self.is_client:
            raise WebSocketError("frames from a client must be masked, from a server unmasked")
        if length == 126:
            (length,) = struct.unpack("!H", await self.reader.readexactly(2))
        elif length == 127:
            (length,) = struct.unpack("!Q", await self.reader.readexactly(8))
        if opcode >= OP_CLOSE and (length > 125 or not fin):
            raise WebSocketError("invalid control frame")
        if length > self.max_message_bytes:
            raise WebSocketError("message too large")
        mask = await self.reader.readexactly(4) if masked else None
        payload = await self.reader.readexactly(length)
        if mask:
            payload = _apply_mask(payload, mask)
        return fin, opcode, payload

    async def recv(self) -> str | bytes | None:
        """The next message, or None once the connection has closed."""
        opcode, parts, size = None, [], 0
        try:
            while True:
                fin, frame_opcode, payload = await self._read_frame()
                if frame_opcode == OP_PING:
                    await self._send_frame(OP_PONG, payload)
                    continue
                if frame_opcode == OP_PONG:
                    continue
                if frame_opcode == OP_CLOSE:
                    code = struct.unpack("!H", payload[:2])[0] if len(payload) >= 2 else 1000
                    await self.close(code if code in (1000, 1001) else 1000)
                    return None
                if frame_opcode == OP_CONTINUATION:
                    if opcode is None:
                        raise WebSocketError("continuation without a message")
                elif opcode is not None:
                    raise WebSocketError("new message before the previous one ended")
                else:
                    opcode = frame_opcode
                size += len(payload)
                if size > self.max_message_bytes:
                    raise WebSocketError("message too large")
                parts.append(payload)
                if fin:
                    data = b"".join(parts)
                    return data.decode("utf-8") if opcode == OP_TEXT else data
        except (asyncio.IncompleteReadError, ConnectionError, OSError):
            self.closed = True
            self.writer.close()
            return None
        except (WebSocketError, UnicodeDecodeError):
            await self.close(1002)
            return None


async def accept(reader, writer, *, paths: tuple[str, ...], max_message_bytes: int,
                 response_headers: dict[str, str] | None = None) -> WebSocket | None:
    try:
        tunnel = Tunnel(reader, writer, False, paths, response_headers)
        await tunnel.start()
    except (ConnectionError, OSError):
        writer.close()
        return None
    return WebSocket(tunnel, writer, is_client=False, max_message_bytes=max_message_bytes,
                     path=tunnel.path, headers=tunnel.headers)


async def connect(host: str, port: int, path: str, *, ssl=None, max_message_bytes: int = 4 * 1024 * 1024,
                  headers: dict[str, str] | None = None) -> WebSocket:
    reader, writer = await asyncio.open_connection(host, port, ssl=ssl, limit=_MAX_HEADER_BYTES * 2)
    authority = f"[{host}]:{port}" if ":" in host else f"{host}:{port}"
    try:
        tunnel = Tunnel(reader, writer, True, (path,), headers, authority)
        await tunnel.start()
    except (ConnectionError, OSError) as error:
        writer.close()
        raise WebSocketError(str(error)) from error
    return WebSocket(tunnel, writer, is_client=True, max_message_bytes=max_message_bytes,
                     path=path, headers=tunnel.headers)
