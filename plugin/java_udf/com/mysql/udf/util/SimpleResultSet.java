package com.mysql.udf.util;

import java.sql.ResultSetMetaData;
import java.sql.SQLException;
import java.util.Arrays;
import java.util.Iterator;
import java.util.LinkedList;
import java.util.List;

public class SimpleResultSet extends ThrowingResultSet {
    private List columns;
    private MetaData metaData;
    private List rows;
    private Iterator currentIterator;
    private Object[] currentRow;
    private String tostring;

    public SimpleResultSet(String[] columns) {
        if (columns == null) {
            throw new IllegalArgumentException("null");
        }
        this.columns = Arrays.asList(columns);
        this.metaData = new MetaData();
        this.rows = new LinkedList();
    }

    public void addRow(Object[] row) {
        if (row == null) {
            throw new IllegalArgumentException("null");
        }
        if (row.length != columns.size()) {
            throw new IllegalArgumentException("expected row length of "
                    + columns.size() + " but was " + row.length + ".");
        }
        rows.add(row);
        tostring = null;
    }

    private Object currentRowValue(int index) {
        if (currentRow == null) {
            throw new IllegalStateException();
        }
        if (index < 0 || index >= currentRow.length) {
            String msg = "adjusted index of " + index + " not between 0 and "
                    + (currentRow.length - 1);
            throw new IllegalArgumentException(msg);
        }
        return currentRow[index];
    }

    private int nameToIndex(String columnName) {
        int columnIndex = -1;
        for (int i = 0; columnIndex < 0 && i < columns.size(); i++) {
            String column = columns.get(i).toString();
            if (column.equalsIgnoreCase(columnName)) {
                columnIndex = i;
            }
        }
        if (columnIndex < 0) {
            String msg = columnName + " not in: "
                    + Misc.collectionToString(columns);
            throw new IllegalArgumentException(msg);
        }
        return columnIndex;
    }

    // -----------------

    public boolean next() throws SQLException {
        if (currentIterator == null) {
            currentIterator = rows.iterator();
        }
        if (currentIterator.hasNext()) {
            currentRow = (Object[]) currentIterator.next();
        } else {
            currentRow = null;
        }
        return currentRow != null;
    }

    public void close() {
        currentIterator = null;
        currentRow = null;
    }

    public Object getObject(int columnIndex) throws SQLException {
        return currentRowValue(columnIndex - 1);
    }

    public Object getObject(String columnName) throws SQLException {
        return currentRowValue(nameToIndex(columnName));
    }

    public String getString(int columnIndex) throws SQLException {
        Object val = getObject(columnIndex);
        return val == null ? null : val.toString();
    }

    public String getString(String columnName) throws SQLException {
        Object val = getObject(columnName);
        return val == null ? null : val.toString();
    }

    public ResultSetMetaData getMetaData() throws SQLException {
        return metaData;
    }

    class MetaData extends ThrowingResultSetMetaData {
        public int getColumnCount() {
            return columns.size();
        }

        public String getColumnLabel(int columnIndex) {
            return columns.get(columnIndex - 1).toString();
        }

        public int getColumnDisplaySize(int columnIndex) throws SQLException {
            int size = 0;
            for (Iterator it = rows.iterator(); it.hasNext();) {
                Object[] row = (Object[]) it.next();
                Object colVal = row[columnIndex - 1];
                int thisRowSize;
                if (colVal == null) {
                    thisRowSize = ("" + null).length();
                } else {
                    thisRowSize = colVal.toString().length();
                }
                if (size < thisRowSize) {
                    size = thisRowSize;
                }
            }
            return size;
        }
    }

    public String toString() {
        if (tostring == null) {
            StringBuffer buf = new StringBuffer();
            buf.append("Columns: ").append(Misc.collectionToString(columns));
            buf.append("\n");
            buf.append("Rows: \n");
            for (Iterator it = rows.iterator(); it.hasNext();) {
                buf.append(Misc.arrayToString((Object[]) it.next()));
                buf.append("\n");
            }
            tostring = buf.toString();
        }
        return tostring;
    }
}
