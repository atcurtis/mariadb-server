package com.mysql.udf;

public abstract class InternalType {

    public final static InternalType UNKNOWN = new InternalType(-1) {
        public Object getArgument(int argIndex, UDFCallback callback) {
            // I'm thinking that this should throw.
            return null;
        }
    };

    public final static InternalType STRING_TYPE = new InternalType(0) {
        public Object getArgument(int argIndex, UDFCallback callback) {
            return callback.getStringArgument(argIndex);
        }
    };

    public final static InternalType REAL_TYPE = new InternalType(1) {
        public Object getArgument(int argIndex, UDFCallback callback) {
            return new Double(callback.getDoubleArgument(argIndex));
        }
    };

    public final static InternalType INTEGER_TYPE = new InternalType(2) {
        public Object getArgument(int argIndex, UDFCallback callback) {
            return new Long(callback.getLongArgument(argIndex));
        }
    };

    public final static InternalType DECIMAL_TYPE = new InternalType(3) {
        public Object getArgument(int argIndex, UDFCallback callback) {
            return callback.getBigDecimalArgument(argIndex);
        }
    };

    public final int typeCode;

    private InternalType(int typeCode) {
        this.typeCode = typeCode;
    }

    public abstract Object getArgument(int argIndex, UDFCallback callback);

    public static InternalType get(int typeCode) throws UDFException {
        if (typeCode == UNKNOWN.typeCode)
            return UNKNOWN;
        if (typeCode == STRING_TYPE.typeCode)
            return STRING_TYPE;
        if (typeCode == REAL_TYPE.typeCode)
            return REAL_TYPE;
        if (typeCode == INTEGER_TYPE.typeCode)
            return INTEGER_TYPE;
        if (typeCode == DECIMAL_TYPE.typeCode)
            return DECIMAL_TYPE;
        throw new UDFException("Bad or illegal typeCode");
    }
}
