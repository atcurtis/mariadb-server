package com.mysql.udf;

public class Invoker implements Context {

    private Object instance;

    private DataMarshal marshal;

    private final ClassLoader loader;

    public Invoker(FunctionDescriptor fd, long ptr) {
        this(fd, new NativeUDFCallback(ptr));
    }

    public Invoker(FunctionDescriptor fd, UDFCallback callback) {
        // System.err.println("JAVA: invoker <init>");
        this.loader = fd.loader();
        setClassLoader();
        this.marshal = new DataMarshal(fd, callback);
        this.instance = marshal.newInstance();
    }

    /**
     * Many libraries use the class loader of the thread. A thread of the server
     * has none, and is a new one for Java in each call. It gets the routine's,
     * which has the routine's libraries.
     */
    private void setClassLoader() {
        Thread thread = Thread.currentThread();
        if (thread.getContextClassLoader() == null) {
            thread.setContextClassLoader(loader);
        }
    }

    public void reset(UDFCallback callback) {
        setClassLoader();
        marshal.setCallback(callback);
        if (instance == null) {
            /* This method may be the first one which is not static */
            instance = marshal.newInstance();
            init();
        }
    }

    public void init() {
        // System.err.println("JAVA: invoker.init");
        if (instance instanceof LifeCycle) {
            ((LifeCycle) instance).init(this);
        }
    }

    public void exec() {
        // System.err.println("JAVA: invoker.exec");
        Object result = marshal.invoke(instance);
        marshal.storeResult(result);
    }

    public void fini() {
        // System.err.println("JAVA: invoker.fini");
        setClassLoader();
        if (instance instanceof LifeCycle) {
            ((LifeCycle) instance).destroy();
        }
    }
}
