package com.mysql.udf;

/**
 * Thrown into a routine by the server if the statement or the connection was
 * killed. It is an Error so that a routine which catches every Exception ends
 * too.
 */
public class KilledError extends Error {
    private static final long serialVersionUID = 1L;

    public KilledError() {
        super("The statement was killed", null, false, false);
    }
}
