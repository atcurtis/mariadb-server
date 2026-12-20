package com.mysql.udf;

import java.math.BigDecimal;
import java.sql.ResultSet;
import java.sql.SQLException;

public class NativeUDFCallback implements UDFCallback {

    private final long that;

    public NativeUDFCallback(long ptr) {
        this.that = ptr;
    }

    public long getPointer() {
        return that;
    }

    public int getArgumentCount() {
        int rv = get_argument_count(that);
        // System.err
        // .println("JAVA: NativeUDFCallback.getArgumentCount() = " + rv);
        return rv;
    }

    public int getArgumentType(int argIndex) {
        // System.err.println("JAVA: NativeUDFCallback.getArgumentType");
        return get_argument_type(that, argIndex);
    }

    public boolean isArgumentNull(int argIndex) {
        boolean rv = is_argument_null(that, argIndex);
        // System.err.println("JAVA: NativeUDFCallback.isArgumentNull(" +
        // argIndex + ") = " + rv);
        return rv;
    }

    public void setNullArgument(int idx) {
        // System.err.println("JAVA: NativeUDFCallback.setNullArgument");
        set_null_argument(that, idx);
    }

    public long getLongArgument(int argIndex) {
        // System.err.println("JAVA: NativeUDFCallback.getLongArgument");
        return get_long_argument(that, argIndex);
    }

    public void setLongArgument(int idx, long value) {
        // System.err.println("JAVA: NativeUDFCallback.setLongArgument");
        set_long_argument(that, idx, value);
    }

    public String getStringArgument(int argIndex) {
        // System.err.println("JAVA: NativeUDFCallback.getStringArgument");
        return get_string_argument(that, argIndex);
    }

    public void setStringArgument(int idx, String value) {
        // System.err.println("JAVA: NativeUDFCallback.setStringArgument");
        set_string_argument(that, idx, value);
    }

    public double getDoubleArgument(int argIndex) {
        // System.err.println("JAVA: NativeUDFCallback.getDoubleArgument");
        return get_double_argument(that, argIndex);
    }

    public void setDoubleArgument(int idx, double value) {
        // System.err.println("JAVA: NativeUDFCallback.setDoubleArgument");
        set_double_argument(that, idx, value);
    }

    public boolean isArgumentBinary(int argIndex) {
        return is_argument_binary(that, argIndex);
    }

    public byte[] getBytesArgument(int argIndex) {
        return get_bytes_argument(that, argIndex);
    }

    public void setBytesArgument(int idx, byte[] value) {
        set_bytes_argument(that, idx, value);
    }

    public BigDecimal getBigDecimalArgument(int argIndex) {
        String value = get_string_argument(that, argIndex);
        try {
            return new BigDecimal(value.trim());
        } catch (NumberFormatException e) {
            throw new UDFException("Parameter " + (argIndex + 1) + " is "
                    + value + ", which is not a number");
        }
    }

    public void setBigDecimalArgument(int idx, BigDecimal value) {
        /* Without an exponent, if that does not need a lot of digits */
        boolean plain = Math.abs((long) value.scale()) <= 100;
        set_string_argument(that, idx,
                plain ? value.toPlainString() : value.toString());
    }

    public void storeResultNull() {
        /* A procedure has no result */
        if (is_function(that)) {
            set_null_argument(that, RESULT_INDEX);
        }
    }

    public void storeResultResultSet(ResultSet rs) {
        try {
            ResultColumn[] columns = ResultColumn.get(rs.getMetaData());
            for (ResultColumn column : columns) {
                row_field(that, column.label, column.type, column.width,
                        column.precision);
            }
            while (rs.next()) {
                row_prepare(that);
                for (int i = 0; i < columns.length; i++) {
                    store(i, columns[i].getValue(rs, i + 1));
                }
                row_send(that);
            }
            row_send_eof(that);
        } catch (SQLException e) {
            throw new UDFException(e);
        } finally {
            try {
                rs.close();
            } catch (Exception e) {
                // just log this:
                e.printStackTrace();
            }
        }
    }

    private static native boolean is_function(long that);

    private static native int get_argument_count(long that);

    private static native int get_argument_type(long that, int arg_index);

    private static native boolean is_argument_null(long that, int arg_index);

    private static native void set_null_argument(long that, int idx);

    private static native long get_long_argument(long that, int arg_index);

    private static native void set_long_argument(long that, int idx, long value);

    private static native String get_string_argument(long that, int arg_index);

    private static native void set_string_argument(long that, int idx,
            String value);

    private static native double get_double_argument(long that, int arg_index);

    private static native void set_double_argument(long that, int idx,
            double value);

    private static native boolean is_argument_binary(long that, int arg_index);

    private static native byte[] get_bytes_argument(long that, int arg_index);

    private static native void set_bytes_argument(long that, int idx,
            byte[] value);

    /* The following are for result sets */

    /* this method is called for each column in the result set to be constructed */
    private static native int row_field(long that, String column_name,
            int field_type, int column_width, int precision);

    /* call row_prepare() before filling in the row */
    private static native int row_prepare(long that);

    /* call store for each column value */

    /* call row_send for each row */
    private static native int row_send(long that);

    /* call row_send_eof after the last row */
    private static native int row_send_eof(long that);
}
