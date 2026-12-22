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
  The session through the plugin's natives, which reach the psm context of
  the routine that runs on the calling thread (jdbc_natives.cc)
*/
public final class NativeSession implements Session {
    public static final NativeSession INSTANCE = new NativeSession();

    private NativeSession() {}

    public native long connectionId();
    public native String version();
    public native int status();
    public native long open(long clientFlags, int collation);
    public native byte[] command(long sql, byte[] packet);
    public native void close(long sql);
}
