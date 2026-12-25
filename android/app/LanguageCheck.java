package org.splitsecond.port;
import java.util.Locale;
public final class LanguageCheck {
    static void check(boolean value) { if (!value) throw new AssertionError(); }
    public static void main(String[] args) {
        String[][] locales = {{"en", "english"}, {"fr", "french"}, {"it", "italian"}, {"de", "german"}, {"es", "spanish"},
            {"ru", "russian"}, {"pl", "polish"}, {"ja", "english"}, {"uk", "english"}, {"", "english"}};
        for (String[] each : locales) {
            Locale locale = Locale.forLanguageTag(each[0]);
            check(GameLanguage.resolve("system", locale).equals(each[1]));
            check(GameLanguage.resolve("no such value", locale).equals(each[1]));
            check(GameLanguage.resolve(null, locale).equals(each[1]));
            for (int i = 1; i < GameLanguage.VALUES.length; ++i)
                check(GameLanguage.resolve(GameLanguage.VALUES[i], locale).equals(GameLanguage.VALUES[i]));
        }
        check(GameLanguage.resolve("system", Locale.forLanguageTag("ru-UA")).equals("russian"));
        check(GameLanguage.VALUES.length == 8 && GameLanguage.NAMES.length == 8);
        System.out.println("PASS: system language, English for unsupported ones, an explicit choice wins");
    }
}
