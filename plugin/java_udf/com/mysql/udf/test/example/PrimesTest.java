package com.mysql.udf.test.example;

import java.sql.ResultSet;
import java.sql.ResultSetMetaData;
import java.sql.SQLException;
import java.util.ArrayList;
import java.util.List;

import junit.framework.TestCase;

import org.example.mysql.udf.Primes;

import com.mysql.udf.util.Misc;

public class PrimesTest extends TestCase {

    public void testIsPrime() {
        assertEquals(false, Primes.isPrime(-3));
        assertEquals(false, Primes.isPrime(-2));
        assertEquals(false, Primes.isPrime(-1));
        assertEquals(false, Primes.isPrime(0));
        assertEquals(false, Primes.isPrime(1));
        assertEquals(true, Primes.isPrime(2));
        assertEquals(true, Primes.isPrime(3));
        assertEquals(false, Primes.isPrime(4));
        assertEquals(true, Primes.isPrime(5));
        assertEquals(false, Primes.isPrime(6));
        assertEquals(true, Primes.isPrime(7));
        assertEquals(false, Primes.isPrime(8));
        assertEquals(false, Primes.isPrime(9));
        assertEquals(false, Primes.isPrime(10));
        assertEquals(true, Primes.isPrime(11));
        assertEquals(false, Primes.isPrime(12));
        assertEquals(true, Primes.isPrime(13));
        assertEquals(true, Primes.isPrime(1723));
        assertEquals(false, Primes.isPrime(2317));
        assertEquals(true, Primes.isPrime(4211));
    }

    public void testPrimesLessThan() throws SQLException {
        ResultSet rs = Primes.upTo(100);

        final ResultSetMetaData metaData = rs.getMetaData();
        int colcount = metaData.getColumnCount();
        assertEquals(1, colcount);
        assertEquals("Primes", metaData.getColumnLabel(1));
        assertEquals(2, metaData.getColumnDisplaySize(1));

        List primes = new ArrayList();
        while (rs.next()) {
            primes.add(rs.getString(1));
        }

        String sprimes = Misc.collectionToString(primes);

        assertEquals(sprimes, 25, primes.size());
        assertEquals(sprimes, true, primes.contains("2"));
        assertEquals(sprimes, true, primes.contains("3"));
        assertEquals(sprimes, true, primes.contains("5"));
        assertEquals(sprimes, true, primes.contains("7"));
        assertEquals(sprimes, true, primes.contains("97"));

        assertEquals(sprimes, false, primes.contains(null));
        assertEquals(sprimes, false, primes.contains("1"));
        assertEquals(sprimes, false, primes.contains("4"));
        assertEquals(sprimes, false, primes.contains("9"));
        assertEquals(sprimes, false, primes.contains("99"));
        assertEquals(sprimes, false, primes.contains("100"));
    }
}
