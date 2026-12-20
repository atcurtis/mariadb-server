import com.mysql.udf.util.SimpleResultSet;
import com.mysql.udf.util.ThrowingResultSet;
import com.mysql.udf.util.ThrowingResultSetMetaData;
import java.math.BigDecimal;
import java.sql.ResultSet;
import java.sql.ResultSetMetaData;
import java.sql.SQLException;
import java.sql.Types;

/* Result sets */

public class PsmRows {
    private static SimpleResultSet make(Object... columnsAndRows) {
        SimpleResultSet rs = new SimpleResultSet((String[]) columnsAndRows[0]);
        for (int i = 1; i < columnsAndRows.length; i++) rs.addRow((Object[]) columnsAndRows[i]);
        return rs;
    }

    public static ResultSet types() {
        return make(
            new String[] { "i", "l", "d", "dec", "b", "s", "bytes", "mixed", "nothing", "ts", "date", "\u20ac" },
            new Object[] { 1, Long.MIN_VALUE, 0.5, new BigDecimal("1.5"), true, "text", new byte[] { 65, 66 }, 1, null,
                java.sql.Timestamp.valueOf("2026-12-20 01:02:03.5"), java.sql.Date.valueOf("2026-12-20"), "\ud83d\ude00" },
            new Object[] { null, null, null, null, null, null, null, null, null, null, null, null },
            new Object[] { (byte) 2, 3, 1.5f, new BigDecimal("-1234.25"), false, "longer text", new byte[0], "two", null,
                java.sql.Timestamp.valueOf("2026-12-20 01:02:03"), java.sql.Date.valueOf("2026-12-21"), "" });
    }

    public static ResultSet empty() { return make((Object) new String[] { "a", "b" }); }
    public static ResultSet none() { return null; }
    public static ResultSet noColumns() { return make((Object) new String[0]); }

    public static ResultSet noTitle() { return make(new String[] { null, "b" }, new Object[] { 1, 2 }); }
    public static ResultSet array() { return make(new String[] { "a" }, new Object[] { new int[] { 1 } }); }

    public static ResultSet rows(int count) { return new Rows(count, -1); }
    public static ResultSet fail(int count) { return new Rows(count, count / 2); }
    public static ResultSet outOfRange() {
        return make(new String[] { "a", "b" }, new Object[] { 1, "x" }, new Object[] { 99999999999L, "y" });
    }
    public static ResultSet names() {
        return make(new String[] { "b", "a" }, new Object[] { "text", 1 }, new Object[] { "more", 2 });
    }
    public static ResultSet endless() { return new Rows(Integer.MAX_VALUE, -1); }

    // As a JDBC driver would do it: the rows are made one after the other
    public static int closed;
    public static int isClosed() { return closed; }

    static class Rows extends ThrowingResultSet {
        final int count, failAt;
        int n;
        Rows(int count, int failAt) { this.count = count; this.failAt = failAt; }
        public boolean next() throws SQLException {
            if (n == failAt) throw new SQLException("failed after " + n);
            return n++ < count;
        }
        public Object getObject(int i) { return i == 1 ? (Object) n : "row " + n; }
        public String getString(int i) { return getObject(i).toString(); }
        public void close() { closed++; }
        public ResultSetMetaData getMetaData() {
            return new ThrowingResultSetMetaData() {
                public int getColumnCount() { return 2; }
                public String getColumnLabel(int i) { return i == 1 ? "a" : "b"; }
                public int getColumnDisplaySize(int i) { return 20; }
                public int getColumnType(int i) { return i == 1 ? Types.INTEGER : Types.VARCHAR; }
                public boolean isSigned(int i) { return true; }
                public int getPrecision(int i) { return 0; }
                public int getScale(int i) { return 0; }
            };
        }
    }

    // Written for 5.5, when only these methods were used
    public static ResultSet old() {
        return new Rows(2, -1) {
            public Object getObject(int i) { return null; }
            public String getString(int i) { return "old " + n; }
            public ResultSetMetaData getMetaData() {
                return new ThrowingResultSetMetaData() {
                    public int getColumnCount() { return 1; }
                    public String getColumnLabel(int i) { return "a"; }
                    public int getColumnDisplaySize(int i) { return 10; }
                };
            }
        };
    }

    // Each type of a driver
    public static ResultSet driver(int type, int precision, int scale, boolean signed, String value) {
        return new Rows(1, -1) {
            public Object getObject(int i) {
                return type == Types.DECIMAL ? (Object) new BigDecimal(value)
                    : type == Types.BIGINT ? (Object) new java.math.BigInteger(value)
                    : type == Types.TIMESTAMP ? java.sql.Timestamp.valueOf(value)
                    : type == Types.VARBINARY ? value.getBytes() : value;
            }
            public ResultSetMetaData getMetaData() {
                return new ThrowingResultSetMetaData() {
                    public int getColumnCount() { return 1; }
                    public String getColumnLabel(int i) { return "a"; }
                    public int getColumnDisplaySize(int i) { return 30; }
                    public int getColumnType(int i) { return type; }
                    public boolean isSigned(int i) { return signed; }
                    public int getPrecision(int i) { return precision; }
                    public int getScale(int i) { return scale; }
                };
            }
        };
    }
}
