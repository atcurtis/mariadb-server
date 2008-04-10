/**
 * 
 */
package com.mysql.udf.test;

import java.math.BigDecimal;

public class TestFunction {
    public String bar(String s1) {
        return "Bar: '" + s1 + "'";
    }

    public String foo(String s1, Long i, String s2, Double d, BigDecimal bd) {
        return "Foo: '" + s1 + "' " + i + " '" + s2 + "' " + d + " " + bd;
    }
}
