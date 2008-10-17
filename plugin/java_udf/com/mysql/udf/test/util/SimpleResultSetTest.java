package com.mysql.udf.test.util;

import java.sql.ResultSetMetaData;
import java.sql.SQLException;

import junit.framework.TestCase;

import com.mysql.udf.util.SimpleResultSet;

public class SimpleResultSetTest extends TestCase {
    public void testOurUsage() throws SQLException {
        String[] columNames = new String[] { "a", "b", "c" };
        SimpleResultSet rs = new SimpleResultSet(columNames);
        rs.addRow(new Object[] { "foo", "bar", "baz" });
        rs.addRow(new Object[] { "golly", "gee", "whiz" });

        final ResultSetMetaData metaData = rs.getMetaData();
        int colcount = metaData.getColumnCount();
        for (int i = 1; i <= colcount; i++) {
            String name = metaData.getColumnLabel(i);
            assertEquals(columNames[i - 1], name);
            int expectedWidth;
            switch (i) {
            case 1:
                expectedWidth = 5;
                break;
            case 2:
                expectedWidth = 3;
                break;
            case 3:
                expectedWidth = 4;
                break;
            default:
                throw new RuntimeException("?!");
            }
            int width = metaData.getColumnDisplaySize(i);
            assertEquals(expectedWidth, width);
        }

        String[][] resultMatrix = new String[2][3];

        for (int j = 0; rs.next(); j++) {
            for (int i = 1; i <= colcount; i++) {
                resultMatrix[j][i - 1] = rs.getString(i);
            }
        }

        assertEquals("foo", resultMatrix[0][0]);
        assertEquals("bar", resultMatrix[0][1]);
        assertEquals("baz", resultMatrix[0][2]);
        assertEquals("golly", resultMatrix[1][0]);
        assertEquals("gee", resultMatrix[1][1]);
        assertEquals("whiz", resultMatrix[1][2]);
    }
}
