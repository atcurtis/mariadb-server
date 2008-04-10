package com.mysql.udf;

import java.sql.SQLException;

import com.mysql.jdbc.Field;
import com.mysql.jdbc.ResultSetImpl;
import com.mysql.jdbc.ResultSetInternalMethods;
import com.mysql.jdbc.ResultSetRow;
import com.mysql.jdbc.RowData;

public class NativeRowData implements RowData {

    public void addRow(ResultSetRow row) throws SQLException {
    }

    public void afterLast() throws SQLException {
    }

    public void beforeFirst() throws SQLException {
    }

    public void beforeLast() throws SQLException {
    }

    public void close() throws SQLException {
    }

    public ResultSetRow getAt(int index) throws SQLException {
        return null;
    }

    public int getCurrentRowNumber() throws SQLException {
        return 0; // do we need to maintain this in java? or will row tell.
    }

    public ResultSetInternalMethods getOwner() {
        return null;
    }

    public boolean hasNext() throws SQLException {
        return false;
    }

    public boolean isAfterLast() throws SQLException {
        return false;
    }

    public boolean isBeforeFirst() throws SQLException {
        return false;
    }

    public boolean isDynamic() throws SQLException {
        return false;
    }

    public boolean isEmpty() throws SQLException {
        return false;
    }

    public boolean isFirst() throws SQLException {
        return false;
    }

    public boolean isLast() throws SQLException {
        return false;
    }

    public void moveRowRelative(int rows) throws SQLException {
    }

    public ResultSetRow next() throws SQLException {
        return null;
    }

    public void removeRow(int index) throws SQLException {
    }

    public void setCurrentRow(int rowNumber) throws SQLException {
    }

    public void setMetadata(Field[] metadata) {
    }

    public void setOwner(ResultSetImpl rs) {
    }

    public int size() throws SQLException {
        return 0;
    }

    public boolean wasEmpty() {
        return false;
    }

}
