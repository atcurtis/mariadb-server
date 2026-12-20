package com.mysql.udf.util;

import java.math.BigDecimal;
import java.sql.Date;
import java.sql.ResultSetMetaData;
import java.sql.SQLException;
import java.sql.Time;
import java.sql.Timestamp;
import java.sql.Types;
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
        return toText(val);
    }

    public String getString(String columnName) throws SQLException {
        Object val = getObject(columnName);
        return toText(val);
    }

    private static String toText(Object val) throws SQLException {
        if (val != null && val.getClass().isArray()) {
            throw new SQLException("A value has a class which is not text: "
                    + val.getClass().getTypeName());
        }
        return val == null ? null : val.toString();
    }

    public ResultSetMetaData getMetaData() throws SQLException {
        return metaData;
    }

    class MetaData extends ThrowingResultSetMetaData {
        /** The type which has room for all values of the column. */
        public int getColumnType(int columnIndex) {
            int type = Types.NULL;
            for (Iterator it = rows.iterator(); it.hasNext();) {
                Object value = ((Object[]) it.next())[columnIndex - 1];
                if (value != null) {
                    int thisType = typeOf(value);
                    if (type != Types.NULL && type != thisType) {
                        return Types.VARCHAR;
                    }
                    type = thisType;
                }
            }
            return type == Types.NULL ? Types.VARCHAR : type;
        }

        private int typeOf(Object value) {
            if (value instanceof Long || value instanceof Integer
                    || value instanceof Short || value instanceof Byte) {
                return Types.BIGINT;
            }
            if (value instanceof Double || value instanceof Float) {
                return Types.DOUBLE;
            }
            if (value instanceof BigDecimal) {
                return Types.DECIMAL;
            }
            if (value instanceof Boolean) {
                return Types.BOOLEAN;
            }
            if (value instanceof byte[]) {
                return Types.VARBINARY;
            }
            if (value instanceof Timestamp) {
                return Types.TIMESTAMP;
            }
            if (value instanceof Date) {
                return Types.DATE;
            }
            if (value instanceof Time) {
                return Types.TIME;
            }
            return Types.VARCHAR;
        }

        public boolean isSigned(int columnIndex) {
            return true;
        }

        /** Digits of the numbers, before and after the decimal point. */
        public int getPrecision(int columnIndex) {
            int digits = 1;
            for (Iterator it = rows.iterator(); it.hasNext();) {
                Object value = ((Object[]) it.next())[columnIndex - 1];
                if (value instanceof BigDecimal) {
                    BigDecimal number = (BigDecimal) value;
                    digits = Math.max(digits, number.precision() - number.scale());
                }
            }
            return digits + getScale(columnIndex);
        }

        /** Digits after the decimal point, or of the parts of a second. */
        public int getScale(int columnIndex) {
            int scale = 0;
            for (Iterator it = rows.iterator(); it.hasNext();) {
                Object value = ((Object[]) it.next())[columnIndex - 1];
                if (value instanceof BigDecimal) {
                    scale = Math.max(scale, ((BigDecimal) value).scale());
                } else if (value instanceof Timestamp
                        && ((Timestamp) value).getNanos() != 0) {
                    scale = 6;
                }
            }
            return scale;
        }

        public int getColumnCount() {
            return columns.size();
        }

        public String getColumnLabel(int columnIndex) {
            Object title = columns.get(columnIndex - 1);
            return title == null ? null : title.toString();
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
