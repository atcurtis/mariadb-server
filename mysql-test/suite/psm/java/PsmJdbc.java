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
}
