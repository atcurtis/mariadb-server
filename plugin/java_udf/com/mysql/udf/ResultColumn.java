package com.mysql.udf;

import java.sql.Blob;
import java.sql.Clob;
import java.sql.ResultSet;
import java.sql.ResultSetMetaData;
import java.sql.SQLException;
import java.sql.Types;

/** A column of a result set, as the server wants it described. */
class ResultColumn {
    /* Of enum_field_types */
    private static final int TINY = 1, SHORT = 2, LONG = 3, FLOAT = 4,
            DOUBLE = 5, LONGLONG = 8, DATE = 10, TIME = 11, DATETIME = 12,
            DECIMAL = 246, LONG_BLOB = 251, STRING = 254;

    /* MYSQL_PSM_UNSIGNED */
    private static final int UNSIGNED = 0x100;

    private static final int MAX_DECIMAL_PRECISION = 65, MAX_DECIMAL_SCALE = 38;

    final String label;

    int type = STRING;

    int width;

    int precision;

    private ResultColumn(ResultSetMetaData metaData, int column)
            throws SQLException {
        String title = metaData.getColumnLabel(column);
        label = title == null ? "" : title;

        int sqlType;
        try {
            sqlType = metaData.getColumnType(column);
        } catch (SQLException e) {
            /* A class of the routine does not need to have it */
            sqlType = Types.VARCHAR;
        }

        switch (sqlType) {
        case Types.BOOLEAN:
            type = TINY;
            break;
        case Types.TINYINT:
            setInteger(TINY, metaData, column);
            break;
        case Types.SMALLINT:
            setInteger(SHORT, metaData, column);
            break;
        case Types.INTEGER:
            setInteger(LONG, metaData, column);
            break;
        case Types.BIGINT:
            setInteger(LONGLONG, metaData, column);
            break;
        case Types.REAL:
            type = FLOAT;
            break;
        case Types.FLOAT:
        case Types.DOUBLE:
            type = DOUBLE;
            break;
        case Types.NUMERIC:
        case Types.DECIMAL:
            int digits = metaData.getPrecision(column);
            int scale = metaData.getScale(column);
            if (digits > 0 && digits <= MAX_DECIMAL_PRECISION && scale >= 0
                    && scale <= MAX_DECIMAL_SCALE && scale <= digits) {
                type = DECIMAL;
                width = digits;
                precision = scale;
            }
            break;
        case Types.DATE:
            type = DATE;
            break;
        case Types.TIME:
            setTime(TIME, metaData, column);
            break;
        case Types.TIMESTAMP:
            setTime(DATETIME, metaData, column);
            break;
        case Types.BINARY:
        case Types.VARBINARY:
        case Types.LONGVARBINARY:
        case Types.BLOB:
            type = LONG_BLOB;
            break;
        default:
            break;
        }
        if (type == STRING) {
            width = Math.max(metaData.getColumnDisplaySize(column), 0);
        }
    }

    private void setInteger(int mysqlType, ResultSetMetaData metaData,
            int column) throws SQLException {
        type = metaData.isSigned(column) ? mysqlType : mysqlType | UNSIGNED;
    }

    private void setTime(int mysqlType, ResultSetMetaData metaData, int column)
            throws SQLException {
        type = mysqlType;
        precision = Math.max(0, Math.min(metaData.getScale(column), 6));
    }

    static ResultColumn[] get(ResultSetMetaData metaData) throws SQLException {
        ResultColumn[] columns = new ResultColumn[metaData.getColumnCount()];
        for (int i = 0; i < columns.length; i++) {
            columns[i] = new ResultColumn(metaData, i + 1);
        }
        return columns;
    }

    Object getValue(ResultSet rs, int column) throws SQLException {
        if (type == STRING) {
            return rs.getString(column);
        }
        Object value = rs.getObject(column);
        if (value instanceof Blob) {
            Blob blob = (Blob) value;
            return blob.getBytes(1, (int) blob.length());
        }
        if (value instanceof Clob) {
            Clob clob = (Clob) value;
            return clob.getSubString(1, (int) clob.length());
        }
        return value;
    }
}
