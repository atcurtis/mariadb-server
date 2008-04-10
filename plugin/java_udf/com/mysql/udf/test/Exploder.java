package com.mysql.udf.test;

import java.io.IOException;

public class Exploder {
    public static String thisMethodWillExplode(String str) throws IOException {
        throw new IOException("BOOM: " + str);
    }
}
