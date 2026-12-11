#!/usr/bin/env python3
# SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
# SPDX-License-Identifier: GPL-3.0-or-later

"""Independent Python WebSocket peer checking split-listener isolation (s7runtime or s7py node)."""

import json
import secrets
import socket
import ssl
import struct
import sys
from pathlib import Path
from urllib.parse import urlparse

from h2.config import H2Configuration
from h2.connection import H2Connection
from h2.events import DataReceived, RemoteSettingsChanged, ResponseReceived, ConnectionTerminated, StreamEnded, StreamReset



def exact(connection, count):
    data = bytearray()
    while len(data) < count:
        part = connection.recv(count - len(data))
        if not part:
            raise EOFError('WebSocket closed')
        data.extend(part)
    return bytes(data)


class ProbeStream:
    """Synchronous RFC 8441 peer, independent of the S7 transport code."""
    def __init__(self, socket, target, path):
        self.socket = socket
        self.h2 = H2Connection(config=H2Configuration(client_side=True, header_encoding="utf-8"))
        self.h2.initiate_connection()
        self.flush()
        self.incoming = bytearray()
        requested = False
        while True:
            for event in self.events():
                if isinstance(event, RemoteSettingsChanged) and not requested:
                    assert self.h2.remote_settings.enable_connect_protocol
                    self.h2.send_headers(1, [(":method", "CONNECT"), (":protocol", "websocket"),
                        (":authority", target.netloc), (":scheme", "https" if target.scheme == "wss" else "http"),
                        (":path", path), ("sec-websocket-version", "13")])
                    requested = True
                    self.flush()
                elif isinstance(event, ResponseReceived):
                    if dict(event.headers).get(":status") != "200":
                        raise ConnectionRefusedError("CONNECT refused")
                    return

    def events(self):
        data = self.socket.recv(16384)
        if not data:
            raise EOFError("HTTP/2 connection closed")
        events = self.h2.receive_data(data)
        self.flush()
        return events

    def flush(self):
        if data := self.h2.data_to_send():
            self.socket.sendall(data)

    def recv(self, n):
        while not self.incoming:
            for event in self.events():
                if isinstance(event, DataReceived):
                    self.incoming.extend(event.data)
                    self.h2.acknowledge_received_data(event.flow_controlled_length, event.stream_id)
                elif isinstance(event, (ConnectionTerminated, StreamEnded, StreamReset)):
                    raise EOFError("HTTP/2 stream ended")
            self.flush()
        part = bytes(self.incoming[:n])
        del self.incoming[:n]
        return part

    def sendall(self, data):
        self.h2.send_data(1, data)
        self.flush()

    def __enter__(self):
        return self

    def __exit__(self, *_):
        self.socket.close()


def connect(url, context, path, node_uuid):
    target = urlparse(url)
    connection = socket.create_connection((target.hostname, target.port), timeout=3)
    try:
        if target.scheme == 'wss':
            connection = context.wrap_socket(connection, server_hostname=target.hostname)
            identities = [value for kind, value in connection.getpeercert().get('subjectAltName', ())
                          if kind == 'URI' and value.startswith('spiffe://s7/node/')]
            assert identities == ['spiffe://s7/node/' + node_uuid], identities
            assert connection.selected_alpn_protocol() == "h2"
        return ProbeStream(connection, target, path)
    except BaseException:
        connection.close()
        raise


def send_frame(connection, opcode, data):
    assert len(data) < 126
    mask = secrets.token_bytes(4)
    connection.sendall(bytes((0x80 | opcode, 0x80 | len(data))) + mask + bytes(byte ^ mask[i % 4] for i, byte in enumerate(data)))


def send(connection, value):
    send_frame(connection, 1, json.dumps(value).encode())


def receive(connection):
    message = bytearray()
    started = False
    while True:
        flags, length = exact(connection, 2)
        opcode = flags & 15
        assert not length & 0x80, 'Server frames must be unmasked'
        if length == 126:
            length = struct.unpack('!H', exact(connection, 2))[0]
        elif length == 127:
            length = struct.unpack('!Q', exact(connection, 8))[0]
        assert len(message) + length <= 4 * 1024 * 1024
        payload = exact(connection, length)
        if opcode == 8:
            raise EOFError('WebSocket closed by server')
        if opcode == 9:
            send_frame(connection, 10, payload)
            continue
        if opcode == 10:
            continue
        assert opcode == (0 if started else 1), 'Expected text/continuation response'
        started = True
        message.extend(payload)
        if flags & 0x80:
            return json.loads(message)


def main():
    control_url, cert_dir, node_uuid = sys.argv[1:]
    certs = Path(cert_dir)
    # Match the runtime/s7py chain-verification policy. The development CA
    # predates Python 3.13's additional VERIFY_X509_STRICT defaults.
    context = ssl.SSLContext(ssl.PROTOCOL_TLS_CLIENT)
    context.set_alpn_protocols(["h2"])
    context.load_verify_locations(str(certs / 's7_root_ca.cert.pem'))
    # S7 identity is the verified SAN URI, checked above, rather than a DNS SAN.
    context.check_hostname = False
    context.load_cert_chain(str(certs / 's7_studio.cert.pem'), str(certs / 's7_studio.key.pem'))
    request = {'type': 'GET_NODE_INFO', 'request_id': 'python-split', 'protocol_version': 1}
    with connect(control_url, context, '/control', node_uuid) as connection:
        send(connection, request)
        info = receive(connection)
        assert info['type'] == 'NODE_INFO', info
    network = info['network']
    data_url, security = network['data_listen_url'], network['data_security']
    assert security in ('mtls', 'trusted_plaintext'), security
    assert network['separate_data_listener'] and data_url != control_url
    assert urlparse(data_url).scheme == ('ws' if security == 'trusted_plaintext' else 'wss')
    # Establish the data connection using its selected transport, independently
    # of the control connection. JSON control requests on /data must be refused.
    with connect(data_url, context, '/data', node_uuid) as connection:
        try:
            send(connection, request)
            receive(connection)
        except (EOFError, ConnectionError, ssl.SSLError):
            pass
        else:
            raise AssertionError('Data listener processed a control request')
    for url, path in ((data_url, '/control'), (control_url, '/data'), (control_url.replace('wss://', 'ws://'), '/control')):
        try:
            with connect(url, context, path, node_uuid) as connection:
                send(connection, request)
                receive(connection)
        except (EOFError, ConnectionError, ssl.SSLError):
            pass
        else:
            raise AssertionError(f'Wrong channel/transport accepted: {url}{path}')
    print('Python peer: mTLS control, selected data transport and listener isolation passed')


if __name__ == '__main__':
    main()
