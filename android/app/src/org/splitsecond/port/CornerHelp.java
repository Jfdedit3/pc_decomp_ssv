package org.splitsecond.port;

/** Stable saved values, in the order shown in Controls. */
final class CornerHelp {
    static final int DEFAULT = 4;
    private static final int[] ORDER = {0, 4, 1, 2, 3};
    static int valid(int value) { return value >= 0 && value <= 4 ? value : DEFAULT; }
    static int next(int value, int direction) {
        int at = 0;
        for (int i = 0; i < ORDER.length; ++i) if (ORDER[i] == value) at = i;
        return ORDER[Math.floorMod(at + (direction < 0 ? -1 : 1), ORDER.length)];
    }
    /** The activity's older step callback still sends its four-value arithmetic result. */
    static int legacyStep(int previous, int stepped) {
        int direction = stepped == (previous + 3) % 4 ? -1 : 1;
        return next(previous, direction);
    }
}
