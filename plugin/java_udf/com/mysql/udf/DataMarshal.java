package com.mysql.udf;

import java.math.BigDecimal;
import java.sql.ResultSet;

public class DataMarshal {
    private UDFCallback callback;

    private FunctionDescriptor fd;

    public DataMarshal(FunctionDescriptor fd, UDFCallback callback) {
        this.callback = callback;
        this.fd = fd;
        fd.setArgumentCount(callback.getArgumentCount());
    }

    public void setCallback(UDFCallback callback) {
        this.callback = callback;
        fd.setArgumentCount(callback.getArgumentCount());
    }

    public Object newInstance() {
        return fd.newInstance();
    }

    public Object invoke(Object instance) {
        Object value;
        Object[] callingArguments = getArgumentValues();
        value = fd.invoke(instance, callingArguments);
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
        Object[] args = new Object[fd.numberOfArguments()];
        // System.err.println("args: " + args.length);
        for (int i = 0; i < args.length; i++) {
            // System.err.println("i");
            args[i] = getArgument(i);
            // System.err.println(args[i]);
        }
        return args;
    }

    private void setArgument(int i, Object arg) {
        if (arg instanceof long[]) {
            setArgumentInner(i, new Long(((long[]) arg)[0]));
        } else if (arg instanceof int[]) {
            setArgumentInner(i, new Long(((int[]) arg)[0]));
        } else if (arg instanceof short[]) {
            setArgumentInner(i, new Long(((short[]) arg)[0]));
        } else if (arg instanceof byte[]) {
            setArgumentInner(i, new Long(((byte[]) arg)[0]));
        } else if (arg instanceof double[]) {
            setArgumentInner(i, new Double(((double[]) arg)[0]));
        } else if (arg instanceof float[]) {
            setArgumentInner(i, new Double(((float[]) arg)[0]));
        } else if (arg instanceof Object[]) {
            setArgumentInner(i, ((Object[]) arg)[0]);
        } else {
            // not a OUT or IN/OUT parameter
        }
    }

    private void setArgumentInner(int argIndex, Object value) {
        if (value == null) {
            callback.setNullArgument(argIndex);
        } else if (value instanceof Byte || value instanceof Short
                || value instanceof Integer || value instanceof Long) {
            callback.setLongArgument(argIndex, ((Number) value).longValue());
        } else if (value instanceof String) {
            callback.setStringArgument(argIndex, value.toString());
        } else if (value instanceof Double || value instanceof Float) {
            callback
                    .setDoubleArgument(argIndex, ((Number) value).doubleValue());
        } else if (value instanceof BigDecimal) {
            callback.setBigDecimalArgument(argIndex, (BigDecimal) value);
        } else {
            callback.setStringArgument(argIndex, value.toString());
        }
    }

    public void storeResult(Object value) {
        if (value == null) {
            callback.storeResultNull();
        } else if (value instanceof Byte || value instanceof Short
                || value instanceof Integer || value instanceof Long) {
            callback.storeResultLong(((Number) value).longValue());
        } else if (value instanceof String) {
            callback.storeResultString((String) value);
        } else if (value instanceof Double || value instanceof Float) {
            callback.storeResultDouble(((Number) value).doubleValue());
        } else if (value instanceof BigDecimal) {
            callback.storeResultBigDecimal((BigDecimal) value);
        } else if (value instanceof ResultSet) {
            callback.storeResultResultSet((ResultSet) value);
        } else {
            /* TODO - expose API for stricter checking of result types? */
            if (false) {
                String msg = value + " is of type " + value.getClass();
                throw new IllegalArgumentException(msg);
            }
            callback.storeResultString(value.toString());
        }
    }

    private Object getArgument(int argIndex) {
        // System.err.println("getArgument:" + argIndex);
        Class argClass = fd.getArgumentClass(argIndex);

        if (isArray(argClass)) {
            return getArrayArgument(argIndex, argClass);
        }

        Object x = getArgument(argIndex, argClass);
        // System.err.println("getArgument returns:" + x);

        return x;
    }

    private Object getArrayArgument(int argIndex, Class argClass) {
        if (argClass == long[].class) {
            long[] arg = new long[1];
            arg[0] = ((Long) getArgument(argIndex, Long.TYPE)).longValue();
            return arg;
        }
        if (argClass == Long[].class) {
            Long[] arg = new Long[1];
            arg[0] = ((Long) getArgument(argIndex, Long.class));
            return arg;
        }
        if (argClass == int[].class) {
            int[] arg = new int[1];
            arg[0] = ((Integer) getArgument(argIndex, Integer.TYPE)).intValue();
            return arg;
        }
        if (argClass == Integer[].class) {
            Integer[] arg = new Integer[1];
            arg[0] = ((Integer) getArgument(argIndex, Integer.class));
            return arg;
        }
        if (argClass == short[].class) {
            short[] arg = new short[1];
            arg[0] = ((Short) getArgument(argIndex, Short.TYPE)).shortValue();
            return arg;
        }
        if (argClass == Short[].class) {
            Short[] arg = new Short[1];
            arg[0] = ((Short) getArgument(argIndex, Short.class));
            return arg;
        }
        if (argClass == byte[].class) {
            byte[] arg = new byte[1];
            arg[0] = ((Byte) getArgument(argIndex, Byte.TYPE)).byteValue();
            return arg;
        }
        if (argClass == Byte[].class) {
            Byte[] arg = new Byte[1];
            arg[0] = ((Byte) getArgument(argIndex, Byte.class));
            return arg;
        }

        if (argClass == String[].class) {
            String[] arg = new String[1];
            arg[0] = ((String) getArgument(argIndex, String.class));
            return arg;
        }

        if (argClass == double[].class) {
            double[] arg = new double[1];
            arg[0] = ((Double) getArgument(argIndex, Double.TYPE))
                    .doubleValue();
            return arg;
        }
        if (argClass == Double[].class) {
            Double[] arg = new Double[1];
            arg[0] = ((Double) getArgument(argIndex, Double.class));
            return arg;
        }

        if (argClass == float[].class) {
            float[] arg = new float[1];
            arg[0] = ((Float) getArgument(argIndex, Float.TYPE)).floatValue();
            return arg;
        }
        if (argClass == Float[].class) {
            Float[] arg = new Float[1];
            arg[0] = ((Float) getArgument(argIndex, Float.class));
            return arg;
        }

        if (argClass == BigDecimal[].class) {
            BigDecimal[] arg = new BigDecimal[1];
            arg[0] = ((BigDecimal) getArgument(argIndex, BigDecimal.class));
            return arg;
        }

        if (argClass == Object[].class) {
            Object[] arg = new Object[1];
            arg[0] = getArgument(argIndex, Object.class);
            return arg;
        }

        throw new UDFException("Unknown Array Type: " + argClass);
    }

    private boolean isArray(Class argClass) {
        return argClass.getName().startsWith("[");
    }

    private Object getArgument(int argIndex, Class argClass) {
        if (callback.isArgumentNull(argIndex)) {
            return null;
        }
        if (argClass == Long.class || argClass == Long.TYPE) {
            return new Long(callback.getLongArgument(argIndex));
        }
        if (argClass == Integer.class || argClass == Integer.TYPE) {
            return new Integer((int) callback.getLongArgument(argIndex));
        }
        if (argClass == Short.class || argClass == Short.TYPE) {
            return new Short((short) callback.getLongArgument(argIndex));
        }
        if (argClass == Byte.class || argClass == Byte.TYPE) {
            return new Byte((byte) callback.getLongArgument(argIndex));
        }

        if (argClass == String.class) {
            return callback.getStringArgument(argIndex);
        }

        if (argClass == Double.class || argClass == Double.TYPE) {
            return new Double(callback.getDoubleArgument(argIndex));
        }
        if (argClass == Float.class || argClass == Float.TYPE) {
            return new Float((float) callback.getDoubleArgument(argIndex));
        }

        if (argClass == BigDecimal.class) {
            return callback.getBigDecimalArgument(argIndex);
        }

        if (argClass == Object.class) {
            int typeCode = callback.getArgumentType(argIndex);
            InternalType it = InternalType.get(typeCode);
            return it.getArgument(argIndex, callback);
        }

        throw new UDFException("Unknown type: " + argClass);
    }
}
