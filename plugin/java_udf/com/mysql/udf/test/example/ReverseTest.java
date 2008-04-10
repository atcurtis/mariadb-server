package com.mysql.udf.test.example;

import junit.framework.TestCase;

import com.mysql.udf.example.Reverse;

public class ReverseTest extends TestCase {

    private void check(String forward, String reversed) {
        assertEquals(reversed, new Reverse().go(forward));
    }

    public void testReverse() {
        check("foo", "oof");
        check("Hello World", "dlroW olleH");
        check("", "");
        check(null, null);
    }
}
