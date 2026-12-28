package org.splitsecond.port;

import java.util.HashMap;
import java.util.Map;

public final class CornerHelpCheck {
    private static void check(boolean value, String what) { if (!value) throw new AssertionError(what); }
    public static void main(String[] args) {
        int[] order = {0, 4, 1, 2, 3};
        for (int i = 0; i < order.length; ++i) {
            int current = order[i];
            check(CornerHelp.valid(current) == current, "saved choice survives");
            for (int direction : new int[] {-1, 1}) {
                int wanted = order[Math.floorMod(i + direction, order.length)];
                check(CornerHelp.next(current, direction) == wanted, "displayed order");
                check(CornerHelp.legacyStep(current, (current + (direction < 0 ? 3 : 1)) % 4) == wanted, "activity step bridge");
            }
        }
        check(CornerHelp.valid(-1) == 4 && CornerHelp.valid(5) == 4, "new default");
        Map<String, Integer> disk = new HashMap<>();
        RaceHints.Store store = new RaceHints.Store() {
            public int get(String key, int missing) { return disk.getOrDefault(key, missing); }
            public void put(String key, int value) { disk.put(key, value); }
        };
        check(RaceHints.helpOffer(store), "new and updated installs see offer");
        check(RaceHints.helpOffer(store), "opening or bypassing does not consume offer");
        RaceHints.helpChosen(store);
        check(!RaceHints.helpOffer(store), "choice consumes installation offer");
        new RaceHints(store).changed();
        check(!RaceHints.helpOffer(store), "layout change does not repeat offer");
        String[] words = {"Help in corners", "Releases the gas (default)", "Also brakes", "You can change this in Controls."};
        for (String language : new String[] {"german", "french", "italian", "spanish", "polish"})
            for (String english : words) check(!PortText.get(language, english, "russian").equals(english), "translated offer: " + language);
        check(PortText.get("russian", words[0], "Помощь в поворотах").equals("Помощь в поворотах"), "Russian call-site text");
        System.out.println("corner help: saved values, five-value order, activity step bridge, installation offer passed");
    }
}
