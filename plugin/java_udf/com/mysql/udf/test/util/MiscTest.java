package com.mysql.udf.test.util;

import java.util.ArrayList;
import java.util.List;

import junit.framework.TestCase;

import com.mysql.udf.util.Misc;

public class MiscTest extends TestCase {
    public void testListToString() {
        List l = new ArrayList();
        l.add("one");
        l.add(null);
        l.add("three");
        l.add(new Integer(4));
        
        String expected = "[one, null, three, 4]";
        String actual = Misc.collectionToString(l);
        assertEquals(expected, actual);
    }
}
