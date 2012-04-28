package com.mysql.udf.util;

import java.sql.ResultSetMetaData;
import java.sql.SQLException;


public class ThrowingResultSetMetaData implements ResultSetMetaData {

    public boolean isWrapperFor(Class<?> iface) throws SQLException {
        throw new NotImplementedException(iface).asSQL();
    }

    public <T> T unwrap(Class<T> iface) throws SQLException {
        throw new NotImplementedException(iface).asSQL();
    }

    public String getCatalogName(int column) throws SQLException {
        throw new NotImplementedException(new Integer(column)).asSQL();
    }

    public String getColumnClassName(int column) throws SQLException {
        throw new NotImplementedException(new Integer(column)).asSQL();
    }

    public int getColumnCount() throws SQLException {
        throw new NotImplementedException().asSQL();
    }

    public int getColumnDisplaySize(int column) throws SQLException {
        throw new NotImplementedException(new Integer(column)).asSQL();
    }

    public String getColumnLabel(int column) throws SQLException {
        throw new NotImplementedException(new Integer(column)).asSQL();
    }

    public String getColumnName(int column) throws SQLException {
        throw new NotImplementedException(new Integer(column)).asSQL();
    }

    public int getColumnType(int column) throws SQLException {
        throw new NotImplementedException(new Integer(column)).asSQL();
    }

    public String getColumnTypeName(int column) throws SQLException {
        throw new NotImplementedException(new Integer(column)).asSQL();
    }

    public int getPrecision(int column) throws SQLException {
        throw new NotImplementedException(new Integer(column)).asSQL();
    }

    public int getScale(int column) throws SQLException {
        throw new NotImplementedException(new Integer(column)).asSQL();
    }

    public String getSchemaName(int column) throws SQLException {
        throw new NotImplementedException(new Integer(column)).asSQL();
    }

    public String getTableName(int column) throws SQLException {
        throw new NotImplementedException(new Integer(column)).asSQL();
    }

    public boolean isAutoIncrement(int column) throws SQLException {
        throw new NotImplementedException(new Integer(column)).asSQL();
    }

    public boolean isCaseSensitive(int column) throws SQLException {
        throw new NotImplementedException(new Integer(column)).asSQL();
    }

    public boolean isCurrency(int column) throws SQLException {
        throw new NotImplementedException(new Integer(column)).asSQL();
    }

    public boolean isDefinitelyWritable(int column) throws SQLException {
        throw new NotImplementedException(new Integer(column)).asSQL();
    }

    public int isNullable(int column) throws SQLException {
        throw new NotImplementedException(new Integer(column)).asSQL();
    }

    public boolean isReadOnly(int column) throws SQLException {
        throw new NotImplementedException(new Integer(column)).asSQL();
    }

    public boolean isSearchable(int column) throws SQLException {
        throw new NotImplementedException(new Integer(column)).asSQL();
    }

    public boolean isSigned(int column) throws SQLException {
        throw new NotImplementedException(new Integer(column)).asSQL();
    }

    public boolean isWritable(int column) throws SQLException {
        throw new NotImplementedException(new Integer(column)).asSQL();
    }
}
