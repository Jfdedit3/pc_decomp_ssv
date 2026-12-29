package org.splitsecond.port;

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
            }
        }
        check(CornerHelp.DEFAULT == 0 && CornerHelp.valid(-1) == 0 && CornerHelp.valid(5) == 0, "off by default");
        for (int version : new int[] {0, 1}) {
            for (int saved = 0; saved < 4; ++saved)
                check(CornerHelp.migrate(saved, version) == saved, "preserve explicit braking or off");
            check(CornerHelp.migrate(4, version) == (version == 1 ? 4 : 0), "old offer choice versus automatic value");
            check(CornerHelp.migrate(-1, version) == 0 && CornerHelp.migrate(5, version) == 0, "invalid saved value");
        }
        System.out.println("corner help: off by default, upgrade and direct five-value cycle passed");
    }
}
