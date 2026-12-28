package org.splitsecond.port;

/** Counts how often the picture of the zones is still shown: in the first three races after a change of the layout or of
 *  its steering, kept over restarts; and the one message of the very first race. Tested by ImmersiveCheck. */
final class RaceHints {
    private static final int HELP_OFFER = 1;
    static boolean helpOffer(Store installation) { return installation.get("cornerHelpOffer", 0) < HELP_OFFER; }
    static void helpChosen(Store installation) { installation.put("cornerHelpOffer", HELP_OFFER); }
    static final int RACES = 3;
    /** Goes up when the zones themselves change, so that everybody sees the new ones. 2: tilting, the whole screen brakes. */
    private static final int ZONES = 2;
    interface Store { int get(String key, int missing); void put(String key, int value); }
    private final Store store;
    RaceHints(Store store) {
        this.store = store;
        if (store.get("layoutZones", 1) >= ZONES) return;
        store.put("layoutZones", ZONES);
        changed();
    }

    void changed() { store.put("layoutHints", RACES); }
    /** A race with the immersive layout begins (or goes on with a layout just chosen): show the zones? Counts. */
    boolean zones() {
        int left = store.get("layoutHints", RACES);
        if (left <= 0) return false;
        store.put("layoutHints", left - 1);
        return true;
    }
    /** The message that the layout can be changed: once in the life of the installation. */
    boolean first() {
        if (store.get("layoutTold", 0) != 0) return false;
        store.put("layoutTold", 1);
        return true;
    }
}
