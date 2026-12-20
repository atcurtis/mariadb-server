package com.mysql.udf;

import java.math.BigDecimal;

/** What an SQL type is for a parameter of the class Object. */
public abstract class InternalType {

    public final static InternalType UNKNOWN = new InternalType(-1) {
        public Object getArgument(int argIndex, UDFCallback callback) {
            // I'm thinking that this should throw.
            return null;
        }
    };

    public final static InternalType STRING_TYPE = new InternalType(254) {
        public Object getArgument(int argIndex, UDFCallback callback) {
            if (callback.isArgumentBinary(argIndex)) {
                return callback.getBytesArgument(argIndex);
            }
            return callback.getStringArgument(argIndex);
        }
    };

    public final static InternalType REAL_TYPE = new InternalType(5) {
        public Object getArgument(int argIndex, UDFCallback callback) {
            return Double.valueOf(callback.getDoubleArgument(argIndex));
        }
    };

    public final static InternalType INTEGER_TYPE = new InternalType(8) {
        public Object getArgument(int argIndex, UDFCallback callback) {
            long value = callback.getLongArgument(argIndex);
            if (value < 0) {
                /* BIGINT UNSIGNED has larger values than long */
                BigDecimal exact = callback.getBigDecimalArgument(argIndex);
                if (exact.signum() > 0) {
                    return exact;
                }
            }
            return Long.valueOf(value);
        }
    };

    public final static InternalType DECIMAL_TYPE = new InternalType(246) {
        public Object getArgument(int argIndex, UDFCallback callback) {
            return callback.getBigDecimalArgument(argIndex);
        }
    };

    /** The value of it is a string of bytes. */
    public final static InternalType BIT_TYPE = new InternalType(16) {
        public Object getArgument(int argIndex, UDFCallback callback) {
            long value = callback.getLongArgument(argIndex);
            if (value < 0) {
                /* BIT(64) has no sign */
                return new BigDecimal(Long.toUnsignedString(value));
            }
            return Long.valueOf(value);
        }
    };

    /** One of enum_field_types of the server. */
    public final int typeCode;

    private InternalType(int typeCode) {
        this.typeCode = typeCode;
    }

    public abstract Object getArgument(int argIndex, UDFCallback callback);

    public static InternalType get(int typeCode) throws UDFException {
        switch (typeCode) {
        case -1:
            return UNKNOWN;
        case 1: // TINYINT
        case 2: // SMALLINT
        case 3: // INT
        case 8: // BIGINT
        case 9: // MEDIUMINT
        case 13: // YEAR
            return INTEGER_TYPE;
        case 4: // FLOAT
        case 5: // DOUBLE
            return REAL_TYPE;
        case 0:
        case 246:
            return DECIMAL_TYPE;
        case 16:
            return BIT_TYPE;
        default:
            return STRING_TYPE;
        }
    }
}
