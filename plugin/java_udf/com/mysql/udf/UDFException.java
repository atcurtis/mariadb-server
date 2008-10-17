package com.mysql.udf;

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
}
