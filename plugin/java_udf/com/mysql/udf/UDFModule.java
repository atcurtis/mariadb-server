package com.mysql.udf;

import java.util.ArrayList;
import java.util.Arrays;
import java.util.HashMap;
import java.util.List;
import java.util.Map;

public class UDFModule {

    private List initParams;

    private Map invokers;

    public UDFModule() {
        this.invokers = new HashMap();
    }

    public void init(String[] params) {
        initParams = Arrays.asList(params);
    }

    public synchronized FunctionDescriptor find(String sql03FuncName) {
        FunctionDescriptor fd = (FunctionDescriptor) invokers
                .get(sql03FuncName);
        if (fd == null) {
            ParsedFunction parsed = new ParsedFunction(sql03FuncName);
            fd = new FunctionDescriptor(parsed);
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
