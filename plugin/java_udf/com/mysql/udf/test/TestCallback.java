package com.mysql.udf.test;

import java.math.BigDecimal;
import java.util.ArrayList;
import java.util.List;

import com.mysql.udf.InternalType;
import com.mysql.udf.UDFCallback;

public class TestCallback implements UDFCallback {

    private List args;

    private int count = Integer.MIN_VALUE;

    private Object result;

    void setArgCount(int count) {
        this.count = count;
    }

    public void setArgs(List args) {
        if (count == Integer.MIN_VALUE) {
            count = args.size();
        }
        if (count != args.size()) {
            throw new IllegalArgumentException("argcount should be " + count
                    + " but was " + args.size());
        }
        this.args = new ArrayList(args);
    }

    public int getArgumentCount() {
        return count;
    }

    public int getArgumentType(int argIndex) {
        Object arg = args.get(argIndex);
        if (arg == null) {
            return InternalType.UNKNOWN.typeCode;
        }
        if (arg.getClass() == Long.class || arg.getClass() == Integer.class
                || arg.getClass() == Short.class
                || arg.getClass() == Byte.class
                || arg.getClass() == Long[].class
                || arg.getClass() == Integer[].class
                || arg.getClass() == Short[].class
                || arg.getClass() == Byte[].class
                || arg.getClass() == long[].class
                || arg.getClass() == int[].class
                || arg.getClass() == short[].class
                || arg.getClass() == byte[].class) {
            return InternalType.INTEGER_TYPE.typeCode;
        }
        if (arg.getClass() == String.class || arg.getClass() == String[].class) {
            return InternalType.STRING_TYPE.typeCode;
        }
        if (arg.getClass() == Double.class || arg.getClass() == Float.class
                || arg.getClass() == Double[].class
                || arg.getClass() == Float[].class
                || arg.getClass() == double[].class
                || arg.getClass() == float[].class) {
            return InternalType.REAL_TYPE.typeCode;
        }
        if (arg.getClass() == BigDecimal.class
                || arg.getClass() == BigDecimal[].class) {
            return InternalType.DECIMAL_TYPE.typeCode;
        }

        throw new RuntimeException("Test framework does not support "
                + arg.getClass().getName());
    }

    public boolean isArgumentNull(int argIndex) {
        return args.get(argIndex) == null;
    }

    public void setNullArgument(int argIndex) {
        args.set(argIndex, null);
    }

    public long getLongArgument(int argIndex) {
        return ((Long) args.get(argIndex)).longValue();
    }

    public void setLongArgument(int argIndex, long value) {
        args.set(argIndex, new Long(value));
    }

    public String getStringArgument(int argIndex) {
        return ((String) args.get(argIndex));
    }

    public void setStringArgument(int argIndex, String value) {
        args.set(argIndex, value);
    }

    public BigDecimal getBigDecimalArgument(int argIndex) {
        return ((BigDecimal) args.get(argIndex));
    }

    public void setBigDecimalArgument(int argIndex, BigDecimal value) {
        args.set(argIndex, value);
    }

    public double getDoubleArgument(int argIndex) {
        return ((Double) args.get(argIndex)).doubleValue();
    }

    public void setDoubleArgument(int argIndex, double value) {
        args.set(argIndex, new Double(value));
    }

    public void storeResultNull() {
        this.result = null;
    }

    public boolean isArgumentBinary(int argIndex) {
        return args.get(argIndex) instanceof byte[];
    }

    public byte[] getBytesArgument(int argIndex) {
        return (byte[]) args.get(argIndex);
    }

    public void setBytesArgument(int argIndex, byte[] value) {
        args.set(argIndex, value);
    }

    public void store(int argIndex, Object value) {
        if (argIndex == RESULT_INDEX) {
            this.result = value;
        } else {
            UDFCallback.super.store(argIndex, value);
        }
    }

    public void storeResultResultSet(java.sql.ResultSet returnValue) {
        this.result = returnValue;
    }

    Object result() {
        return this.result;
    }

    String resultAsString() {
        return "" + this.result;
    }
}
