package com.mysql.udf;

import java.lang.reflect.InvocationTargetException;

public class UDFException extends RuntimeException {
    private static final long serialVersionUID = 1L;

    public UDFException(Throwable cause) {
        super(cause);
    }

    public UDFException(String msg) {
        super(msg);
    }

    public static RuntimeException toRuntime(Exception e) {
        if (e instanceof RuntimeException) {
            return (RuntimeException) e;
        }
        return new UDFException(e);
    }

    /**
     * The text for the SQL error. Reflection and this library may have wrapped
     * the exception of the routine, which is the one of interest.
     */
    public static String describe(Throwable t) {
        while (t.getCause() != null
                && (t instanceof UDFException
                        || t instanceof InvocationTargetException
                        || t instanceof ExceptionInInitializerError)) {
            t = t.getCause();
        }
        return t instanceof UDFException ? t.getMessage() : t.toString();
    }
}
