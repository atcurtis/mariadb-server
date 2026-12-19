package com.mysql.udf.test;

import java.math.BigDecimal;
import java.sql.ResultSet;

import com.mysql.udf.util.SimpleResultSet;

public class TestFunction {
    public String bar(String s1) {
        return "Bar: '" + s1 + "'";
    }

    public String foo(String s1, Long i, String s2, Double d, BigDecimal bd) {
        return "Foo: '" + s1 + "' " + i + " '" + s2 + "' " + d + " " + bd;
    }
    
    public ResultSet grayTones() {
        SimpleResultSet rs = new SimpleResultSet(new String[] { "color", "hex" });
        rs.addRow(new Object[] { "white", "FFF" });
        rs.addRow(new Object[] { "light gray", "CCC" });
        rs.addRow(new Object[] { "gray", "999" });
        rs.addRow(new Object[] { "dark gray", "333" });
        rs.addRow(new Object[] { "black", "000" });
        return rs;
    }

}
