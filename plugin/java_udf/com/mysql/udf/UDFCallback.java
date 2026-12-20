package com.mysql.udf;

import java.math.BigDecimal;

public interface UDFCallback {
    /** Instead of the number of a parameter: the result of the function. */
    int RESULT_INDEX = -1;

    int getArgumentCount();

    int getArgumentType(int argIndex);

    boolean isArgumentNull(int idx);

    void setNullArgument(int idx);

    long getLongArgument(int argIndex);

    void setLongArgument(int idx, long value);

    String getStringArgument(int argIndex);

    void setStringArgument(int idx, String value);

    /** True if the value is a string of bytes and not of characters. */
    boolean isArgumentBinary(int argIndex);

    byte[] getBytesArgument(int argIndex);

    void setBytesArgument(int idx, byte[] value);

    double getDoubleArgument(int argIndex);

    void setDoubleArgument(int idx, double value);

    BigDecimal getBigDecimalArgument(int argIndex);

    void setBigDecimalArgument(int idx, BigDecimal value);

    /** For a method which returns null, or is void. */
    void storeResultNull();

    void storeResultResultSet(java.sql.ResultSet returnValue);

    /** Stores a value of any class, or null, as it suits the class. */
    default void store(int idx, Object value) {
        if (value == null) {
            setNullArgument(idx);
        } else if (value instanceof Byte || value instanceof Short
                || value instanceof Integer || value instanceof Long) {
            setLongArgument(idx, ((Number) value).longValue());
        } else if (value instanceof Boolean) {
            setLongArgument(idx, ((Boolean) value).booleanValue() ? 1 : 0);
        } else if (value instanceof Double || value instanceof Float) {
            setDoubleArgument(idx, ((Number) value).doubleValue());
        } else if (value instanceof BigDecimal) {
            setBigDecimalArgument(idx, (BigDecimal) value);
        } else if (value instanceof byte[]) {
            setBytesArgument(idx, (byte[]) value);
        } else if (value.getClass().isArray()) {
            /* toString() of these is not the value */
            throw new UDFException("A value has a class which is not supported: "
                    + value.getClass().getTypeName());
        } else if (value instanceof java.sql.Blob || value instanceof java.sql.Clob) {
            throw new UDFException("A Blob or Clob is only supported in a result set");
        } else {
            setStringArgument(idx, value.toString());
        }
    }
}
