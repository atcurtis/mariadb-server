import java.math.BigDecimal;

/* Values between SQL and Java */

public class PsmTypes {
    private static String text(Object a) {
        if (a == null) return "null";
        String value;
        if (a instanceof byte[]) {
            StringBuilder buf = new StringBuilder();
            for (byte b : (byte[]) a) buf.append(String.format("%02X", b));
            value = buf.toString();
        } else {
            value = a.toString();
        }
        return a.getClass().getSimpleName() + " " + value;
    }

    public static String show(long a) { return text(a); }
    public static String show(int a) { return text(a); }
    public static String show(short a) { return text(a); }
    public static String show(byte a) { return text(a); }
    public static String show(boolean a) { return text(a); }
    public static String show(double a) { return text(a); }
    public static String show(float a) { return text(a); }
    public static String show(Long a) { return text(a); }
    public static String show(Integer a) { return text(a); }
    public static String show(Short a) { return text(a); }
    public static String show(Byte a) { return text(a); }
    public static String show(Boolean a) { return text(a); }
    public static String show(Double a) { return text(a); }
    public static String show(Float a) { return text(a); }
    public static String show(BigDecimal a) { return text(a); }
    public static String show(String a) { return text(a); }
    public static String show(byte[] a) { return text(a); }
    public static String show(Object a) { return text(a); }
    public static String show(java.util.Date a) { return text(a); }
    public static String show(char a) { return text(a); }

    // The same value comes back
    public static String same(String a) { return a; }
    public static byte[] sameBytes(byte[] a) { return a; }
    public static Object sameObject(Object a) { return a; }
    public static String codePoints(String a) {
        StringBuilder buf = new StringBuilder();
        a.codePoints().forEach(c -> buf.append(Integer.toHexString(c)).append(' '));
        return buf.toString();
    }
    public static String unpaired() { return "a\ud800b\udc00"; }

    // A result of each class
    public static Object make(String what) {
        switch (what) {
        case "Byte": return (byte) -128;
        case "Short": return (short) -32768;
        case "Integer": return Integer.MIN_VALUE;
        case "Long": return Long.MIN_VALUE;
        case "Boolean": return true;
        case "Float": return 1.5f;
        case "Double": return Math.PI;
        case "NaN": return Double.NaN;
        case "BigDecimal": return new BigDecimal("12345678901234567890.123456789");
        case "BigDecimal 1E+3": return new BigDecimal("1E+3");
        case "BigDecimal 1E-2000000000": return new BigDecimal("1E-2000000000");
        case "BigInteger": return new java.math.BigInteger("18446744073709551615");
        case "Character": return '\u20ac';
        case "StringBuilder": return new StringBuilder("text");
        case "byte[]": return new byte[] { 0, 65, -1 };
        case "java.sql.Date": return java.sql.Date.valueOf("2026-12-20");
        case "java.sql.Time": return java.sql.Time.valueOf("23:59:58");
        case "java.sql.Timestamp": return java.sql.Timestamp.valueOf("2026-12-20 23:59:58.123456");
        case "LocalDate": return java.time.LocalDate.of(2026, 12, 20);
        case "LocalTime": return java.time.LocalTime.of(10, 15);
        case "LocalDateTime": return java.time.LocalDateTime.of(2026, 12, 20, 10, 15);
        case "LocalDateTime nanos": return java.time.LocalDateTime.of(2026, 12, 20, 10, 15, 1, 123456789);
        case "int[]": return new int[] { 1, 2 };
        case "String[]": return new String[] { "a" };
        case "Clob": return java.lang.reflect.Proxy.newProxyInstance(PsmTypes.class.getClassLoader(),
                new Class[] { java.sql.Clob.class }, (proxy, method, args) -> "a clob");
        case "UUID": return new java.util.UUID(1, 2);
        }
        return null;
    }
    public static void nothing() { }
    public static int one() { return 1; }

    // INOUT
    public static void inc(long[] a, int[] b, short[] c, byte[][] d, Byte[] e) {
        a[0]++; b[0]++; c[0]++; d[0][0]++; e[0]++;
    }
    public static void inc(double[] a, float[] b, BigDecimal[] c, String[] d, boolean[] e) {
        a[0] += 0.5; b[0] += 0.5f; c[0] = c[0].add(new BigDecimal("0.01")); d[0] += "!"; e[0] = !e[0];
    }
    public static void inc(Long[] a, Integer[] b, Short[] c, Double[] d, Object[] e) {
        a[0] = a[0] == null ? 1L : null; b[0] = b[0] == null ? 2 : null;
        c[0] = c[0] == null ? (short) 3 : null; d[0] = d[0] == null ? 4.5 : null;
        e[0] = e[0] == null ? "was null" : null;
    }
    public static void noElement(int[][] a) { }
}
