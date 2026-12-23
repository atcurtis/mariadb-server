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
package org.mariadb.psm.jdbc.test;

import static org.junit.Assert.assertArrayEquals;
import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertTrue;
import static org.junit.Assert.fail;

import java.io.ByteArrayOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.nio.charset.StandardCharsets;
import java.util.Arrays;

import org.junit.Test;
import org.mariadb.psm.jdbc.DefaultSocket;

public class DefaultSocketTest {
    /* A packet read from the socket: [0] its number, [1] its body */
    static Object[] read(InputStream in) throws IOException {
        byte[] header = new byte[4];
        readFully(in, header);
        int length = (header[0] & 0xff) | (header[1] & 0xff) << 8
            | (header[2] & 0xff) << 16;
        byte[] body = new byte[length];
        readFully(in, body);
        return new Object[] { header[3] & 0xff, body };
    }

    static void readFully(InputStream in, byte[] b) throws IOException {
        int n = 0;
        while (n < b.length) {
            int r = in.read(b, n, b.length - n);
            if (r <= 0)
                throw new IOException("short read");
            n += r;
        }
    }

    static byte[] query(String text) {
        byte[] t = text.getBytes(StandardCharsets.UTF_8);
        byte[] p = new byte[t.length + 1];
        p[0] = 3;
        System.arraycopy(t, 0, p, 1, t.length);
        return p;
    }

    /* A login as Connector/J sends it: flags, packet size, collation */
    static byte[] login(long flags, int collation) {
        ByteArrayOutputStream b = new ByteArrayOutputStream();
        for (int i = 0; i < 4; i++)
            b.write((int) (flags >> (8 * i)));
        for (int i = 0; i < 4; i++)
            b.write(0xff);
        b.write(collation);
        for (int i = 0; i < 23; i++)
            b.write(0);
        b.write('u');
        b.write(0);
        b.write(0);
        return b.toByteArray();
    }

    static final long LOGIN_FLAGS = 0xbea382L;    // what 2.7.6 sends
    /*
      What the greeting offers, without plugin authentication, which the
      session doesn't do: found rows, long flags, connect with a database,
      4.1, transactions, secure connection, multi-statements, multi-results
      and those of prepared statements
    */
    static final long OFFERED = 2 | 4 | 8 | 512 | 8192 | 32768
        | 1L << 16 | 1L << 17 | 1L << 18;

    /* A socket logged in: the greeting read, the login answered */
    static DefaultSocket loggedIn(FakeSession s) throws IOException {
        DefaultSocket socket = new DefaultSocket(s);
        read(socket.getInputStream());
        socket.getOutputStream().write(FakeSession.packet(1, login(LOGIN_FLAGS, 45)));
        read(socket.getInputStream());
        return socket;
    }

    static int okStatus(byte[] body) {
        assertEquals("an OK packet", 0, body[0]);
        return (body[3] & 0xff) | (body[4] & 0xff) << 8;
    }

    @Test public void greetingTellsTheTruth() throws IOException {
        FakeSession s = new FakeSession();
        Object[] p = read(new DefaultSocket(s).getInputStream());
        byte[] body = (byte[]) p[1];
        assertEquals(0, p[0]);
        assertEquals(10, body[0]);
        int end = 1;
        while (body[end] != 0)
            end++;
        assertEquals(s.version,
                     new String(body, 1, end - 1, StandardCharsets.UTF_8));
        long id = (body[end + 1] & 0xffL) | (body[end + 2] & 0xffL) << 8
            | (body[end + 3] & 0xffL) << 16 | (body[end + 4] & 0xffL) << 24;
        assertEquals(7, id);
        assertTrue(s.calls.isEmpty());
    }

    @Test public void noRoutineNoSocket() {
        FakeSession s = new FakeSession();
        s.id = -1;
        try {
            new DefaultSocket(s);
            fail("a socket without a routine");
        } catch (IOException e) {
            assertTrue(e.getMessage(),
                       e.getMessage().contains("this routine may not run SQL"));
        }
    }

    @Test public void loginAnswersWithThePing() throws IOException {
        for (int status : new int[] { 0, 3 }) {
            FakeSession s = new FakeSession();
            s.pingStatus = status;
            DefaultSocket socket = new DefaultSocket(s);
            read(socket.getInputStream());
            socket.getOutputStream().write(
                FakeSession.packet(1, login(LOGIN_FLAGS, 45)));
            Object[] p = read(socket.getInputStream());
            assertEquals(2, p[0]);
            assertEquals(status, okStatus((byte[]) p[1]));
            assertEquals(Arrays.asList("open " + (LOGIN_FLAGS & OFFERED) + " 45",
                                       "command 11"),
                         s.calls.subList(0, 2));
            assertArrayEquals(new byte[] { 0x0e }, s.commands.get(0));
        }
    }

    @Test public void firstSetIsAnswered() throws IOException {
        FakeSession s = new FakeSession();
        s.pingStatus = 0;
        DefaultSocket socket = loggedIn(s);
        socket.getOutputStream().write(FakeSession.packet(0, query(
            "set autocommit=1, sql_mode = concat(@@sql_mode,',STRICT_TRANS_TABLES')")));
        Object[] p = read(socket.getInputStream());
        assertEquals(1, p[0]);
        assertEquals(0, okStatus((byte[]) p[1]));
        assertEquals(1, s.commands.size());       // only the ping
        socket.getOutputStream().write(FakeSession.packet(0, query("SET @a=1")));
        read(socket.getInputStream());
        assertEquals(2, s.commands.size());
        assertArrayEquals(query("SET @a=1"), s.commands.get(1));
    }

    @Test public void firstOtherCommandRuns() throws IOException {
        FakeSession s = new FakeSession();
        DefaultSocket socket = loggedIn(s);
        socket.getOutputStream().write(FakeSession.packet(0, query("SELECT 1")));
        read(socket.getInputStream());
        assertArrayEquals(query("SELECT 1"), s.commands.get(1));
    }

    @Test public void quitCloses() throws IOException {
        FakeSession s = new FakeSession();
        DefaultSocket socket = loggedIn(s);
        socket.getOutputStream().write(FakeSession.packet(0, new byte[] { 1 }));
        assertEquals("close 11", s.calls.get(s.calls.size() - 1));
        assertEquals(1, s.commands.size());
    }

    static void writeSplit(OutputStream out, int extra) throws IOException {
        byte[] first = new byte[0xffffff];
        Arrays.fill(first, (byte) 'a');
        first[0] = 3;
        out.write(FakeSession.packet(0, first));
        out.write(FakeSession.packet(1, new byte[extra]));
    }

    @Test public void splitCommandIsJoined() throws IOException {
        FakeSession s = new FakeSession();
        DefaultSocket socket = loggedIn(s);
        writeSplit(socket.getOutputStream(), 10);
        read(socket.getInputStream());
        assertEquals(2, s.commands.size());
        assertEquals(0xffffff + 10, s.commands.get(1).length);
    }

    @Test public void splitCommandReplyNumbering() throws IOException {
        FakeSession s = new FakeSession();
        DefaultSocket socket = loggedIn(s);
        ByteArrayOutputStream reply = new ByteArrayOutputStream();
        reply.write(FakeSession.packet(1, new byte[] { 1 }), 0, 5);
        reply.write(FakeSession.packet(2, FakeSession.ok(2)), 0, 11);
        s.replies.add(reply.toByteArray());
        writeSplit(socket.getOutputStream(), 10);
        assertEquals(2, read(socket.getInputStream())[0]);
        assertEquals(3, read(socket.getInputStream())[0]);
    }

    /* Connector/J reads a batch's replies on a thread of its own, which may
       ask before the reply is there; it waits, as on a real socket */
    @Test public void readOnAnotherThreadWaitsForTheReply() throws Exception {
        FakeSession s = new FakeSession();
        DefaultSocket socket = loggedIn(s);
        Object[][] got = new Object[1][];
        Exception[] failed = new Exception[1];
        Thread reader = new Thread(() -> {
            try {
                got[0] = read(socket.getInputStream());
            } catch (Exception e) {
                failed[0] = e;
            }
        });
        reader.start();
        Thread.sleep(200);
        socket.getOutputStream().write(FakeSession.packet(0, query("SELECT 1")));
        reader.join(5000);
        assertTrue("the reader is done", !reader.isAlive());
        assertEquals(null, failed[0]);
        assertEquals(0, okStatus((byte[]) got[0][1]) & ~2);
    }

    /* On the routine's own thread nothing else could answer: it fails */
    @Test public void readOnOwnThreadWithNothingFails() throws IOException {
        DefaultSocket socket = loggedIn(new FakeSession());
        try {
            socket.getInputStream().read(new byte[4], 0, 4);
            fail("a read with nothing to read");
        } catch (IOException e) {
            assertEquals("a read with nothing to read", e.getMessage());
        }
    }

    /* A command the session couldn't run closes the connection, and isn't
       sent again with the next write */
    @Test public void failedCommandIsNotSentAgain() throws IOException {
        FakeSession s = new FakeSession();
        DefaultSocket socket = loggedIn(s);
        socket.getOutputStream().write(FakeSession.packet(0, query("SET @a= 1")));
        read(socket.getInputStream());
        s.fail = true;
        try {
            socket.getOutputStream().write(FakeSession.packet(0, query("SELECT 1")));
            fail("the command failed");
        } catch (IOException e) {
            assertEquals("the session's command failed", e.getMessage());
        }
        s.fail = false;
        try {
            socket.getOutputStream().write(FakeSession.packet(0, query("SELECT 2")));
            fail("the connection is closed");
        } catch (IOException e) {
            assertEquals("the connection is closed", e.getMessage());
        }
        assertEquals(2, s.commands.size());
        assertArrayEquals(query("SELECT 1"), s.commands.get(1));
    }
}
