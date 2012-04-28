package com.mysql.udf;

import java.io.InputStream;
import java.io.Reader;
import java.sql.Date;
import java.sql.SQLException;
import java.sql.Time;
import java.sql.Timestamp;
import java.util.Calendar;
import java.util.TimeZone;

import com.mysql.jdbc.ConnectionImpl;
import com.mysql.jdbc.ResultSetImpl;
import com.mysql.jdbc.ResultSetRow;

public class NativeRow extends ResultSetRow {

    public void closeOpenStreams() {
    }

    public InputStream getBinaryInputStream(int columnIndex)
        throws SQLException {
        return null;
    }

    public byte[] getColumnValue(int index) throws SQLException {
        return null;
    }

    public Date getDateFast(int columnIndex, ConnectionImpl conn,
        ResultSetImpl rs, Calendar targetCalendar) throws SQLException {
        return null;
    }

    public int getInt(int columnIndex) throws SQLException {
        return 0;
    }

    public long getLong(int columnIndex) throws SQLException {
        return 0;
    }

    public Date getNativeDate(int columnIndex, ConnectionImpl conn,
        ResultSetImpl rs) throws SQLException {
        return null;
    }

    public Object getNativeDateTimeValue(int columnIndex,
        Calendar targetCalendar, int jdbcType, int mysqlType, TimeZone tz,
        boolean rollForward, ConnectionImpl conn, ResultSetImpl rs)
        throws SQLException {
        return null;
    }

    public double getNativeDouble(int columnIndex) throws SQLException {
        return 0;
    }

    public float getNativeFloat(int columnIndex) throws SQLException {
        return 0;
    }

    public int getNativeInt(int columnIndex) throws SQLException {
        return 0;
    }

    public long getNativeLong(int columnIndex) throws SQLException {
        return 0;
    }

    public short getNativeShort(int columnIndex) throws SQLException {
        return 0;
    }

    public Time getNativeTime(int columnIndex, Calendar targetCalendar,
        TimeZone tz, boolean rollForward, ConnectionImpl conn, ResultSetImpl rs)
        throws SQLException {
        return null;
    }

    public Timestamp getNativeTimestamp(int columnIndex,
        Calendar targetCalendar, TimeZone tz, boolean rollForward,
        ConnectionImpl conn, ResultSetImpl rs) throws SQLException {
        return null;
    }

    public Reader getReader(int columnIndex) throws SQLException {
        return null;
    }

    public String getString(int index, String encoding, ConnectionImpl conn)
        throws SQLException {
        return null;
    }

    public Time getTimeFast(int columnIndex, Calendar targetCalendar,
        TimeZone tz, boolean rollForward, ConnectionImpl conn, ResultSetImpl rs)
        throws SQLException {
        return null;
    }

    public Timestamp getTimestampFast(int columnIndex, Calendar targetCalendar,
        TimeZone tz, boolean rollForward, ConnectionImpl conn, ResultSetImpl rs)
        throws SQLException {
        return null;
    }

    public boolean isFloatingPointNumber(int index) throws SQLException {
        return false;
    }

    public boolean isNull(int index) throws SQLException {
        return false;
    }

    public long length(int index) throws SQLException {
        return 0;
    }

    public void setColumnValue(int index, byte[] value) throws SQLException {
    }

}
