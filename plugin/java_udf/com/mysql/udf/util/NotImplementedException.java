package com.mysql.udf.util;

import java.sql.SQLException;


public class NotImplementedException extends RuntimeException {
    private static final long serialVersionUID = 1L;

    public NotImplementedException() {
        super();
    }

    public NotImplementedException(Object[] args) {
        super("args: " + args == null ? null : Misc.arrayToString(args));
    }

    public NotImplementedException(Object arg0) {
        this(new Object[] { arg0 });
    }

    public NotImplementedException(Object arg0, Object arg1) {
        this(new Object[] { arg0, arg1 });
    }

    public NotImplementedException(Object arg0, Object arg1, Object arg2) {
        this(new Object[] { arg0, arg1, arg2 });
    }

    static class AsSQLException extends SQLException {
        private static final long serialVersionUID = 1L;

        public AsSQLException(Throwable t) {
            super(t.getMessage());
            initCause(t);
        }
    }

    public SQLException asSQL() {
        return new AsSQLException(this);
    }
}
