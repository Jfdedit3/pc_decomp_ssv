package org.splitsecond.port;

import java.util.Locale;

/** The game's language: the player's choice, else the phone's language, else English. The game asks for it by number
 *  (LANG of ssversion.ini, 1 to 7); the host answers with this value (files.c), so the game's file is neither read
 *  nor changed. One number selects the texts, the captions and the speech of the videos. */
public final class GameLanguage {
    /** In the order of the game's numbers 1 to 7; 0 follows the phone. */
    static final String[] VALUES = {"system", "english", "french", "italian", "german", "spanish", "russian", "polish"};
    static final String[] NAMES = {"System", "English", "Français", "Italiano", "Deutsch", "Español", "Русский", "Polski"};
    private static final String[] CODES = {"", "en", "fr", "it", "de", "es", "ru", "pl"};

    static String validate(String value) {
        for (String item : VALUES) if (item.equals(value)) return item;
        return "system";
    }

    static String resolve(String value, Locale locale) {
        value = validate(value);
        if (!"system".equals(value)) return value;
        for (int i = 1; i < CODES.length; ++i) if (CODES[i].equals(locale.getLanguage())) return VALUES[i];
        return "english";
    }
}
