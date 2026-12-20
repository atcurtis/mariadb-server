package com.mysql.udf;

import java.lang.reflect.Array;
import java.lang.reflect.Method;
import java.lang.reflect.Modifier;
import java.math.BigDecimal;
import java.sql.ResultSet;

public class DataMarshal {
    private UDFCallback callback;

    private final FunctionDescriptor fd;

    private Method method;

    private Class[] argClasses;

    public DataMarshal(FunctionDescriptor fd, UDFCallback callback) {
        this.fd = fd;
        setCallback(callback);
    }

    /**
     * For the next call. It can come from another routine with the same external
     * name, which has other parameters.
     */
    public void setCallback(UDFCallback callback) {
        int count = callback.getArgumentCount();
        if (method == null || (count >= 0 && count != argClasses.length)) {
            method = fd.getMethod(count);
            argClasses = method.getParameterTypes();
        }
        this.callback = callback;
    }

    /** The object to call the method of, or null if the method is static. */
    public Object newInstance() {
        return Modifier.isStatic(method.getModifiers()) ? null : fd.newInstance();
    }

    public Object invoke(Object instance) {
        Object value;
        Object[] callingArguments = getArgumentValues();
        try {
            value = method.invoke(instance, callingArguments);
        } catch (Exception e) {
            throw UDFException.toRuntime(e);
        }
        setArguments(callingArguments);
        return value;
    }

    private void setArguments(Object[] callingArguments) {
        for (int i = 0; i < callingArguments.length; i++) {
            setArgument(i, callingArguments[i]);
        }
    }

    private Object[] getArgumentValues() {
        // System.err.println("X");
        Object[] args = new Object[argClasses.length];
        // System.err.println("args: " + args.length);
        for (int i = 0; i < args.length; i++) {
            // System.err.println("i");
            args[i] = getArgument(i);
            // System.err.println(args[i]);
        }
        return args;
    }

    /** Parameters which are arrays with one element can be OUT or INOUT. */
    private void setArgument(int i, Object arg) {
        if (isOutput(argClasses[i])) {
            callback.store(i, Array.get(arg, 0));
        }
    }

    private static boolean isOutput(Class argClass) {
        return argClass.isArray() && argClass != byte[].class;
    }

    public void storeResult(Object value) {
        if (value instanceof ResultSet) {
            callback.storeResultResultSet((ResultSet) value);
        } else if (value == null) {
            callback.storeResultNull();
        } else {
            callback.store(UDFCallback.RESULT_INDEX, value);
        }
    }

    private Object getArgument(int argIndex) {
        Class argClass = argClasses[argIndex];

        if (isOutput(argClass)) {
            Class type = argClass.getComponentType();
            Object arg = Array.newInstance(type, 1);
            Object value = getArgument(argIndex, type);
            /* An OUT parameter is always NULL here, which is 0 for an int */
            if (value != null) {
                Array.set(arg, 0, value);
            }
            return arg;
        }

        Object value = getArgument(argIndex, argClass);
        if (value == null && argClass.isPrimitive()) {
            throw new UDFException("Parameter " + (argIndex + 1)
                    + " is NULL, but " + argClass + " can not be");
        }
        return value;
    }

    private InternalType getType(int argIndex) {
        return InternalType.get(callback.getArgumentType(argIndex));
    }

    private UDFException outOfRange(int argIndex, Class argClass) {
        Object value = getType(argIndex) == InternalType.BIT_TYPE
                ? InternalType.BIT_TYPE.getArgument(argIndex, callback)
                : callback.getStringArgument(argIndex);
        return new UDFException("Parameter " + (argIndex + 1) + " is "
                + value + ", out of range for "
                + argClass.getName());
    }

    private static final BigDecimal MIN_LONG = BigDecimal.valueOf(Long.MIN_VALUE);

    private static final BigDecimal MAX_LONG = BigDecimal.valueOf(Long.MAX_VALUE);

    private long getLong(int argIndex, Class argClass, long min, long max) {
        long value = callback.getLongArgument(argIndex);
        if (value < 0 || value == Long.MAX_VALUE) {
            /* The server has cut it, or it was BIGINT UNSIGNED */
            InternalType type = getType(argIndex);
            if (type == InternalType.BIT_TYPE && value < 0) {
                throw outOfRange(argIndex, argClass);
            }
            if (type == InternalType.INTEGER_TYPE || type == InternalType.REAL_TYPE
                    || type == InternalType.DECIMAL_TYPE) {
                BigDecimal exact = callback.getBigDecimalArgument(argIndex);
                if (exact.compareTo(MIN_LONG) < 0 || exact.compareTo(MAX_LONG) > 0) {
                    throw outOfRange(argIndex, argClass);
                }
            }
        }
        if (value < min || value > max) {
            throw outOfRange(argIndex, argClass);
        }
        return value;
    }

    private Object getArgument(int argIndex, Class argClass) {
        if (callback.isArgumentNull(argIndex)) {
            return null;
        }
        if (argClass == Long.class || argClass == Long.TYPE) {
            return Long.valueOf(getLong(argIndex, argClass, Long.MIN_VALUE, Long.MAX_VALUE));
        }
        if (argClass == Integer.class || argClass == Integer.TYPE) {
            return Integer.valueOf((int) getLong(argIndex, argClass,
                    Integer.MIN_VALUE, Integer.MAX_VALUE));
        }
        if (argClass == Short.class || argClass == Short.TYPE) {
            return Short.valueOf((short) getLong(argIndex, argClass,
                    Short.MIN_VALUE, Short.MAX_VALUE));
        }
        if (argClass == Byte.class || argClass == Byte.TYPE) {
            return Byte.valueOf((byte) getLong(argIndex, argClass,
                    Byte.MIN_VALUE, Byte.MAX_VALUE));
        }
        if (argClass == Boolean.class || argClass == Boolean.TYPE) {
            InternalType type = getType(argIndex);
            if (type == InternalType.REAL_TYPE || type == InternalType.DECIMAL_TYPE) {
                /* As in SQL, where 0.4 is true */
                return Boolean.valueOf(callback.getDoubleArgument(argIndex) != 0);
            }
            return Boolean.valueOf(callback.getLongArgument(argIndex) != 0);
        }

        if (argClass == String.class) {
            return callback.getStringArgument(argIndex);
        }
        if (argClass == byte[].class) {
            return callback.getBytesArgument(argIndex);
        }

        if (argClass == Double.class || argClass == Double.TYPE) {
            return Double.valueOf(callback.getDoubleArgument(argIndex));
        }
        if (argClass == Float.class || argClass == Float.TYPE) {
            float value = (float) callback.getDoubleArgument(argIndex);
            if (Float.isInfinite(value)) {
                throw outOfRange(argIndex, argClass);
            }
            return Float.valueOf(value);
        }

        if (argClass == BigDecimal.class) {
            if (getType(argIndex) == InternalType.BIT_TYPE) {
                return new BigDecimal(InternalType.BIT_TYPE
                        .getArgument(argIndex, callback).toString());
            }
            return callback.getBigDecimalArgument(argIndex);
        }

        if (argClass == Object.class) {
            return getType(argIndex).getArgument(argIndex, callback);
        }

        throw new UDFException("Parameter " + (argIndex + 1)
                + " has a type which is not supported: " + argClass.getTypeName());
    }
}
