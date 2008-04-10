package com.mysql.udf;

import java.math.BigDecimal;

public interface UDFCallback {
    int getArgumentCount();

    int getArgumentType(int argIndex);

    boolean isArgumentNull(int idx);

    void setNullArgument(int idx);

    long getLongArgument(int argIndex);

    void setLongArgument(int idx, long value);

    String getStringArgument(int argIndex);

    void setStringArgument(int idx, String value);

    double getDoubleArgument(int argIndex);

    void setDoubleArgument(int idx, double value);

    BigDecimal getBigDecimalArgument(int argIndex);

    void setBigDecimalArgument(int idx, BigDecimal value);

    void storeResultNull();

    void storeResultLong(long returnValue);

    void storeResultString(String returnValue);

    void storeResultDouble(double returnValue);

    void storeResultBigDecimal(BigDecimal returnValue);

    void storeResultResultSet(java.sql.ResultSet returnValue);

}
