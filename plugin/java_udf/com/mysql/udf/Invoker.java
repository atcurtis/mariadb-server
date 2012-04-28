package com.mysql.udf;

public class Invoker implements Context {

    private Object instance;

    private DataMarshal marshal;

    public Invoker(FunctionDescriptor fd, long ptr) {
        this(fd, new NativeUDFCallback(ptr));
    }

    public Invoker(FunctionDescriptor fd, UDFCallback callback) {
        // System.err.println("JAVA: invoker <init>");
        this.marshal = new DataMarshal(fd, callback);
        if (!fd.isStatic()) {
            this.instance = marshal.newInstance();
        }
    }

    public void reset(UDFCallback callback) {
        marshal.setCallback(callback);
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
        if (instance instanceof LifeCycle) {
            ((LifeCycle) instance).destroy();
        }
    }
}
