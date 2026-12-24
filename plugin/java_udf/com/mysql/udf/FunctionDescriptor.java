package com.mysql.udf;

import java.lang.reflect.Method;
import java.lang.reflect.Modifier;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.Comparator;
import java.util.List;
import java.util.Map;
import java.util.concurrent.ConcurrentHashMap;

/**
 * The class and the methods which an external name stands for. All routines and
 * sessions with this name and no libraries use the same object.
 */
public class FunctionDescriptor {

    private final ParsedFunction parsedFunction;

    private final ClassLoader loader;

    private Class functionClass;

    private List<Method> jmethods;

    private final Map<Integer, Method> methodsByCount =
            new ConcurrentHashMap<Integer, Method>();

    public FunctionDescriptor(ParsedFunction parsedFunction) {
        this(parsedFunction, FunctionDescriptor.class.getClassLoader());
    }

    /**
     * The class is looked up with the loader, which for a routine with
     * libraries is the one of its USING list.
     */
    public FunctionDescriptor(ParsedFunction parsedFunction,
            ClassLoader loader) {
        this.parsedFunction = parsedFunction;
        this.loader = loader;
    }

    public ClassLoader loader() {
        return loader;
    }

    /**
     * The method for a routine with this number of parameters. The number is
     * negative if it is not known.
     */
    public Method getMethod(int argumentCount) {
        Method method = methodsByCount.get(argumentCount);
        if (method == null) {
            method = findMethod(argumentCount);
            methodsByCount.put(argumentCount, method);
        }
        return method;
    }

    private Method findMethod(int argumentCount) {
        List<Method> candidates = new ArrayList<Method>();
        for (Method method : getMethods()) {
            if (argumentCount < 0
                    || argumentCount == method.getParameterTypes().length) {
                candidates.add(method);
            }
        }
        if (candidates.size() > 1) {
            throw new UDFException("There is more than one method " + this
                    + " with this number of parameters. The external name must have"
                    + " their types, as in " + example(candidates.get(0)));
        }
        if (candidates.isEmpty()) {
            throw new UDFException("The method " + example(getMethods().get(0))
                    + " does not have the number of parameters of the routine, "
                    + argumentCount);
        }
        return candidates.get(0);
    }

    private String example(Method method) {
        StringBuilder buf = new StringBuilder(parsedFunction.getClassName())
                .append('.').append(method.getName()).append('(');
        String separator = "";
        for (Class type : method.getParameterTypes()) {
            buf.append(separator).append(type.getTypeName());
            separator = ", ";
        }
        return buf.append(')').toString();
    }

    public Object newInstance() {
        try {
            return getCls().getConstructor().newInstance();
        } catch (NoSuchMethodException e) {
            throw new UDFException("The class " + parsedFunction.getClassName()
                    + " has no public constructor without parameters");
        } catch (Exception e) {
            throw UDFException.toRuntime(e);
        }
    }

    public Class getArgumentClass(int argIndex) {
        return getMethod(-1).getParameterTypes()[argIndex];
    }

    private synchronized Class getCls() {
        if (functionClass == null) {
            Class cls;
            try {
                /* Static initialisers run in the call, without this lock */
                cls = Class.forName(parsedFunction.getClassName(), false,
                        loader);
            } catch (ClassNotFoundException e) {
                throw new UDFException("The class path has no class "
                        + parsedFunction.getClassName());
            }
            if (!Modifier.isPublic(cls.getModifiers())) {
                throw new UDFException("The class "
                        + parsedFunction.getClassName() + " is not public");
            }
            functionClass = cls;
        }
        return functionClass;
    }

    /**
     * The compiler adds bridge methods for generic ones, which stay out. It also
     * adds one for a method of a class which is not public. That one is needed.
     */
    private static boolean isOnlyBridge(Method bridge, Method[] all) {
        if (!bridge.isBridge()) {
            return false;
        }
        for (Method method : all) {
            if (!method.isBridge() && method.getName().equals(bridge.getName())
                    && accepts(bridge.getParameterTypes(),
                            method.getParameterTypes())) {
                return true;
            }
        }
        return false;
    }

    private static boolean accepts(Class[] general, Class[] special) {
        if (general.length != special.length) {
            return false;
        }
        for (int i = 0; i < general.length; i++) {
            if (!general[i].isAssignableFrom(special[i])) {
                return false;
            }
        }
        return true;
    }

    private synchronized List<Method> getMethods() {
        if (jmethods == null) {
            String methodName = parsedFunction.getMethodName();
            Class[] argClasses = parsedFunction.argClasses();
            List<Method> found = new ArrayList<Method>();
            Method[] all = getCls().getMethods();
            for (Method method : all) {
                if (methodName.equals(method.getName())
                        && !isOnlyBridge(method, all)
                        && (argClasses == null || Arrays.equals(argClasses,
                                method.getParameterTypes()))) {
                    found.add(method);
                }
            }
            if (found.isEmpty()) {
                throw new UDFException("There is no public method " + this);
            }
            /* Reflection has no fixed order, but an error message should */
            found.sort(Comparator.comparing(Method::toString));
            jmethods = found;
        }
        return jmethods;
    }

    /** Throws an exception if the class or the method does not exist. */
    void check() {
        getMethods();
    }

    public String toString() {
        StringBuilder buf = new StringBuilder(parsedFunction.getClassName())
                .append('.').append(parsedFunction.getMethodName());
        if (parsedFunction.getArglist() != null) {
            buf.append('(').append(
                    String.join(", ", parsedFunction.getArglist())).append(')');
        }
        return buf.toString();
    }
}
