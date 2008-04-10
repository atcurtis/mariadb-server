package com.mysql.udf.test;

import junit.framework.TestCase;

import com.mysql.udf.ParsedFunction;

public class ParsedFunctionTest extends TestCase {

    public void testParseSimple() {
        String methodName = "java.lang.Object.equals";
        ParsedFunction pf = new ParsedFunction(methodName);
        assertNull("Jar ID", pf.getJarid());
        assertEquals("ClassName", "java.lang.Object", pf.getClassName());
        assertEquals("MethodName", "equals", pf.getMethodName());
        assertNull("Arglist", pf.getArglist());
    }

    public void testParseObjectEquals() {
        String methodName = "java.lang.Object.equals(java.lang.Object)";
        ParsedFunction pf = new ParsedFunction(methodName);
        assertNull("Jar ID", pf.getJarid());
        assertEquals("ClassName", "java.lang.Object", pf.getClassName());
        assertEquals("MethodName", "equals", pf.getMethodName());
        assertNotNull("Arglist", pf.getArglist());
        assertEquals("Arglist length", 1, pf.getArglist().length);
        assertEquals("arg[0] type", "java.lang.Object", pf.getArglist()[0]);
    }

    public void testParseBogus() {
        String methodName = "jarid:bogus.FakeCls.myMethod(int,java.lang.String)";
        ParsedFunction pf = new ParsedFunction(methodName);
        assertEquals("Jar ID", "jarid", pf.getJarid());
        assertEquals("ClassName", "bogus.FakeCls", pf.getClassName());
        assertEquals("MethodName", "myMethod", pf.getMethodName());
        assertNotNull("Arglist", pf.getArglist());
        assertEquals("Arglist length", 2, pf.getArglist().length);
        assertEquals("arg[0] type", "int", pf.getArglist()[0]);
        assertEquals("arg[1] type", "java.lang.String", pf.getArglist()[1]);
    }

    public void testParseJarClassMethodNoParens() {
        String methodName = "jarid:bogus.FakeCls.myMethod";
        ParsedFunction pf = new ParsedFunction(methodName);
        assertEquals("Jar ID", "jarid", pf.getJarid());
        assertEquals("ClassName", "bogus.FakeCls", pf.getClassName());
        assertEquals("MethodName", "myMethod", pf.getMethodName());
        assertNull("Arglist", pf.getArglist());
    }

    public void testParseBogusEmpty() {
        String methodName = "jarid:bogus.FakeCls.myMethod()";
        ParsedFunction pf = new ParsedFunction(methodName);
        assertEquals("Jar ID", "jarid", pf.getJarid());
        assertEquals("ClassName", "bogus.FakeCls", pf.getClassName());
        assertEquals("MethodName", "myMethod", pf.getMethodName());
        assertNotNull("Arglist", pf.getArglist());
        assertEquals("Arglist length", 0, pf.getArglist().length);
    }
}
