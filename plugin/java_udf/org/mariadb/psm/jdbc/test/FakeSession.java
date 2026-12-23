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

import java.io.ByteArrayOutputStream;
import java.util.ArrayDeque;
import java.util.ArrayList;
import java.util.Deque;
import java.util.List;

import org.mariadb.psm.jdbc.Session;

/* A session that writes down what it is asked and answers from a script */
public class FakeSession implements Session {
    public long id = 7;
    public String version = "5.5.5-12.3.5-MariaDB-test";
    public int status = 2;
    public int pingStatus = 2;
    public final List<String> calls = new ArrayList<>();
    public final List<byte[]> commands = new ArrayList<>();
    /* Replies for the commands other than the ping, with their headers */
    public final Deque<byte[]> replies = new ArrayDeque<>();

    public long connectionId() { return id; }
    public String version() { return version; }
    public int status() { return status; }

    public long open(long clientFlags, int collation) {
        calls.add("open " + clientFlags + " " + collation);
        return 11;
    }

    /* Commands fail as when the session can't run them */
    public boolean fail;

    public byte[] command(long sql, byte[] packet) {
        calls.add("command " + sql);
        commands.add(packet);
        if (fail)
            return null;
        if (packet.length == 1 && packet[0] == 0x0e)
            return packet(1, ok(pingStatus));
        byte[] reply = replies.poll();
        return reply != null ? reply : packet(1, ok(status));
    }

    public void close(long sql) { calls.add("close " + sql); }

    public static byte[] ok(int status) {
        return new byte[] { 0, 0, 0, (byte) status, (byte) (status >> 8), 0, 0 };
    }

    public static byte[] packet(int seq, byte[] body) {
        ByteArrayOutputStream b = new ByteArrayOutputStream();
        b.write(body.length);
        b.write(body.length >> 8);
        b.write(body.length >> 16);
        b.write(seq);
        b.write(body, 0, body.length);
        return b.toByteArray();
    }
}
