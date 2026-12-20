import com.mysql.udf.Context;
import com.mysql.udf.LifeCycle;

/* One object for each statement */

public class PsmLife implements LifeCycle {
    private static final StringBuffer log = new StringBuffer();
    private static int calls;
    private int n;

    public void init(Context context) { log.append("init "); }
    public void destroy() { log.append("destroy(" + n + ") "); }

    public int count(int a) { return ++n; }
    public static synchronized int countStatic() { return ++calls; }
    public int fail(int a) { n++; throw new IllegalStateException("fail"); }

    public static String getLog() {
        String text = log.toString().trim();
        log.setLength(0);
        return text;
    }

    public static class InitFails implements LifeCycle {
        public void init(Context context) { log.append("init "); throw new IllegalStateException("in init"); }
        public void destroy() { log.append("destroy "); }
        public int count(int a) { return a; }
    }

    public static class DestroyFails implements LifeCycle {
        public void init(Context context) { }
        public void destroy() { log.append("destroy "); throw new IllegalStateException("in destroy"); }
        public int count(int a) { return a; }
    }

    public static class DestroyHangs implements LifeCycle {
        public void init(Context context) { }
        public void destroy() { while (true) calls++; }
        public int count(int a) { return a; }
    }
}
