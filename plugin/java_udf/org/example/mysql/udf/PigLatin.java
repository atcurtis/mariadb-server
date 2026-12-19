package org.example.mysql.udf;

public class PigLatin {

    public static String toPigLatin(String english) {
        if (english == null) {
            return null;
        }
        boolean allUpper = allUpper(english);

        String[] words = english.split(" ");

        StringBuffer pigLatin = new StringBuffer();

        for (int i = 0; i < words.length; i++) {
            pigLatin.append(pigLatinizeWord(words[i], allUpper));
            pigLatin.append(" ");
        }

        return pigLatin.toString().trim();
    }

    private static boolean allUpper(String english) {
        if (english.length() < 2) {
            // "I" becomes 'Iway"
            return false;
        }
        for (int i = 0; i < english.length(); i++) {
            char c = english.charAt(i);
            if (Character.isLetter(c) && Character.isLowerCase(c)) {
                return false;
            }
        }
        return true;
    }

    private static String pigLatinizeWord(String word, boolean allUpper) {
        if (word.length() == 0) {
            return word;
        }

        String pre_punctuation = "";
        while (word.length() > 0) {
            char firstChar = word.charAt(0);
            if (Character.isLetter(firstChar)) {
                break;
            }
            pre_punctuation += word.charAt(0);
            word = word.substring(1);
        }

        if (word.length() == 0) {
            // this was pure punctuation String like "..." or "-" or "23"
            return pre_punctuation;
        }

        String post_punctuation = "";
        while (word.length() > 0) {
            char lastChar = word.charAt(word.length() - 1);
            if (Character.isLetter(lastChar)) {
                break;
            }
            post_punctuation = word.charAt(word.length() - 1)
                    + post_punctuation;
            word = word.substring(0, word.length() - 1);
        }

        boolean capitalize = false;
        if (!allUpper) {
            capitalize = Character.isUpperCase(word.charAt(0));
            word = word.toLowerCase();
        }

        String vowels = "aeiouAEIOU"; // no 'y' as the first letter
        int offset = 0;
        while (vowels.indexOf(word.charAt(offset)) < 0) {
            if (offset == 0) {
                vowels += "yY"; // but is a vowel as the second letter;
            }
            offset++;
        }

        // queen -> eenquay
        if (offset == 1 && word.length() > 2
                && Character.toLowerCase(word.charAt(0)) == 'q'
                && Character.toLowerCase(word.charAt(1)) == 'u') {
            offset = 2;
        }

        String suffix;
        if (offset == 0) {
            suffix = (allUpper) ? "WAY" : "way";
        } else {
            suffix = (allUpper) ? "AY" : "ay";
        }

        String pigLatin = word.substring(offset) + word.substring(0, offset)
                + suffix;

        if (capitalize) {
            pigLatin = Character.toUpperCase(pigLatin.charAt(0))
                    + pigLatin.substring(1);
        }

        return pre_punctuation + pigLatin + post_punctuation;
    }

    private PigLatin(String foo) {
        // this constructor is here just to try to throw a spanner in the gears
    }
}
