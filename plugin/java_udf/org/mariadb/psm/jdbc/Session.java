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

/*
  The caller's session as the routine running on this thread has it, through
  the psm context: NativeSession in the plugin, another in the unit tests
*/
public interface Session {
    /* CONNECTION_ID() of the session, -1 if no routine may run SQL here */
    long connectionId();
    /* The version for the greeting, "5.5.5-" and the server's */
    String version();
    /* Its SERVER_STATUS_xxx flags now, -1 if no routine may run SQL here */
    int status();
    /* A connection to it: CLIENT_xxx flags and collation; -1 if refused */
    long open(long clientFlags, int collation);
    /* One command without its header; the reply with its headers, or null */
    byte[] command(long sql, byte[] packet);
    void close(long sql);
}
