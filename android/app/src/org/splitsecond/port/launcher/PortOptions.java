package org.splitsecond.port.launcher;

import android.content.Context;
import android.content.SharedPreferences;
import java.util.ArrayList;
import java.util.List;
import org.json.JSONObject;

/** The table of all port options for the pages inside the game. port.json ("sections", "options") is the only place
 *  where an option, its values, its default and its texts are written; the launcher draws the same table.
 *  Texts are given in the game's language (GameLanguage values), whatever the launcher shows. */
public final class PortOptions {
    public static final class Row {
        /** type: bool ("1"/"0"), choice (one of values), range (whole number min..max) or action (no value). */
        public final String key, type, section, title, shortTitle, hint;
        /** true: works at once; false: from the next start of the game. */
        public final boolean live;
        public final String[] values, titles, hints;
        public final int min, max, step;
        private final int scale;
        private final String unit;

        Row(Spec.Option o, String language) {
            key = o.key; type = o.type; section = o.sectionId; live = o.live;
            title = text(o.title, language); shortTitle = o.shortTitle == null ? title : text(o.shortTitle, language); hint = text(o.hint, language);
            values = o.choices.toArray(new String[0]);
            titles = new String[values.length];
            hints = new String[values.length];
            for (int i = 0; i < titles.length; ++i) { titles[i] = text(o.choiceTitles.get(i), language); hints[i] = text(o.choiceHints.get(i), language); }
            min = o.min; max = o.max; step = o.step; scale = o.scale; unit = o.unit;
        }

        /** A value as the player reads it; bool rows are the page's own on/off drawing. */
        public String shown(String value) {
            for (int i = 0; i < values.length; ++i) if (values[i].equals(value)) return titles[i];
            if ("range".equals(type)) return number(value) * scale + (unit.isEmpty() ? "" : " " + unit);
            return value;
        }

        /** The help line: what this value does, if port.json says it, else the line of the option. */
        public String hint(String value) {
            for (int i = 0; i < values.length; ++i) if (values[i].equals(value) && !hints[i].isEmpty()) return hints[i];
            return hint;
        }

        /** The value one step on (direction 1) or back (-1); choices and switches go round, ranges stop at their ends. */
        public String next(String value, int direction) {
            if ("bool".equals(type)) return "1".equals(value) ? "0" : "1";
            if ("range".equals(type)) return Integer.toString(Math.max(min, Math.min(max, number(value) + direction * step)));
            int at = 0;
            for (int i = 0; i < values.length; ++i) if (values[i].equals(value)) at = i;
            return values.length == 0 ? value : values[Math.floorMod(at + direction, values.length)];
        }

        private int number(String value) {
            try { return Math.max(min, Math.min(max, Integer.parseInt(value))); } catch (NumberFormatException e) { return min; }
        }
    }

    private static final String[][] LANGUAGES = {{"english", "en"}, {"french", "fr"}, {"italian", "it"}, {"german", "de"},
        {"spanish", "es"}, {"russian", "ru"}, {"polish", "pl"}, {"turkish", "tr"}, {"hungarian", "hu"}, {"brazilian", "pt"}};

    private PortOptions() { }

    /** Both text dialogs and the native configuration use these limits. */
    public static boolean validText(String key, String value) {
        if ("online_name".equals(key))
            return value.isEmpty() || value.length() <= 12 && value.matches("[A-Za-z0-9][A-Za-z0-9 ._-]*") && !value.endsWith(" ");
        if ("online_server".equals(key))
            return value.length() <= 253 && value.matches("[A-Za-z0-9](?:[A-Za-z0-9-]{0,61}[A-Za-z0-9])?(?:\\.[A-Za-z0-9](?:[A-Za-z0-9-]{0,61}[A-Za-z0-9])?)*");
        return true;
    }

    /** The option hint in the launcher's chosen language. */
    public static String launcherHint(Context context, String key) {
        Spec.Option option = Spec.get(context).option(key);
        return option == null ? "" : Texts.of(context, option.hint);
    }

    /** The sections in order: {id, title}. */
    public static List<String[]> sections(Context context, String gameLanguage) {
        List<String[]> result = new ArrayList<>();
        for (java.util.Map.Entry<String, Object> s : Spec.get(context).sections.entrySet())
            result.add(new String[] {s.getKey(), text(s.getValue(), gameLanguage)});
        return result;
    }

    public static List<Row> rows(Context context, String section, String gameLanguage) {
        List<Row> result = new ArrayList<>();
        for (Spec.Option o : Spec.get(context).options) if (o.sectionId.equals(section)) result.add(new Row(o, gameLanguage));
        return result;
    }

    public static Row row(Context context, String key, String gameLanguage) {
        Spec.Option o = Spec.get(context).option(key);
        return o == null ? null : new Row(o, gameLanguage);
    }

    /** The stored value, else the default; a switch is always "1" or "0", null for an action or an unknown key. */
    public static String value(Context context, String key) {
        Spec.Option o = Spec.get(context).option(key);
        if (o == null || "action".equals(o.type)) return null;
        String value;
        if (o.store.startsWith("prefs:")) {
            String[] where = o.store.split(":");
            SharedPreferences prefs = context.getSharedPreferences(where[1], Context.MODE_PRIVATE);
            if (!prefs.contains(where[3])) value = o.value;
            else if ("bool".equals(where[2])) value = prefs.getBoolean(where[3], false) ? "1" : "0";
            else if ("percent".equals(where[2])) value = Integer.toString(Math.round(prefs.getFloat(where[3], 0) * 100));
            else value = Integer.toString(prefs.getInt(where[3], 0));
        } else value = Launch.option(context, key);
        if ("bool".equals(o.type)) return "1".equals(value) || "true".equals(value) ? "1" : "0";
        return !"choice".equals(o.type) || o.choices.contains(value) ? value : o.value;
    }

    /** Stores a value the option has; false: unknown, or the storage refused. A live option still has to be
     *  given to the running game by the caller (GameActivity's own change methods). */
    public static boolean set(Context context, String key, String value) {
        Spec.Option o = Spec.get(context).option(key);
        if (o == null || value == null || "action".equals(o.type)) return false;
        if ("choice".equals(o.type) && !o.choices.contains(value)) return false;
        if ("bool".equals(o.type) && !"1".equals(value) && !"0".equals(value)) return false;
        if (!o.store.startsWith("prefs:")) return State.put(context, State.CHOICES, Launch.choiceKey(o), value);
        String[] where = o.store.split(":");
        SharedPreferences.Editor editor = context.getSharedPreferences(where[1], Context.MODE_PRIVATE).edit();
        try {
            if ("bool".equals(where[2])) editor.putBoolean(where[3], "1".equals(value));
            else if ("percent".equals(where[2])) editor.putFloat(where[3], Integer.parseInt(value) / 100f);
            else editor.putInt(where[3], Integer.parseInt(value));
        } catch (NumberFormatException e) { return false; }
        editor.apply();
        return true;
    }

    static String text(Object value, String gameLanguage) {
        if (value == null) return "";
        if (!(value instanceof JSONObject)) return String.valueOf(value);
        JSONObject map = (JSONObject) value;
        String code = "en";
        for (String[] pair : LANGUAGES) if (pair[0].equals(gameLanguage)) code = pair[1];
        String text = map.optString(code, "");
        return text.isEmpty() ? map.optString("en", "") : text;
    }
}
