package com.mysql.udf.test;

import junit.framework.TestCase;

import com.mysql.udf.FunctionDescriptor;
import com.mysql.udf.UDFModule;

public class UDFModuleTest extends TestCase {

    public void testInit() {
        UDFModule module = new UDFModule();
        String key = "system.class.path";
        String value = System.getProperty(key);
        String cp = key + "=" + value;
        module.init(new String[] { cp });

        assertEquals(1, module.getInitParams().size());
        assertEquals(cp, module.getInitParams().get(0));
    }

    public void testFind() {
        UDFModule module = new UDFModule();

        String functionName = TestFunction.class.getName() + "." + "foo";

        FunctionDescriptor found1 = module.find(functionName);

        FunctionDescriptor found2 = module.find(functionName);

        assertSame(found1, found2);
    }
}
