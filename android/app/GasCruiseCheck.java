package org.splitsecond.port;

public final class GasCruiseCheck {
    private static void check(boolean value, String message) {
        if (!value) throw new AssertionError(message);
    }
    private static void first(GasCruise gas) { gas.down(0, 0); gas.up(0, 100, true); }
    private static void lock(GasCruise gas) {
        first(gas); gas.down(0, 200);
        check(gas.up(0, 300, true) && gas.locked(), "two quick taps");
    }
    public static void main(String[] args) {
        GasCruise gas = new GasCruise(); lock(gas);
        gas.brakeDown(); check(gas.locked(), "brake preserves lock"); gas.brakeUp();
        check(gas.locked(), "automatic gas returns when the brake is released");
        gas.cancel(); gas.down(0, 0); gas.up(0, 251, true); gas.down(0, 300);
        check(!gas.up(0, 400, true) && !gas.locked(), "slow first tap");
        gas.cancel(); first(gas); gas.down(0, 401);
        check(!gas.up(0, 500, true) && !gas.locked(), "slow gap");
        gas.cancel(); first(gas); gas.down(0, 200);
        check(!gas.up(0, 451, true) && !gas.locked(), "tap tap hold");
        gas.cancel(); lock(gas); gas.down(1, 400);
        check(gas.locked(), "locked gas remains held until up"); gas.up(1, 450, true);
        check(!gas.locked(), "tap locked gas");
        gas.cancel(); lock(gas); gas.cancel(); check(!gas.locked(), "cancel locked gas");
        first(gas); gas.cancel(); gas.down(0, 200); gas.up(0, 300, true);
        check(!gas.locked(), "cancel clears first tap");
        gas.cancel(); first(gas); gas.down(0, 200); gas.brakeDown();
        gas.up(0, 250, true); check(!gas.locked(), "second finger brake prevents lock");
        gas.brakeUp(); gas.cancel(); lock(gas); gas.down(0, 400); gas.brakeDown();
        check(gas.locked(), "second finger brake preserves lock"); gas.up(0, 450, true);
        gas.brakeUp();
        check(!gas.locked(), "explicit gas tap still unlocks during braking");
        gas.cancel(); gas.brakeDown(); gas.brakeDown(); gas.brakeUp();
        first(gas); gas.down(0, 200); gas.up(0, 300, true);
        check(!gas.locked(), "second brake finger still prevents a new lock");
        gas.brakeUp(); lock(gas);
        gas.cancel(); gas.down(0, 0); gas.up(0, 250, true); gas.down(0, 550);
        check(gas.up(0, 800, true), "inclusive timing boundaries");
        gas.cancel(); first(gas); gas.down(0, 200); gas.up(0, 250, false);
        check(!gas.locked(), "second tap must end on gas");
        System.out.println("GasCruiseCheck: passed");
    }
}
