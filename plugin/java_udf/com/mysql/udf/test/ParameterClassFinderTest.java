package com.mysql.udf.test;

import junit.framework.TestCase;

import com.mysql.udf.ParameterClassFinder;
import com.mysql.udf.UDFException;

public class ParameterClassFinderTest extends TestCase {

    private void checkClassForType(Class type, String typeStr) {
        assertEquals(type, ParameterClassFinder.getClassForType(typeStr));
    }

    public void testTypeLookup() {
        checkClassForType(Integer.TYPE, "int");
        checkClassForType(Long.TYPE, "long");
        checkClassForType(Short.TYPE, "short");
        checkClassForType(Character.TYPE, "char");
        checkClassForType(Byte.TYPE, "byte");
        checkClassForType(Boolean.TYPE, "boolean");
        checkClassForType(Float.TYPE, "float");
        checkClassForType(Double.TYPE, "double");
        checkClassForType(String.class, "java.lang.String");

        Exception expected = null;
        try {
            ParameterClassFinder.getClassForType("bogus.class.Name");
        } catch (UDFException e) {
            expected = e;
        }
        assertNotNull(expected);
    }
}
