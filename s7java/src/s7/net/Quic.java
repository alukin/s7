// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: GPL-3.0-or-later
package s7.net;

import java.io.ByteArrayInputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.security.cert.CertificateException;
import java.security.cert.CertificateFactory;
import java.security.cert.X509Certificate;
import java.util.concurrent.TimeUnit;

/** A verified HTTP/3 extended CONNECT stream from the native transport. */
final class Quic implements AutoCloseable {
    static {
        String library = System.getenv("S7_QUIC_LIBRARY");
        if (library == null) System.loadLibrary("s7quic");
        else System.load(library);
    }
    static native long listen(String host, int port, String ca, String cert, String key) throws IOException;
    static native int port(long listener);
    static native long accept(long listener) throws IOException;
    static native void stop(long listener);
    static native long dial(String host, int port, String path, String ca, String cert, String key) throws IOException;
    private static native int step(long stream) throws IOException;
    private static native byte[] read(long stream);
    private static native boolean write(long stream, byte[] data) throws IOException;
    private static native byte[] certificate(long stream);
    private static native void release(long stream);

    private long handle;
    final X509Certificate peer;

    Quic(long stream) throws IOException {
        handle = stream;
        try {
            long deadline = System.nanoTime() + TimeUnit.SECONDS.toNanos(10);
            while (step(handle) != 1) {
                if (System.nanoTime() >= deadline) throw new IOException("QUIC handshake timed out");
                pause();
            }
            var factory = CertificateFactory.getInstance("X.509");
            peer = (X509Certificate) factory.generateCertificate(new ByteArrayInputStream(certificate(handle)));
        } catch (IOException | CertificateException e) {
            close();
            throw new IOException("QUIC handshake failed", e);
        }
    }

    static void pause() throws IOException {
        try { Thread.sleep(1); }
        catch (InterruptedException e) {
            Thread.currentThread().interrupt();
            throw new IOException("QUIC stream interrupted", e);
        }
    }

    private synchronized byte[] receiveChunk() throws IOException {
        if (handle == 0) return null;
        int state = step(handle);
        byte[] data = read(handle);
        return data.length == 0 && state == 2 ? null : data;
    }

    InputStream input() {
        return new InputStream() {
            private ByteArrayInputStream buffer = new ByteArrayInputStream(new byte[0]);
            @Override public int read(byte[] data, int offset, int length) throws IOException {
                if (length == 0) return 0;
                while (buffer.available() == 0) {
                    byte[] chunk = receiveChunk();
                    if (chunk == null) return -1;
                    if (chunk.length == 0) pause();
                    else buffer = new ByteArrayInputStream(chunk);
                }
                return buffer.read(data, offset, length);
            }
            @Override public int read() throws IOException {
                byte[] single = new byte[1];
                return read(single, 0, 1) == -1 ? -1 : single[0] & 255;
            }
        };
    }

    private synchronized boolean submit(byte[] data) throws IOException {
        if (handle == 0 || step(handle) == 2) throw new IOException("QUIC stream closed");
        return write(handle, data);
    }

    OutputStream output() {
        return new OutputStream() {
            @Override public void write(byte[] data) throws IOException {
                while (!submit(data)) pause();
            }
            @Override public void write(int value) throws IOException { write(new byte[]{(byte) value}); }
        };
    }

    @Override public synchronized void close() {
        if (handle != 0) {
            release(handle);
            handle = 0;
        }
    }
}
