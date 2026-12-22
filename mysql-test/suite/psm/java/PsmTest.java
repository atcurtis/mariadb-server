/* Routines for the tests of LANGUAGE Java */

public class PsmTest {
    private static volatile long n;
    private static Thread background;

    public static int same(int a) { return a; }

    // The process which runs it, fenced or the server
    public static long pid(int a) { return ProcessHandle.current().pid(); }

    // What a routine should not do

    public static int exit(int a) { System.exit(a); return 1; }
    public static int halt(int a) { Runtime.getRuntime().halt(a); return 1; }

    public static String exitInTry(int a) {
        try {
            System.exit(a);
        } catch (Throwable t) {
            return "caught";
        } finally {
            n++;
        }
        return "not reached";
    }

    public static int hook(int a) {
        Runtime.getRuntime().addShutdownHook(new Thread());
        return a;
    }

    public static int fail(int a) { throw new IllegalStateException("number " + a); }
    public static int failChecked(int a) throws Exception { throw new java.io.IOException("number " + a); }
    public static int failError(int a) { throw new AssertionError("number " + a); }

    public static int failText(int a) {
        throw new IllegalStateException(a == 0 ? null : a == 1 ? "\n" : "line 1\nline 2 \u20ac %s\n \n");
    }

    /** The text of the error never comes */
    public static int failHangs(int a) {
        throw new IllegalStateException() {
            public String getMessage() { while (true) n++; }
        };
    }

    public static class SlowStart {
        static {
            try {
                Thread.sleep(15000);
            } catch (InterruptedException e) {
                n++;
            }
        }
        public static int same(int a) { return a; }
    }

    // Libraries use this class loader to find files and classes

    public static class Loader implements com.mysql.udf.LifeCycle {
        private static final String inStatic = find();
        private final String inConstructor = find();
        private String inInit;

        private static String find() {
            return String.valueOf(Thread.currentThread().getContextClassLoader()
                    .getResource("PsmTest.class") != null);
        }
        public void init(com.mysql.udf.Context context) { inInit = find(); }
        public void destroy() { find(); }
        public String get() {
            return inStatic + " " + inConstructor + " " + inInit + " " + find();
        }
    }

    public static int deep(int a) { return deep(a + 1) + 1; }

    public static String deepCaught(int a) {
        try {
            return "" + deep(a);
        } catch (StackOverflowError e) {
            return "caught";
        }
    }

    public static int memory(int a) {
        java.util.List<byte[]> all = new java.util.ArrayList<byte[]>();
        while (true) all.add(new byte[1 << 20]);
    }

    // Until it is killed

    public static int loop(int a) { while (true) n++; }

    public static int loopCatches(int a) {
        while (true) {
            try {
                while (true) n++;
            } catch (Throwable t) {
                if (--a < 0) throw t;
            }
        }
    }

    public static int sleep(int a) throws Exception { Thread.sleep(a * 1000L); return a; }

    // For a KILL in the moment when it returns

    public static int spin(int a) {
        long end = System.nanoTime() + a * 1000000L;
        while (System.nanoTime() < end) n++;
        return a;
    }

    public static int locked(int a) {
        synchronized (PsmTest.class) { while (true) n++; }
    }

    // A thread which goes on after the call

    public static int start(int a) {
        background = new Thread() { public void run() { while (true) n++; } };
        background.start();
        return background.isDaemon() ? 1 : 0;
    }

    public static int startFails(int a) throws Exception {
        Thread t = new Thread() { public void run() { throw new IllegalStateException("in a thread"); } };
        t.setUncaughtExceptionHandler(new Thread.UncaughtExceptionHandler() {
            public void uncaughtException(Thread t, Throwable e) { n = -1; }
        });
        t.start();
        t.join();
        return (int) n;
    }
}
