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

import java.io.IOException;
import java.net.InetAddress;
import java.net.Socket;

import javax.net.SocketFactory;

/* Connector/J's socketFactory: every socket goes to the caller's session */
public class DefaultSocketFactory extends SocketFactory {
    public DefaultSocketFactory() {}

    @Override public Socket createSocket() throws IOException {
        return new DefaultSocket(NativeSession.INSTANCE);
    }

    @Override public Socket createSocket(String host, int port)
            throws IOException {
        return createSocket();
    }

    @Override public Socket createSocket(String host, int port,
                                         InetAddress localHost, int localPort)
            throws IOException {
        return createSocket();
    }

    @Override public Socket createSocket(InetAddress host, int port)
            throws IOException {
        return createSocket();
    }

    @Override public Socket createSocket(InetAddress address, int port,
                                         InetAddress localAddress,
                                         int localPort) throws IOException {
        return createSocket();
    }
}
