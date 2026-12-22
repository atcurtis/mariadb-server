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

import java.sql.Connection;
import java.sql.Driver;
import java.sql.DriverManager;
import java.sql.DriverPropertyInfo;
import java.sql.SQLException;
import java.sql.SQLFeatureNotSupportedException;
import java.util.Properties;
import java.util.logging.Logger;

/*
  jdbc:default:connection, the caller's session, for a routine: MariaDB
  Connector/J over a DefaultSocket. Connector/J is loaded by name when the
  routine first connects, so it is needed only then.
*/
public final class DefaultDriver implements Driver {
    static final String URL = "jdbc:default:connection";
    static final String CONNECTOR_J = "org.mariadb.jdbc.Driver";
    static final int SERVER_STATUS_AUTOCOMMIT = 2;

    private static boolean registered;
    private static Driver connectorJ;

    static {
        try {
            register();
        } catch (SQLException e) {
            throw new ExceptionInInitializerError(e);
        }
    }

    public DefaultDriver() {}

    /* With DriverManager, once: from the service file or the plugin */
    public static synchronized void register() throws SQLException {
        if (!registered) {
            DriverManager.registerDriver(new DefaultDriver());
            registered = true;
        }
    }

    @Override public boolean acceptsURL(String url) {
        return url != null && (url.equals(URL) || url.startsWith(URL + "?"));
    }

    /*
      What Connector/J is given: the URL's options, then the properties,
      which win; never sessionVariables, which would go into the SET at
      connect that isn't run, nor localSocket, pipe or pool, which take
      Connector/J elsewhere than our socket (pool connects on threads of
      its own, which the session refuses); our socket; and autocommit as the
      session has
      it, so that Connector/J doesn't try to change it
    */
    private static final String[] ELSEWHERE = { "localSocket", "pipe", "pool" };

    public static Properties connectProperties(String url, Properties given,
                                               int status)
            throws SQLException {
        Properties p = new Properties();
        int query = url.indexOf('?');
        if (query >= 0) {
            for (String option : url.substring(query + 1).split("&")) {
                if (option.isEmpty())
                    continue;
                int eq = option.indexOf('=');
                if (eq < 0)
                    p.setProperty(option, "");
                else
                    p.setProperty(option.substring(0, eq),
                                  option.substring(eq + 1));
            }
        }
        if (given != null)
            for (String name : given.stringPropertyNames())
                p.setProperty(name, given.getProperty(name));
        for (String name : p.stringPropertyNames()) {
            if (name.equalsIgnoreCase("sessionVariables"))
                throw new SQLException("sessionVariables would change the "
                                       + "caller's session: use SET instead");
            for (String elsewhere : ELSEWHERE)
                if (name.equalsIgnoreCase(elsewhere))
                    throw new SQLException(elsewhere + " would connect "
                                           + "elsewhere than the caller's "
                                           + "session");
        }
        p.setProperty("socketFactory", DefaultSocketFactory.class.getName());
        p.setProperty("autocommit",
                      (status & SERVER_STATUS_AUTOCOMMIT) != 0 ? "true"
                                                               : "false");
        return p;
    }

    private static synchronized Driver connectorJ() throws SQLException {
        if (connectorJ == null) {
            try {
                connectorJ = (Driver) Class.forName(
                    CONNECTOR_J, true, DefaultDriver.class.getClassLoader())
                    .getDeclaredConstructor().newInstance();
            } catch (ReflectiveOperationException | LinkageError e) {
                throw new SQLException("MariaDB Connector/J (" + CONNECTOR_J
                                       + ") is not on the class path", e);
            }
        }
        return connectorJ;
    }

    @Override public Connection connect(String url, Properties info)
            throws SQLException {
        if (!acceptsURL(url))
            return null;
        int status = NativeSession.INSTANCE.status();
        if (status < 0)
            throw new SQLException("this routine may not run SQL");
        Properties p = connectProperties(url, info, status);
        return connectorJ().connect("jdbc:mariadb://localhost/", p);
    }

    @Override public DriverPropertyInfo[] getPropertyInfo(String url,
                                                          Properties info) {
        return new DriverPropertyInfo[0];
    }

    @Override public int getMajorVersion() { return 1; }
    @Override public int getMinorVersion() { return 0; }
    @Override public boolean jdbcCompliant() { return false; }

    @Override public Logger getParentLogger()
            throws SQLFeatureNotSupportedException {
        throw new SQLFeatureNotSupportedException();
    }
}
