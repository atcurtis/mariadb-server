package com.mysql.udf.example;

import java.sql.ResultSet;

import com.mysql.udf.util.SimpleResultSet;

public class Primes {

    public static boolean isPrime(long candidate) {
        if (candidate < 2) {
            return false;
        }
        if (candidate == 2) {
            return true;
        }
        if (candidate % 2 == 0) {
            return false;
        }
        if (candidate < 9) {
            return true;
        }
        long max = (long) (Math.sqrt(candidate) + 1);
        for (long l = 3; l <= max; l += 2) {
            if (candidate % l == 0) {
                return false;
            }
        }
        return true;
    }

    public static ResultSet upTo(int max) {
        SimpleResultSet primes = new SimpleResultSet(new String[] { "Primes" });
        if (max >= 2) {
            primes.addRow(new Object[] { new Integer(2) });
        }
        for (int candidate = 3; candidate <= max; candidate += 2) {
            if (isPrime(candidate)) {
                primes.addRow(new Object[] { new Integer(candidate) });
            }
        }
        return primes;
    }
}
