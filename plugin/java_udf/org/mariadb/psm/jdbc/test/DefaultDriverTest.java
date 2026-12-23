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

import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertFalse;
import static org.junit.Assert.assertTrue;
import static org.junit.Assert.fail;

import java.sql.SQLException;
import java.util.Properties;

import org.junit.Test;
import org.mariadb.psm.jdbc.DefaultDriver;

public class DefaultDriverTest {
    static final String URL = "jdbc:default:connection";

    static Properties props(String... kv) {
        Properties p = new Properties();
        for (int i = 0; i < kv.length; i += 2)
            p.setProperty(kv[i], kv[i + 1]);
        return p;
    }

    static void refused(String url, Properties given) {
        try {
            DefaultDriver.connectProperties(url, given, 2);
            fail("sessionVariables taken");
        } catch (SQLException e) {
            assertEquals("sessionVariables would change the caller's session: "
                         + "use SET instead", e.getMessage());
        }
    }

    @Test public void sessionVariablesRefused() {
        refused(URL, props("sessionVariables", "a=1"));
        refused(URL, props("SESSIONVARIABLES", "a=1"));
        refused(URL + "?sessionVariables=a=1", new Properties());
    }

    static void elsewhere(String url, Properties given, String name) {
        try {
            DefaultDriver.connectProperties(url, given, 2);
            fail(name + " taken");
        } catch (SQLException e) {
            assertEquals(name + " would connect elsewhere than the caller's "
                         + "session", e.getMessage());
        }
    }

    /* Connector/J takes these over our socket, or connects on threads of
       its own, which the session refuses */
    @Test public void optionsThatLeaveTheSessionRefused() {
        elsewhere(URL + "?localSocket=/tmp/s", new Properties(), "localSocket");
        elsewhere(URL, props("pipe", "p"), "pipe");
        elsewhere(URL + "?pool=true", new Properties(), "pool");
        elsewhere(URL, props("POOL", "true"), "pool");
    }

    @Test public void autocommitIsTheSessions() throws SQLException {
        int[][] cases = { { 0, 0 }, { 1, 0 }, { 2, 1 }, { 3, 1 } };
        for (int[] c : cases) {
            Properties p = DefaultDriver.connectProperties(
                URL, props("autocommit", "true"), c[0]);
            assertEquals(c[1] == 1 ? "true" : "false",
                         p.getProperty("autocommit"));
        }
    }

    @Test public void theSocketIsOurs() throws SQLException {
        Properties p = DefaultDriver.connectProperties(
            URL, props("socketFactory", "x.Y"), 2);
        assertEquals("org.mariadb.psm.jdbc.DefaultSocketFactory",
                     p.getProperty("socketFactory"));
    }

    @Test public void urlOptions() throws SQLException {
        Properties p = DefaultDriver.connectProperties(
            URL + "?useServerPrepStmts=true&connectTimeout=5",
            props("connectTimeout", "9"), 2);
        assertEquals("true", p.getProperty("useServerPrepStmts"));
        assertEquals("9", p.getProperty("connectTimeout"));
    }

    @Test public void acceptsOnlyItsUrl() throws SQLException {
        DefaultDriver d = new DefaultDriver();
        assertTrue(d.acceptsURL(URL));
        assertTrue(d.acceptsURL(URL + "?useServerPrepStmts=true"));
        assertFalse(d.acceptsURL("jdbc:mariadb://x/"));
        assertFalse(d.acceptsURL(URL + "x"));
        assertFalse(d.acceptsURL(null));
    }
}
