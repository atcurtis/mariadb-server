package com.mysql.udf;

import java.lang.reflect.Method;
import java.lang.reflect.Modifier;
import java.util.ArrayList;
import java.util.List;

public class FunctionDescriptor {

    private ParsedFunction parsedFunction;

    private Class functionClass;

    private Method[] jmethods;

    private int numberOfArgs;

    private Method methodToExecute;

    public FunctionDescriptor() {
        // do we need a no-arg constructor?
    }

    public FunctionDescriptor(ParsedFunction parsedFunction) {
        this.parsedFunction = parsedFunction;
        if (this.parsedFunction.getArglist() == null) {
            this.numberOfArgs = Integer.MIN_VALUE;
        } else {
            this.numberOfArgs = parsedFunction.getArglist().length;
        }
    }

    public synchronized void setArgumentCount(int argumentCount) {
        if (numberOfArgs < 0) {
            numberOfArgs = argumentCount;
        }
        if (numberOfArgs != argumentCount) {
            String msg = "Number of arguments expected: " + numberOfArgs
                    + " but was: " + argumentCount;
            throw new UDFException(msg);
        }
    }

    private synchronized Method getMethodToExecute() {
        if (methodToExecute == null) {
            List candidates = new ArrayList();
            for (int i = 0; i < getMethods().length; i++) {
                Method method = getMethods()[i];
                if (numberOfArgs < 0
                        || numberOfArgs == method.getParameterTypes().length) {
                    candidates.add(method);
                }
            }
            // should this be (candidates.size() != 1) ?
            if (candidates.size() > 1) {
                throw new UDFException("Not implemented");
            }
            methodToExecute = getMethods()[0];
        }
        return methodToExecute;
    }

    public Object newInstance() {
        try {
            return getCls().newInstance();
        } catch (Exception e) {
            throw UDFException.toRuntime(e);
        }
    }

    public int numberOfArguments() {
        int rv = getMethodToExecute().getParameterTypes().length;
        // System.err.println("JAVA: FunctionDescriptor.numberOfArguments()=="
        // + rv);
        return rv;
    }

    public Class getArgumentClass(int argIndex) {
        return getMethodToExecute().getParameterTypes()[argIndex];
    }

    private synchronized Class getCls() {
        if (functionClass == null) {
            try {
                functionClass = Class.forName(parsedFunction.getClassName());
            } catch (ClassNotFoundException e) {
                throw new UDFException(e);
            }
        }
        return functionClass;
    }

    private synchronized Method[] getMethods() {
        if (jmethods == null) {
            String methodName = parsedFunction.getMethodName();
            if (parsedFunction.getArglist() != null) {
                Method meth;
                try {
                    Class[] argClasses = parsedFunction.argClasses();
                    meth = getCls().getMethod(methodName, argClasses);
                } catch (Exception e) {
                    throw UDFException.toRuntime(e);
                }
                jmethods = new Method[] { meth };
            } else {
                Method[] allMethods = getCls().getMethods();
                List methlist = new java.util.ArrayList();
                for (int i = 0; i < allMethods.length; i++)
                    if (methodName.equals(allMethods[i].getName()))
                        methlist.add(allMethods[i]);
                if (methlist.size() == 0) {
                    throw new UDFException("No methods found\n");
                }
                jmethods = (Method[]) methlist.toArray(new Method[methlist
                        .size()]);
            }
        }
        return jmethods;
    }

    public Object invoke(Object instance, Object[] callingArguments) {
        try {
            return getMethodToExecute().invoke(instance, callingArguments);
        } catch (Exception e) {
            throw UDFException.toRuntime(e);
        }
    }

    boolean isStatic() {
        return Modifier.isStatic(getMethodToExecute().getModifiers());
    }
}
