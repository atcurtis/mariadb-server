/* psm_lib_d.jar, whose Class-Path names a jar outside psm_library_dir */
public class PsmLibD {
    public static String answer() {
        return "d:" + PsmLibB.name();
    }
}
