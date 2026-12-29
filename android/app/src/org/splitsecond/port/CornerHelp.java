package org.splitsecond.port;

/** Stable saved values, in the order shown in Controls. */
final class CornerHelp {
    static final int DEFAULT = 0;
    private static final int[] ORDER = {0, 4, 1, 2, 3};
    static int valid(int value) { return value >= 0 && value <= 4 ? value : DEFAULT; }
    /** Older builds saved 4 automatically. Only an answer to the old
     * first-run question wrote cornerHelpOffer version 1. */
    static int migrate(int saved, int offerVersion) {
        return saved == 4 && offerVersion != 1 ? DEFAULT : valid(saved);
    }
    static int next(int value, int direction) {
        int at = 0;
        for (int i = 0; i < ORDER.length; ++i) if (ORDER[i] == value) at = i;
        return ORDER[Math.floorMod(at + (direction < 0 ? -1 : 1), ORDER.length)];
    }
}
