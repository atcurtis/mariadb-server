package com.mysql.udf.test;

import java.math.BigDecimal;
import java.sql.ResultSet;
import java.util.ArrayList;
import java.util.List;

import junit.framework.TestCase;

import com.mysql.udf.FunctionDescriptor;
import com.mysql.udf.Invoker;
import com.mysql.udf.ParsedFunction;

public class InvokerTest extends TestCase {

    public void testSimulation() throws Exception {
        TestCallback callback = new TestCallback();

        String funcName = TestFunction.class.getName() + ".foo";
        ParsedFunction parsed = new ParsedFunction(funcName);
        FunctionDescriptor fd = new FunctionDescriptor(parsed);

        Invoker invoker = new Invoker(fd, callback);
        invoker.init();

        List args = new ArrayList();

        args.add("WOOT!");
        args.add(new Long(3));
        args.add(null);
        args.add(new Double(1.5));
        args.add(new BigDecimal(7));

        callback.setArgs(args);
        invoker.exec();

        assertEquals("Foo: 'WOOT!' 3 'null' 1.5 7", callback.resultAsString());

        args.clear();
        args.add("Bang!");
        args.add(new Long(7));
        args.add("Pow!");
        args.add(null);
        args.add(null);

        callback.setArgs(args);
        invoker.exec();

        assertEquals("Foo: 'Bang!' 7 'Pow!' null null", callback
                .resultAsString());

    }

    public void testResultSetSimulation() throws Exception {
        TestCallback callback = new TestCallback();

        String funcName = TestFunction.class.getName() + ".grayTones";
        
        ParsedFunction parsed = new ParsedFunction(funcName);
        FunctionDescriptor fd = new FunctionDescriptor(parsed);

        Invoker invoker = new Invoker(fd, callback);
        invoker.init();
        callback.setArgs(new ArrayList());
        invoker.exec();
        Object result = callback.result();

        assertEquals(true, result instanceof ResultSet);
        ResultSet expected = new TestFunction().grayTones();
        assertEquals(expected.toString(), result.toString());
    }

}
