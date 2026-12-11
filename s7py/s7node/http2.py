# SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""One RFC 8441 WebSocket stream per S7 TCP connection."""
import asyncio
from collections import deque

from h2.config import H2Configuration
from h2.connection import H2Connection
from h2.events import (ConnectionTerminated, DataReceived, RemoteSettingsChanged, RequestReceived,
                       ResponseReceived, StreamEnded, StreamReset, WindowUpdated)
from h2.exceptions import H2Error
from h2.settings import SettingCodes, Settings


class Tunnel:
    def __init__(self, reader, writer, client, paths, headers, authority=""):
        self.reader, self.writer = reader, writer
        self.client, self.paths, self.authority = client, paths, authority
        self.local_headers = [(key.lower(), value) for key, value in (headers or {}).items()]
        self.path, self.headers = "", {}
        self.h2 = H2Connection(config=H2Configuration(client_side=client, header_encoding="utf-8"))
        settings = {SettingCodes.MAX_CONCURRENT_STREAMS: 1, SettingCodes.MAX_HEADER_LIST_SIZE: 16384}
        if not client:
            settings[SettingCodes.ENABLE_CONNECT_PROTOCOL] = 1
        self.h2.local_settings = Settings(client=client, initial_values=settings)
        self.stream = None
        self.opened = asyncio.get_running_loop().create_future()
        self.credit, self.input_ready = asyncio.Event(), asyncio.Event()
        self.input = deque()
        self.ended = False
        tls = writer.get_extra_info("ssl_object")
        self.scheme = "https" if tls else "http"
        if tls and tls.selected_alpn_protocol() != "h2":
            raise ConnectionError("TLS peer did not negotiate h2")

    def flush(self):
        wire = self.h2.data_to_send()
        if wire:
            self.writer.write(wire)

    async def start(self):
        self.h2.initiate_connection()
        self.flush()
        self.task = asyncio.create_task(self.pump())
        try:
            await asyncio.wait_for(self.opened, 10)
        except BaseException:
            self.writer.close()
            raise

    async def pump(self):
        try:
            while not self.ended and (raw := await self.reader.read(16384)):
                for event in self.h2.receive_data(raw):
                    self.handle(event)
                self.flush()
                await self.writer.drain()
        except (H2Error, ConnectionError, OSError, UnicodeError, ValueError) as error:
            if not self.opened.done():
                self.opened.set_exception(ConnectionError(str(error)))
        finally:
            self.ended = True
            if not self.opened.done():
                self.opened.set_exception(ConnectionError("closed during HTTP/2 CONNECT"))
            self.credit.set()
            self.input_ready.set()
            self.writer.close()

    def handle(self, event):
        if isinstance(event, RemoteSettingsChanged) and self.client and self.stream is None:
            if not self.h2.remote_settings.enable_connect_protocol:
                raise ConnectionError("peer did not enable Extended CONNECT")
            self.stream = self.h2.get_next_available_stream_id()
            self.path = self.paths[0]
            self.h2.send_headers(self.stream, [(":method", "CONNECT"), (":protocol", "websocket"),
                (":scheme", self.scheme), (":authority", self.authority), (":path", self.path),
                ("sec-websocket-version", "13"), *self.local_headers])
        elif isinstance(event, RequestReceived):
            fields = dict(event.headers)
            path = fields.get(":path", "")
            if (self.stream is not None or fields.get(":method") != "CONNECT" or
                    fields.get(":protocol") != "websocket" or fields.get(":scheme") != self.scheme or
                    not fields.get(":authority") or "sec-websocket-key" in fields or fields.get("sec-websocket-version") != "13" or path not in self.paths):
                self.h2.send_headers(event.stream_id, [(":status", "404")], end_stream=True)
                if self.stream is None:
                    self.ended = True
                return
            self.stream, self.path, self.headers = event.stream_id, path, fields
            self.h2.send_headers(self.stream, [(":status", "200"), *self.local_headers])
            self.opened.set_result(None)
        elif isinstance(event, ResponseReceived):
            self.headers = dict(event.headers)
            status = self.headers.get(":status", "")
            if (len(status) != 3 or not status.startswith("2") or
                    {"sec-websocket-accept", "sec-websocket-extensions", "sec-websocket-protocol"} & self.headers.keys()):
                raise ConnectionError("HTTP/2 CONNECT refused")
            self.opened.set_result(None)
        elif isinstance(event, DataReceived) and event.stream_id == self.stream:
            # Credit the padding immediately and the body only as the application
            # consumes it, bounding memory even when no application read is pending.
            padding = event.flow_controlled_length - len(event.data)
            if padding:
                self.h2.acknowledge_received_data(padding, self.stream)
            if event.data:
                self.input.append(memoryview(event.data))
                self.input_ready.set()
        elif isinstance(event, WindowUpdated):
            self.credit.set()
        elif isinstance(event, ConnectionTerminated) or (
                isinstance(event, (StreamEnded, StreamReset)) and event.stream_id == self.stream):
            self.ended = True

    async def readexactly(self, n):
        data = bytearray()
        while len(data) < n:
            if not self.input:
                if self.ended:
                    raise asyncio.IncompleteReadError(bytes(data), n)
                self.input_ready.clear()
                await self.input_ready.wait()
                continue
            chunk = self.input[0]
            take = min(n - len(data), len(chunk))
            data.extend(chunk[:take])
            if take == len(chunk):
                self.input.popleft()
            else:
                self.input[0] = chunk[take:]
            if not self.ended:
                self.h2.acknowledge_received_data(take, self.stream)
                self.flush()
        return bytes(data)

    async def send(self, data, end_stream=False):
        data = memoryview(data)
        while data:
            if self.ended:
                raise ConnectionError("HTTP/2 stream closed")
            available = min(len(data), self.h2.max_outbound_frame_size, self.h2.local_flow_control_window(self.stream))
            if available <= 0:
                self.credit.clear()
                await self.credit.wait()
                continue
            self.h2.send_data(self.stream, bytes(data[:available]), end_stream=end_stream and available == len(data))
            data = data[available:]
            self.flush()
            await self.writer.drain()
