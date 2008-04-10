package com.mysql.udf.test;

import java.lang.reflect.Method;

import junit.framework.TestCase;

public class QuickAffirmationsTest extends TestCase {
    public int addOneToInt(int i) {
        return i + 1;
    }

    public void testReflectionOfPrimatives() throws Exception {
        Method[] methods = this.getClass().getMethods();
        Method method = null;
        for (int i = 0; i < methods.length; i++) {
            if (methods[i].getName().equals("addOneToInt")) {
                method = methods[i];
            }
        }
        assertNotNull(method);
        assertEquals(Integer.TYPE, method.getParameterTypes()[0]);
        Object[] args = new Object[] { new Integer(3) };
        Object result = method.invoke(this, args);
        assertEquals(Integer.class, result.getClass());
        assertEquals(new Integer(4), result);
    }

    public void testStringArrayCasting() throws Exception {
        Object stringArray = new String[] { "foo" };
        assertEquals(String[].class, stringArray.getClass());
        assertTrue(stringArray instanceof String[]);
        assertTrue(stringArray instanceof Object[]);
        assertEquals("[Ljava.lang.String;", stringArray.getClass().getName());
        assertEquals("java.lang.Object", stringArray.getClass().getSuperclass()
                .getName());
    }

    public void testIntArrayCasting() throws Exception {
        Object intArray = new int[] { 3 };
        assertEquals("[I", intArray.getClass().getName());
        assertEquals("java.lang.Object", intArray.getClass().getSuperclass()
                .getName());
        assertTrue(intArray instanceof int[]);
        assertEquals(int[].class, intArray.getClass());
        assertFalse(intArray instanceof long[]);
        assertFalse(intArray instanceof Object[]);

    }

    public void testIntegerArrayCasting() throws Exception {
        Integer obj = new Integer(3);
        Object integerArray = new Integer[] { obj };
        assertEquals(Integer[].class, integerArray.getClass());
        assertTrue(integerArray instanceof Integer[]);
        assertTrue(integerArray instanceof Number[]);
        assertTrue(integerArray instanceof Object[]);
        assertEquals("[Ljava.lang.Integer;", integerArray.getClass().getName());
        assertEquals(Object.class, integerArray.getClass().getSuperclass());
        assertEquals(Number.class, obj.getClass().getSuperclass());
    }

    public void testCustomArrayCasting() throws Exception {
        class Foo {
            // just for test.
        }
        class Bar extends Foo {
            // just for test.
        }
        Bar bar = new Bar();
        Object barArray = new Bar[] { bar };
        assertEquals(Bar[].class, barArray.getClass());
        assertTrue(barArray instanceof Bar[]);
        assertTrue(barArray instanceof Foo[]);
        assertTrue(barArray instanceof Object[]);
        assertEquals(Foo.class, bar.getClass().getSuperclass());
        assertEquals(Object.class, barArray.getClass().getSuperclass());
    }
}
