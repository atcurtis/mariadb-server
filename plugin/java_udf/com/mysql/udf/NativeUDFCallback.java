package com.mysql.udf;

import java.math.BigDecimal;
import java.sql.ResultSetMetaData;
import java.sql.SQLException;

public class NativeUDFCallback implements UDFCallback {

    private static final int MYSQL_TYPE_STRING = 254;

    private static final int RESULT_INDEX = -1;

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

    public BigDecimal getBigDecimalArgument(int argIndex) {
        // System.err.println("JAVA: NativeUDFCallback.getBigDecimalArgument");
        return new BigDecimal(get_big_decimal_argument(that, argIndex));
    }

    public void setBigDecimalArgument(int idx, BigDecimal value) {
        // System.err.println("JAVA: NativeUDFCallback.setBigDecimalArgument");
        set_big_decimal_argument(that, idx, value.toString());
    }

    public void storeResultNull() {
        // System.err.println("JAVA: NativeUDFCallback.storeResultNull");
        set_null_argument(that, RESULT_INDEX);
    }

    public void storeResultLong(long value) {
        // System.err.println("JAVA: NativeUDFCallback.storeResultLong");
        set_long_argument(that, RESULT_INDEX, value);
    }

    public void storeResultString(String value) {
        // System.err.println("JAVA: NativeUDFCallback.storeResultString");
        set_string_argument(that, RESULT_INDEX, value);
    }

    public void storeResultDouble(double value) {
        // System.err.println("JAVA: NativeUDFCallback.storeResultDouble");
        set_double_argument(that, RESULT_INDEX, value);
    }

    public void storeResultBigDecimal(BigDecimal value) {
        // System.err.println("JAVA: NativeUDFCallback.storeResultBigDecimal");
        set_big_decimal_argument(that, RESULT_INDEX, value.toString());
    }

    public void storeResultResultSet(java.sql.ResultSet rs) {
        // System.err.println("JAVA: NativeUDFCallback.storeResultResultSet");
        try {
            int colcount;
            final ResultSetMetaData metaData = rs.getMetaData();
            colcount = metaData.getColumnCount();
            for (int i = 1; i <= colcount; i++) {
                String name = metaData.getColumnLabel(i);
                int width = metaData.getColumnDisplaySize(i);
                int mysql_type = MYSQL_TYPE_STRING;
                int precision = 0;

                row_field(that, name, mysql_type, width, precision);
            }
            while (rs.next()) {
                row_prepare(that);
                for (int i = 1; i <= colcount; i++) {
                    storeResultString(rs.getString(i));
                }
                row_send(that);
            }
            row_send_eof(that);
        } catch (SQLException e) {
            throw new UDFException(e);
        } finally {
            if (rs != null) {
                try {
                    rs.close();
                } catch (Exception e) {
                    // just log this:
                    e.printStackTrace();
                }
            }
        }
    }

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

    private static native String get_big_decimal_argument(long that,
            int argIndex);

    private static native void set_big_decimal_argument(long that, int idx,
            String value);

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
