package com.mysql.udf.test;

import junit.framework.TestCase;

import com.mysql.udf.FunctionDescriptor;
import com.mysql.udf.ParsedFunction;

public class FunctionDescriptorTest extends TestCase {

    public void testParseEquals() {
        ParsedFunction pf = new ParsedFunction("java.lang.Object.equals");
        FunctionDescriptor fd = new FunctionDescriptor(pf);
        assertEquals(Object.class, fd.getArgumentClass(0));
    }

    public void testParseSimple() {
        ParsedFunction pf = new ParsedFunction(
                "java.lang.Object.equals(java.lang.Object)");
        FunctionDescriptor fd = new FunctionDescriptor(pf);
        assertEquals(Object.class, fd.getArgumentClass(0));
    }

}
