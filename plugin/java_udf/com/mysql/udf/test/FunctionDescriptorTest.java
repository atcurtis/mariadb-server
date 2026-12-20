package com.mysql.udf.test;

import junit.framework.TestCase;

import com.mysql.udf.FunctionDescriptor;
import com.mysql.udf.ParsedFunction;
import com.mysql.udf.UDFException;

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

    private static void assertFails(String name, int count, String text) {
        try {
            new FunctionDescriptor(new ParsedFunction(name)).getMethod(count);
        } catch (UDFException e) {
            assertTrue(e.getMessage(), e.getMessage().contains(text));
            return;
        }
        fail(name);
    }

    public void testOverloaded() {
        FunctionDescriptor fd = new FunctionDescriptor(new ParsedFunction(
                "java.lang.Integer.toHexString"));
        assertEquals(1, fd.getMethod(1).getParameterTypes().length);
        fd = new FunctionDescriptor(new ParsedFunction(
                "java.lang.Integer.toString"));
        assertEquals(0, fd.getMethod(0).getParameterTypes().length);
        assertEquals(2, fd.getMethod(2).getParameterTypes().length);
        assertEquals(0, fd.getMethod(0).getParameterTypes().length);
        assertFails("java.lang.Integer.toString", 3, "number of parameters");
        assertFails("java.lang.Integer.valueOf", 1, "more than one");
        assertFails("java.lang.Integer.valueOf(long)", 1, "no public method");
    }

    public void testBridge() {
        FunctionDescriptor fd = new FunctionDescriptor(new ParsedFunction(
                "java.lang.Integer.compareTo"));
        assertEquals(Integer.class, fd.getMethod(1).getParameterTypes()[0]);
    }

    public void testMissing() {
        assertFails("java.lang.Integer.nothing", -1, "no public method");
        assertFails("no.such.Thing.nothing", -1, "has no class");
        assertFails("java.lang.Shutdown.exit", 1, "not public");
    }
}
