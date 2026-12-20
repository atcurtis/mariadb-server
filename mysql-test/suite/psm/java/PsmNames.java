/* For the tests of EXTERNAL NAME */

public class PsmNames {
    private final int n;

    public PsmNames() { n = 10; }
    private PsmNames(int n) { this.n = n; }

    // Overloaded
    public static String over() { return "no parameter"; }
    public static String over(int a) { return "int"; }
    public static String over(int a, int b) { return "int, int"; }
    public static String over(int a, String b) { return "int, String"; }
    public static String over(int a, int b, int c) { return "int, int, int"; }

    // Only one of them is static
    public static String mixed() { return "static"; }
    public String mixed(int a) { return "instance " + (n + a); }

    public int instance(int a) { return n + a; }
    static int notPublic(int a) { return a; }
    private static int isPrivate(int a) { return a; }
    public static final int field = 1;

    public static class Nested {
        public static int same(int a) { return a; }
    }

    static class NotPublic {
        public static int same(int a) { return a; }
    }

    public static class NoDefault {
        public NoDefault(int a) { }
        public int same(int a) { return a; }
    }

    public static class Throws {
        public Throws() { throw new IllegalStateException("in the constructor"); }
        public int same(int a) { return a; }
    }

    public static class ThrowsStatic {
        static { if (true) throw new IllegalStateException("in the class"); }
        public static int same(int a) { return a; }
    }

    public abstract static class Abstract {
        public int same(int a) { return a; }
    }

    // The compiler adds a method to the public class
    abstract static class Base {
        public int same(int a) { return a; }
    }
    public static class Inherits extends Base {
        public int same(String a) { return -1; }
    }

    // The compiler adds a second method compareTo(Object)
    public static class Bridge implements Comparable<String> {
        public int compareTo(String other) { return "b".compareTo(other); }
    }
}
