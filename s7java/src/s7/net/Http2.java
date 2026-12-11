// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: GPL-3.0-or-later
package s7.net;

import java.io.EOFException;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.io.PipedInputStream;
import java.io.PipedOutputStream;
import java.net.Socket;
import java.nio.file.Path;
import javax.net.ssl.SSLSocket;

/** One RFC 8441 stream. JSSE owns TLS and authentication; nghttp2 owns the HTTP/2 session. */
final class Http2 {
    static {
        String override = System.getenv("S7_HTTP2_JNI_LIBRARY");
        try {
            Path classes = Path.of(Http2.class.getProtectionDomain().getCodeSource().getLocation().toURI());
            Path library = classes.resolve(System.mapLibraryName("s7http2jni"));
            if (override != null) System.load(Path.of(override).toAbsolutePath().toString());
            else if (library.toFile().isFile()) System.load(library.toString());
            else System.loadLibrary("s7http2jni");
        } catch (java.net.URISyntaxException error) { throw new ExceptionInInitializerError(error); }
    }
    private static native long create(boolean client, boolean tls, String node, String authority, String path) throws IOException;
    private static native void destroy(long h);
    private static native byte[] output(long h) throws IOException;
    private static native byte[] feed(long h, byte[] wire, int n) throws IOException;
    private static native void submit(long h, byte[] data, boolean end) throws IOException;
    private static native boolean open(long h);
    private static native boolean done(long h);
    private static native boolean drained(long h);
    private static native String peer(long h);
    private static native String path(long h);

    private long handle;
    final String node, target;
    final PipedInputStream input = new PipedInputStream(65536);
    private final PipedOutputStream received = new PipedOutputStream(input);
    private final Socket socket;
    private final OutputStream wire;
    private final InputStream source;
    private final byte[] buffer = new byte[16384];

    Http2(Socket socket, boolean client, String node, String authority, String target) throws IOException {
        this.socket = socket;
        if (socket instanceof SSLSocket secure) {
            var parameters = secure.getSSLParameters();
            parameters.setApplicationProtocols(new String[]{"h2"});
            secure.setSSLParameters(parameters);
            secure.startHandshake();
            if (!"h2".equals(secure.getApplicationProtocol())) throw new IOException("TLS peer did not negotiate h2");
        }
        source = socket.getInputStream();
        wire = socket.getOutputStream();
        handle = create(client, socket instanceof SSLSocket, node, authority, target);
        try {
            flush();
            while (!open(handle)) {
                int n = source.read(buffer);
                if (n < 0) throw new EOFException("HTTP/2 handshake closed");
                byte[] data = feed(handle, buffer, n);
                flush();
                if (done(handle)) throw new IOException("HTTP/2 CONNECT refused");
                received.write(data);
                received.flush();
            }
            this.target = path(handle);
            this.node = peer(handle);
            Thread.ofVirtual().name("s7-http2-read").start(this::readLoop);
        } catch (IOException | RuntimeException error) {
            destroy(handle);
            handle = 0;
            throw error;
        }
    }

    private void flush() throws IOException {
        byte[] bytes;
        while ((bytes = output(handle)).length != 0) wire.write(bytes);
        wire.flush();
    }
    private void readLoop() {
        try {
            for (;;) {
                int n = source.read(buffer);
                if (n < 0) break;
                byte[] data;
                boolean end;
                synchronized (this) {
                    data = feed(handle, buffer, n);
                    flush();
                    end = done(handle);
                    notifyAll();
                }
                received.write(data);
                received.flush();
                if (end) break;
            }
        } catch (IOException ignored) {
            // The WebSocket reader observes EOF and the data endpoint reconnects.
        } finally {
            synchronized (this) { destroy(handle); handle = 0; notifyAll(); }
            try { received.close(); } catch (IOException ignored) {}
            try { socket.close(); } catch (IOException ignored) {}
        }
    }
    synchronized void send(byte[] data, boolean end) throws IOException {
        if (handle == 0) throw new EOFException();
        submit(handle, data, end);
        flush();
        while (handle != 0 && !drained(handle)) {
            try { wait(); }
            catch (InterruptedException error) {
                Thread.currentThread().interrupt();
                throw new IOException("interrupted waiting for HTTP/2 credit", error);
            }
        }
        if (handle == 0) throw new EOFException();
    }
}
