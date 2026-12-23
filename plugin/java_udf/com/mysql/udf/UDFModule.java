package com.mysql.udf;

import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;
import java.util.Map;
import java.util.concurrent.ConcurrentHashMap;

import org.mariadb.psm.library.LibraryException;
import org.mariadb.psm.library.LibraryLoaders;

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
        return find(sql03FuncName, new String[0]);
    }

    /**
     * With libraries, each db + "\0" + name in USING order, the descriptor is
     * a new one, of the class loader for the list: LibraryLoaders.release()
     * gives that back when the routine is released.
     */
    public FunctionDescriptor find(String sql03FuncName, String[] libraries) {
        if (libraries.length > 0) {
            ParsedFunction parsed = new ParsedFunction(sql03FuncName);
            if (parsed.getJarid() != null) {
                throw new UDFException("The external name can not have a jar: "
                        + sql03FuncName);
            }
            ClassLoader loader;
            try {
                loader = LibraryLoaders.acquire(libraries);
            } catch (LibraryException e) {
                throw new UDFException(e.getMessage());
            }
            FunctionDescriptor fd = new FunctionDescriptor(parsed, loader);
            try {
                fd.check();
            } catch (RuntimeException | Error e) {
                LibraryLoaders.release(loader);
                throw e;
            }
            return fd;
        }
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
