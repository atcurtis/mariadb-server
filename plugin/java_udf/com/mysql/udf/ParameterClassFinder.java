package com.mysql.udf;

import java.util.HashMap;
import java.util.Map;

public class ParameterClassFinder {
    private static Map primativeClasses;
    static {
        primativeClasses = new HashMap();
        primativeClasses.put("int", Integer.TYPE);
        primativeClasses.put("long", Long.TYPE);
        primativeClasses.put("short", Short.TYPE);
        primativeClasses.put("char", Character.TYPE);
        primativeClasses.put("byte", Byte.TYPE);
        primativeClasses.put("boolean", Boolean.TYPE);
        primativeClasses.put("float", Float.TYPE);
        primativeClasses.put("double", Double.TYPE);
    }

    public static Class getClassForType(String type) {
        Class primativeClass = (Class) primativeClasses.get(type);
        if (primativeClass != null) {
            return primativeClass;
        }

        try {
            return Class.forName(type);
        } catch (ClassNotFoundException e) {
            throw new UDFException("The class path has no class " + type);
        }
    }
}
