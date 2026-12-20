package com.mysql.udf;

import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;
import java.util.Map;
import java.util.concurrent.ConcurrentHashMap;

public class UDFModule {

    private List initParams;

    private Map invokers;

    public UDFModule() {
        this.invokers = new ConcurrentHashMap();
    }

    public void init(String[] params) {
        initParams = Arrays.asList(params);
    }

    /**
     * Many sessions can be here at the same time. No lock is held while a class
     * is loaded, as KILL can not stop a session which waits for one.
     */
    public FunctionDescriptor find(String sql03FuncName) {
        FunctionDescriptor fd = (FunctionDescriptor) invokers
                .get(sql03FuncName);
        if (fd == null) {
            ParsedFunction parsed = new ParsedFunction(sql03FuncName);
            if (parsed.getJarid() != null) {
                throw new UDFException("The external name can not have a jar: "
                        + sql03FuncName);
            }
            fd = new FunctionDescriptor(parsed);
            fd.check();
            invokers.put(sql03FuncName, fd);
        }
        return fd;
    }

    public void fini() {
        // will this ever do anything?
    }

    public List getInitParams() {
        return new ArrayList(initParams);
    }
}
