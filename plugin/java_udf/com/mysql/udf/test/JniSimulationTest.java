package com.mysql.udf.test;

import java.util.Collections;

import junit.framework.TestCase;

import org.example.mysql.udf.PigLatin;

import com.mysql.udf.FunctionDescriptor;
import com.mysql.udf.Invoker;
import com.mysql.udf.UDFModule;

public class JniSimulationTest extends TestCase {

    public void testSimpleCase() {
        String key = "system.class.path";
        String value = System.getProperty(key);
        String cp = key + "=" + value;
        String[] moduleInitParams = new String[] { cp };

        // module init
        UDFModule module = new UDFModule();
        module.init(moduleInitParams);

        // function find
        String functionName = TestFunction.class.getName() + "." + "bar";
        FunctionDescriptor fd = module.find(functionName);

        // function init
        TestCallback callback = new TestCallback();
        Invoker invoker = new Invoker(fd, callback);
        invoker.init();

        // function execute
        callback.setArgs(Collections.singletonList("one"));
        invoker.exec();
        assertEquals("Bar: 'one'", callback.resultAsString());

        callback.setArgs(Collections.singletonList("two"));
        invoker.exec();
        assertEquals("Bar: 'two'", callback.resultAsString());

        // function fini
        invoker.fini();
        invoker = null; // delete local ref

        // Module fini
        module.fini();
        module = null;
    }

    public void testStaticMethodCase() {
        String key = "system.class.path";
        String value = System.getProperty(key);
        String cp = key + "=" + value;
        String[] moduleInitParams = new String[] { cp };

        // module init
        UDFModule module = new UDFModule();
        module.init(moduleInitParams);

        // function find
        String functionName = PigLatin.class.getName() + "." + "toPigLatin";
        FunctionDescriptor fd = module.find(functionName);

        // function init
        TestCallback callback = new TestCallback();
        Invoker invoker = new Invoker(fd, callback);
        invoker.init();

        // function execute
        callback.setArgs(Collections.singletonList("trivial example"));
        invoker.exec();
        assertEquals("ivialtray exampleway", callback.resultAsString());

        callback.setArgs(Collections.singletonList("Pig Latin."));
        invoker.exec();
        assertEquals("Igpay Atinlay.", callback.resultAsString());

        // function fini
        invoker.fini();
        invoker = null; // delete local ref

        // Module fini
        module.fini();
        module = null;
    }

    public void testExploder() {
        String key = "system.class.path";
        String value = System.getProperty(key);
        String cp = key + "=" + value;
        String[] moduleInitParams = new String[] { cp };

        // module init
        UDFModule module = new UDFModule();
        module.init(moduleInitParams);

        // function find
        String functionName = Exploder.class.getName() + "."
                + "thisMethodWillExplode";
        FunctionDescriptor fd = module.find(functionName);

        // function init
        TestCallback callback = new TestCallback();
        Invoker invoker = new Invoker(fd, callback);
        invoker.init();

        // function execute
        callback.setArgs(Collections.singletonList("here goes"));
        Exception expected = null;
        try {
            invoker.exec();
        } catch (Exception e) {
            expected = e;
        }
        assertNotNull(expected);

        callback.setArgs(Collections.singletonList("try again?"));
        expected = null;
        try {
            invoker.exec();
        } catch (Exception e) {
            expected = e;
        }
        assertNotNull(expected);

        // function fini
        invoker.fini();
        invoker = null; // delete local ref

        // Module fini
        module.fini();
        module = null;
    }

}
