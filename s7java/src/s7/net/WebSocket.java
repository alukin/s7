// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: GPL-3.0-or-later

package s7.net;

import java.io.ByteArrayOutputStream;
import java.io.DataInputStream;
import java.io.IOException;
import java.net.Socket;
import java.nio.charset.StandardCharsets;
import java.security.SecureRandom;
import java.util.Map;

/**
 * Minimal RFC 6455 WebSocket over a blocking socket (server and client): binary and text messages,
 * fragmentation, ping/pong and the closing handshake; no extensions. Enough for /data.
 */
public final class WebSocket implements AutoCloseable {
    private static final int OP_CONTINUATION = 0x0, OP_TEXT = 0x1, OP_BINARY = 0x2, OP_CLOSE = 0x8, OP_PING = 0x9, OP_PONG = 0xA;
    private static final SecureRandom RANDOM = new SecureRandom();

    public final Socket socket;
    private final DataInputStream in;
    private final Http2 tunnel;
    private final boolean client;
    private final int maxMessageBytes;
    public final String path;
    /** The peer's handshake headers, lower-case names. */
    public final Map<String, String> headers;
    private volatile boolean closed;

    private WebSocket(Socket socket, Http2 tunnel, boolean client, int maxMessageBytes) {
        this.socket = socket;
        this.in = new DataInputStream(tunnel.input);
        this.tunnel = tunnel;
        this.client = client;
        this.maxMessageBytes = maxMessageBytes;
        this.path = tunnel.target;
        this.headers = Map.of("s7-node", tunnel.node);
    }

    public static WebSocket accept(Socket socket, String[] paths, int maxMessageBytes, Map<String, String> responseHeaders) throws IOException {
        if (!java.util.Arrays.equals(paths, new String[]{"/data"})) throw new IOException("expected a data listener");
        Http2 tunnel = new Http2(socket, false, responseHeaders.getOrDefault("S7-Node", ""), "", "");
        return new WebSocket(socket, tunnel, false, maxMessageBytes);
    }

    public static WebSocket connect(Socket socket, String host, int port, String path, int maxMessageBytes, Map<String, String> requestHeaders) throws IOException {
        String authority = (host.contains(":") ? "[" + host + "]" : host) + ":" + port;
        Http2 tunnel = new Http2(socket, true, requestHeaders.getOrDefault("S7-Node", ""), authority, path);
        return new WebSocket(socket, tunnel, true, maxMessageBytes);
    }

    private synchronized void sendFrame(int opcode, byte[] payload) throws IOException {
        ByteArrayOutputStream frame = new ByteArrayOutputStream(payload.length + 14);
        frame.write(0x80 | opcode);
        int mask = client ? 0x80 : 0;
        if (payload.length < 126) {
            frame.write(mask | payload.length);
        } else if (payload.length < 1 << 16) {
            frame.write(mask | 126);
            frame.write(payload.length >>> 8);
            frame.write(payload.length & 0xFF);
        } else {
            frame.write(mask | 127);
            for (int shift = 56; shift >= 0; shift -= 8) {
                frame.write((int) ((long) payload.length >>> shift) & 0xFF);
            }
        }
        if (client) {
            byte[] key = new byte[4];
            RANDOM.nextBytes(key);
            frame.writeBytes(key);
            byte[] masked = new byte[payload.length];
            for (int i = 0; i < payload.length; i++) {
                masked[i] = (byte) (payload[i] ^ key[i & 3]);
            }
            frame.writeBytes(masked);
        } else {
            frame.writeBytes(payload);
        }
        tunnel.send(frame.toByteArray(), opcode == OP_CLOSE);
    }

    public void send(byte[] message) throws IOException {
        if (closed) {
            throw new IOException("connection is closed");
        }
        sendFrame(OP_BINARY, message);
    }

    /** The next message (byte[] binary, String text), or null once the connection has closed. */
    public Object receive() {
        ByteArrayOutputStream message = new ByteArrayOutputStream();
        int opcode = -1;
        try {
            while (true) {
                int first = in.readUnsignedByte();
                int second = in.readUnsignedByte();
                boolean fin = (first & 0x80) != 0;
                int frameOpcode = first & 0x0F;
                if ((first & 0x70) != 0) {
                    throw new IOException("reserved bits set");
                }
                boolean masked = (second & 0x80) != 0;
                if (masked == client) {
                    throw new IOException("frames from a client must be masked, from a server unmasked");
                }
                long length = second & 0x7F;
                if (length == 126) {
                    length = in.readUnsignedShort();
                } else if (length == 127) {
                    length = in.readLong();
                }
                if (length < 0 || length > maxMessageBytes || message.size() + length > maxMessageBytes) {
                    throw new IOException("message too large");
                }
                byte[] key = new byte[4];
                if (masked) {
                    in.readFully(key);
                }
                byte[] payload = new byte[(int) length];
                in.readFully(payload);
                if (masked) {
                    for (int i = 0; i < payload.length; i++) {
                        payload[i] ^= key[i & 3];
                    }
                }
                if (frameOpcode == OP_PING) {
                    sendFrame(OP_PONG, payload);
                    continue;
                }
                if (frameOpcode == OP_PONG) {
                    continue;
                }
                if (frameOpcode == OP_CLOSE) {
                    close();
                    return null;
                }
                if (frameOpcode != OP_CONTINUATION) {
                    if (opcode != -1) {
                        throw new IOException("new message before the previous one ended");
                    }
                    opcode = frameOpcode;
                } else if (opcode == -1) {
                    throw new IOException("continuation without a message");
                }
                message.writeBytes(payload);
                if (fin) {
                    return opcode == OP_TEXT ? message.toString(StandardCharsets.UTF_8) : message.toByteArray();
                }
            }
        } catch (IOException ex) {
            abort();
            return null;
        }
    }

    @Override
    public void close() {
        if (!closed) {
            closed = true;
            try {
                sendFrame(OP_CLOSE, new byte[]{0x03, (byte) 0xE8});
            } catch (IOException ignored) {
                // already gone
            }
        }
        abort();
    }

    /** Closes the socket at once. */
    public void abort() {
        closed = true;
        try {
            socket.close();
            tunnel.input.close();
        } catch (IOException ignored) {
            // nothing left to release
        }
    }

    public boolean isClosed() {
        return closed;
    }
}
