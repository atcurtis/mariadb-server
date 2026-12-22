/*
  Copyright (c) 2007-2026 Antony T Curtis

  This program is free software; you can redistribute it and/or modify
  it under the terms of the GNU General Public License as published by
  the Free Software Foundation; version 2 of the License.

  This program is distributed in the hope that it will be useful,
  but WITHOUT ANY WARRANTY; without even the implied warranty of
  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
  GNU General Public License for more details.

  You should have received a copy of the GNU General Public License
  along with this program; if not, write to the Free Software
  Foundation, Inc., 31 Milk Street, # 960789, Boston, MA 02196 USA
*/
package org.mariadb.psm.jdbc;

import java.io.ByteArrayOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.net.Socket;
import java.net.SocketAddress;
import java.nio.charset.StandardCharsets;
import java.util.Locale;

/*
  A socket for Connector/J whose bytes go to the caller's session, not a
  network. It makes up the server's side of the handshake, from what the
  session says without SQL, then passes each command whole to the session
  and gives its reply back. Connector/J's own settings at connect, its
  first statement when that is a SET, are answered here and not run, as
  they would change the caller's session.
*/
public class DefaultSocket extends Socket {
    /* CLIENT_xxx */
    static final long FOUND_ROWS = 2, LONG_FLAG = 4, CONNECT_WITH_DB = 8,
        PROTOCOL_41 = 512, TRANSACTIONS = 8192, SECURE_CONNECTION = 32768,
        MULTI_STATEMENTS = 1L << 16, MULTI_RESULTS = 1L << 17,
        PS_MULTI_RESULTS = 1L << 18, PLUGIN_AUTH = 1L << 19;
    /* What the greeting offers: no SSL, compression or local files */
    static final long OFFERED = FOUND_ROWS | LONG_FLAG | CONNECT_WITH_DB
        | PROTOCOL_41 | TRANSACTIONS | SECURE_CONNECTION | MULTI_STATEMENTS
        | MULTI_RESULTS | PS_MULTI_RESULTS | PLUGIN_AUTH;
    static final int UTF8MB4_GENERAL_CI = 45;
    static final int SERVER_STATUS_AUTOCOMMIT = 2;
    static final int COM_QUIT = 1, COM_QUERY = 3, COM_PING = 0x0e;
    static final int MAX_PACKET = 0xffffff;

    private final Session session;
    private long sql = -1;
    private boolean loggedIn, firstCommandSeen, closed;
    /* The session's status, from the ping at the login */
    private int status = SERVER_STATUS_AUTOCOMMIT;
    /* The number of the last packet Connector/J sent */
    private int lastSeq;
    /* Bytes from Connector/J not yet a whole packet, and a split command */
    private final ByteArrayOutputStream written = new ByteArrayOutputStream();
    private final ByteArrayOutputStream command = new ByteArrayOutputStream();
    /* For Connector/J to read. It may read on a thread of its own (a
       batch's replies), so these are used only with the socket's lock */
    private byte[] input;
    private int inputPos;
    /* The routine's thread, the only one that writes: a read on it with
       nothing to read can never be answered */
    private final Thread owner = Thread.currentThread();

    public DefaultSocket(Session session) throws IOException {
        this.session = session;
        long id = session.connectionId();
        if (id < 0)
            throw new IOException("this routine may not run SQL");
        input = packet(0, greeting(session.version(), id));
    }

    static byte[] packet(int seq, byte[] body) {
        byte[] p = new byte[body.length + 4];
        p[0] = (byte) body.length;
        p[1] = (byte) (body.length >> 8);
        p[2] = (byte) (body.length >> 16);
        p[3] = (byte) seq;
        System.arraycopy(body, 0, p, 4, body.length);
        return p;
    }

    static byte[] ok(int status) {
        return new byte[] { 0, 0, 0, (byte) status, (byte) (status >> 8), 0, 0 };
    }

    /*
      Protocol 10, with the session's version and id. The status is a
      default: the answer to the login has the session's real one. The
      scramble is never checked, as there is no password to check.
    */
    private static byte[] greeting(String version, long id) {
        ByteArrayOutputStream b = new ByteArrayOutputStream();
        b.write(10);
        byte[] v = version.getBytes(StandardCharsets.UTF_8);
        b.write(v, 0, v.length);
        b.write(0);
        for (int i = 0; i < 4; i++)
            b.write((int) (id >> (8 * i)));
        for (int i = 0; i < 8; i++)
            b.write('a' + i);
        b.write(0);
        b.write((int) OFFERED);
        b.write((int) (OFFERED >> 8));
        b.write(UTF8MB4_GENERAL_CI);
        b.write(SERVER_STATUS_AUTOCOMMIT);
        b.write(0);
        b.write((int) (OFFERED >> 16));
        b.write((int) (OFFERED >> 24));
        b.write(21);                                // length of the scramble
        for (int i = 0; i < 10; i++)
            b.write(0);                             // reserved, no MariaDB flags
        for (int i = 0; i < 12; i++)
            b.write('i' + i);
        b.write(0);
        byte[] plugin = "mysql_native_password".getBytes(StandardCharsets.US_ASCII);
        b.write(plugin, 0, plugin.length);
        b.write(0);
        return b.toByteArray();
    }

    /* The status of an OK packet's body, or -1 if it is no OK packet */
    private static int okStatus(byte[] reply) {
        if (reply.length < 11 || reply[4] != 0)
            return -1;
        int at = 5;
        for (int i = 0; i < 2 && at < reply.length; i++) {   // rows, insert id
            int c = reply[at] & 0xff;
            at += c < 0xfb ? 1 : c == 0xfc ? 3 : c == 0xfd ? 4 : 9;
        }
        if (at + 1 >= reply.length)
            return -1;
        return (reply[at] & 0xff) | (reply[at + 1] & 0xff) << 8;
    }

    /* The reply's packets, numbered on from Connector/J's last one */
    private void answer(byte[] reply) {
        int seq = lastSeq;
        for (int pos = 0; pos + 4 <= reply.length; ) {
            int length = (reply[pos] & 0xff) | (reply[pos + 1] & 0xff) << 8
                | (reply[pos + 2] & 0xff) << 16;
            seq = (seq + 1) & 0xff;
            reply[pos + 3] = (byte) seq;
            pos += 4 + length;
        }
        int left = input.length - inputPos;
        byte[] next = new byte[left + reply.length];
        System.arraycopy(input, inputPos, next, 0, left);
        System.arraycopy(reply, 0, next, left, reply.length);
        input = next;
        inputPos = 0;
        notifyAll();
    }

    private void login(byte[] body) throws IOException {
        if (body.length < 9)
            throw new IOException("a login too short");
        long flags = (body[0] & 0xffL) | (body[1] & 0xffL) << 8
            | (body[2] & 0xffL) << 16 | (body[3] & 0xffL) << 24;
        int collation = body[8] & 0xff;
        sql = session.open(flags & OFFERED & ~PLUGIN_AUTH, collation);
        if (sql < 0)
            throw new IOException("this routine may not run SQL");
        byte[] ping = session.command(sql, new byte[] { COM_PING });
        int pinged = ping == null ? -1 : okStatus(ping);
        if (pinged < 0)
            throw new IOException("the session's ping failed");
        status = pinged;
        loggedIn = true;
        answer(ping);
    }

    private static boolean isSet(byte[] body) {
        if (body.length < 5 || (body[0] & 0xff) != COM_QUERY)
            return false;
        String text = new String(body, 1, Math.min(body.length - 1, 64),
                                 StandardCharsets.UTF_8);
        return text.trim().toLowerCase(Locale.ROOT).startsWith("set ");
    }

    /* A whole command from Connector/J */
    private void received(byte[] body) throws IOException {
        if (closed)
            throw new IOException("the connection is closed");
        if (!loggedIn) {
            login(body);
            return;
        }
        boolean first = !firstCommandSeen;
        firstCommandSeen = true;
        if (first && isSet(body)) {
            answer(packet(0, ok(status)));
            return;
        }
        if (body.length > 0 && (body[0] & 0xff) == COM_QUIT) {
            close();
            return;
        }
        byte[] reply = session.command(sql, body);
        if (reply == null)
            throw new IOException("the session's command failed");
        answer(reply);
    }

    /* Whole packets out of what was written; a split command is joined.
       A command that fails closes the connection, so that it isn't sent
       again with the next write */
    private synchronized void drain() throws IOException {
        byte[] all = written.toByteArray();
        int pos = 0;
        while (all.length - pos >= 4) {
            int length = (all[pos] & 0xff) | (all[pos + 1] & 0xff) << 8
                | (all[pos + 2] & 0xff) << 16;
            if (all.length - pos - 4 < length)
                break;
            lastSeq = all[pos + 3] & 0xff;
            command.write(all, pos + 4, length);
            pos += 4 + length;
            if (length < MAX_PACKET) {
                byte[] body = command.toByteArray();
                command.reset();
                try {
                    received(body);
                } catch (IOException e) {
                    written.reset();
                    close();
                    throw e;
                }
            }
        }
        written.reset();
        written.write(all, pos, all.length - pos);
    }

    private final OutputStream out = new OutputStream() {
        @Override public void write(int b) throws IOException {
            written.write(b);
            drain();
        }

        @Override public void write(byte[] b, int off, int len)
                throws IOException {
            written.write(b, off, len);
            drain();
        }
    };

    /* Whether there is something to read: on another thread, after waiting
       for it as on a real socket; false once closed with nothing left */
    private boolean readable() throws IOException {
        while (inputPos >= input.length) {
            if (closed)
                return false;
            if (Thread.currentThread() == owner)
                throw new IOException("a read with nothing to read");
            try {
                wait();
            } catch (InterruptedException e) {
                Thread.currentThread().interrupt();
                throw new java.io.InterruptedIOException("a read interrupted");
            }
        }
        return true;
    }

    private final InputStream in = new InputStream() {
        @Override public int read() throws IOException {
            synchronized (DefaultSocket.this) {
                if (!readable())
                    return -1;
                return input[inputPos++] & 0xff;
            }
        }

        @Override public int read(byte[] b, int off, int len)
                throws IOException {
            if (len == 0)
                return 0;
            synchronized (DefaultSocket.this) {
                if (!readable())
                    return -1;
                int n = Math.min(len, input.length - inputPos);
                System.arraycopy(input, inputPos, b, off, n);
                inputPos += n;
                return n;
            }
        }

        @Override public int available() {
            synchronized (DefaultSocket.this) {
                return input.length - inputPos;
            }
        }
    };

    @Override public InputStream getInputStream() { return in; }
    @Override public OutputStream getOutputStream() { return out; }

    @Override public synchronized void close() {
        if (!closed && sql >= 0)
            session.close(sql);
        closed = true;
        notifyAll();
    }

    /* Nothing to connect to; the options mean nothing here */
    @Override public void connect(SocketAddress endpoint) {}
    @Override public void connect(SocketAddress endpoint, int timeout) {}
    @Override public boolean isConnected() { return true; }
    @Override public boolean isClosed() { return closed; }
    @Override public void setTcpNoDelay(boolean on) {}
    @Override public void setSoTimeout(int timeout) {}
    @Override public void setKeepAlive(boolean on) {}
    @Override public void setSoLinger(boolean on, int linger) {}
    @Override public void setReceiveBufferSize(int size) {}
    @Override public void setSendBufferSize(int size) {}
    @Override public void setReuseAddress(boolean on) {}
    @Override public void setTrafficClass(int tc) {}
    @Override public void setOOBInline(boolean on) {}
    @Override public void shutdownInput() {}
    @Override public void shutdownOutput() {}
}
