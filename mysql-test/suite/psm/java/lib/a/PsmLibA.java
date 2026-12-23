/* A class of the test library psm_lib_a.jar, which needs psm_lib_b.jar */
public class PsmLibA {
    public static String answer() {
        return "a:" + PsmLibB.name();
    }
}
