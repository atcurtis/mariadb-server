import java.sql.Connection;
import java.sql.DriverManager;
import java.sql.PreparedStatement;
import java.sql.ResultSet;
import java.sql.SQLException;
import java.sql.Statement;

/* SQL in the caller's session, through jdbc:default:connection */

public class PsmJdbc {
    static final String URL = "jdbc:default:connection";

    static String first(Connection c, String query) throws SQLException {
        try (Statement s = c.createStatement();
             ResultSet r = s.executeQuery(query)) {
            r.next();
            return r.getString(1);
        }
    }

    /* The caller's connection and its database */
    public static String same() throws SQLException {
        try (Connection c = DriverManager.getConnection(URL)) {
            return first(c, "SELECT CONCAT(CONNECTION_ID() = @caller, ':', DATABASE())");
        }
    }

    /* Only the thread the routine was called on may use the session */
    public static String otherThread() throws Exception {
        final String[] result = new String[1];
        Thread t = new Thread(() -> {
            try (Connection c = DriverManager.getConnection(URL)) {
                result[0] = "connected";
            } catch (SQLException e) {
                result[0] = "refused: " + e.getMessage();
            }
        });
        t.start();
        t.join();
        return result[0];
    }

    /* Connector/J's options in the URL */
    public static String withOptions(String url) throws SQLException {
        try (Connection c = DriverManager.getConnection(url)) {
            return "connected: " + first(c, "SELECT CONNECTION_ID() = @caller");
        }
    }

    /* A row into t1 */
    public static void insertProc(long value) throws SQLException {
        try (Connection c = DriverManager.getConnection(URL);
             PreparedStatement p = c.prepareStatement("INSERT INTO t1 VALUES (?)")) {
            p.setLong(1, value);
            p.executeUpdate();
        }
    }

    /* Rows of t1, @@autocommit, @@in_transaction, and getAutoCommit() */
    public static void rows(String[] r) throws SQLException {
        try (Connection c = DriverManager.getConnection(URL)) {
            r[0] = first(c, "SELECT CONCAT(COUNT(*), ':', @@autocommit, ':', "
                         + "@@in_transaction) FROM t1")
                + ":" + c.getAutoCommit();
        }
    }

    /* The routine's own SET, which isn't Connector/J's first statement */
    public static void setVariable() throws SQLException {
        try (Connection c = DriverManager.getConnection(URL);
             Statement s = c.createStatement()) {
            s.execute("SET @from_java= 'set by the routine'");
        }
    }

    /* Two rows from a statement the server prepares */
    public static void insertServerPrepared(long value) throws SQLException {
        try (Connection c = DriverManager.getConnection(
                 URL + "?useServerPrepStmts=true");
             PreparedStatement p = c.prepareStatement("INSERT INTO t1 VALUES (?)")) {
            p.setLong(1, value);
            p.executeUpdate();
            p.setLong(1, value + 1);
            p.executeUpdate();
        }
    }

    /* The text into t2 with a parameter, and back with a query */
    public static void text(String[] r) throws SQLException {
        try (Connection c = DriverManager.getConnection(URL)) {
            try (PreparedStatement p = c.prepareStatement(
                     "INSERT INTO t2 VALUES (?)")) {
                p.setString(1, r[0]);
                p.executeUpdate();
            }
            r[0] = first(c, "SELECT s FROM t2");
        }
    }

    /* Two connections open together, each the caller's */
    public static String twoAtOnce() throws SQLException {
        try (Connection a = DriverManager.getConnection(URL);
             Connection b = DriverManager.getConnection(URL)) {
            return first(a, "SELECT CONNECTION_ID() = @caller") + ":"
                + first(b, "SELECT CONNECTION_ID() = @caller");
        }
    }

    /* Connect, read the caller's uncommitted row, close */
    public static void closeInTransaction(String[] r) throws SQLException {
        Connection c = DriverManager.getConnection(URL);
        r[0] = first(c, "SELECT COUNT(*) FROM t1");
        c.close();
    }
}
