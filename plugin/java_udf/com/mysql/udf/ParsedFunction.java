package com.mysql.udf;

import java.lang.reflect.Array;

public class ParsedFunction {
    private String jarid;

    public String className;

    private String methodName;

    private String[] arglist;

    public ParsedFunction(String name) {
        String remainder = parseJarId(name.trim());
        remainder = parseClassAndMethodName(remainder);
        remainder = parseParams(remainder);
        if (remainder.length() > 0) {
            throw new UDFException("remaining text: " + remainder);
        }
    }

    private String parseJarId(String name) {
        int colonIndex = name.indexOf(':');
        if (colonIndex != name.lastIndexOf(':')) {
            throw new UDFException("invalid external name: " + name);
        }
        if (colonIndex > 0) {
            jarid = name.substring(0, colonIndex);
        }
        return name.substring(colonIndex + 1);

    }

    private String parseClassAndMethodName(String name) {
        int parenIndex = name.indexOf('(');
        String classsNamePlusMethod;
        if (parenIndex < 0) {
            classsNamePlusMethod = name;
        } else {
            classsNamePlusMethod = name.substring(0, parenIndex);
        }

        int methodIdx = classsNamePlusMethod.lastIndexOf('.');
        if (methodIdx <= 0 || methodIdx == classsNamePlusMethod.length() - 1) {
            String msg = "can't parse class and method name: "
                    + classsNamePlusMethod;
            throw new UDFException(msg);
        }
        className = classsNamePlusMethod.substring(0, methodIdx);
        methodName = classsNamePlusMethod.substring(methodIdx + 1);

        return parenIndex < 0 ? "" : name.substring(parenIndex);
    }

    private String parseParams(String remainder) {
        int parenIndex = remainder.indexOf('(');
        int closeIndex = remainder.indexOf(')');
        if (parenIndex < 0 || closeIndex < 0) {
            return remainder;
        }

        String stripParens = remainder.substring(parenIndex + 1, closeIndex);
        if (stripParens.length() != 0) {
            arglist = stripParens.split(",");
        } else {
            arglist = new String[0];
        }
        for (int i = 0; i < arglist.length; i++) {
            arglist[i] = arglist[i].trim();
        }
        
        return remainder.substring(closeIndex + 1, remainder.length());
    }

    public String[] getArglist() {
        return arglist;
    }

    public String getClassName() {
        return className;
    }

    public String getJarid() {
        return jarid;
    }

    public String getMethodName() {
        return methodName;
    }

    public Class[] argClasses() {
        if (arglist == null) {
            return null;
        }
        Class[] argClasses = new Class[arglist.length];
        for (int i = 0; i < arglist.length; i++) {
            String type = arglist[i];
            int arrayCount = 0;
            while (type.endsWith("[]")) {
                arrayCount++;
                type = type.substring(0, type.length() - 2);
            }

            argClasses[i] = ParameterClassFinder.getClassForType(type);

            if (arrayCount > 0) {
                argClasses[i] = Array.newInstance(argClasses[i],
                        new int[arrayCount]).getClass();
            }
        }
        return argClasses;
    }
}
