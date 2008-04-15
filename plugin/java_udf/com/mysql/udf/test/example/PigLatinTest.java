package com.mysql.udf.test.example;

import junit.framework.TestCase;

import org.example.mysql.udf.PigLatin;

public class PigLatinTest extends TestCase {

    private void check(String english, String pigLatin) {
        assertEquals(pigLatin, PigLatin.toPigLatin(english));
    }

    public void testPigLatin() {
        check("foo", "oofay");

        check("I", "Iway");
        check("is an", "isway anway");

        check("slow", "owslay");
        check("pnumonia", "umoniapnay");
        check("knock", "ockknay");
        check("write", "itewray");
        check("string", "ingstray");
        check("question", "estionquay");
        check("you system", "ouyay ystemsay");

        check("Pig Latin", "Igpay Atinlay");
        check("Pig Latin.", "Igpay Atinlay.");
        check("Pig ... Latin.", "Igpay ... Atinlay.");
        check("be 40 Pig ... Latin.", "ebay 40 Igpay ... Atinlay.");

        check("THIS IS A TEST", "ISTHAY ISWAY AWAY ESTTAY");

        // from: http://en.wikipedia.org/wiki/Pig_Latin
        String english = "This is an example of Pig Latin. As you can see, it is silly, but sort of fun for children.";
        String pigLatin = "Isthay isway anway exampleway ofway Igpay Atinlay. Asway ouyay ancay eesay, itway isway illysay, utbay ortsay ofway unfay orfay ildrenchay.";
        check(english, pigLatin);
    }
}
