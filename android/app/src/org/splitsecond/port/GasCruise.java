package org.splitsecond.port;

/** Touch-only gas latch. Times are monotonic milliseconds; fingers are Android pointer IDs. */
final class GasCruise {
    private int finger = -1, brakes;
    private long down, firstUp = -1;
    private boolean second, unlockOnUp, locked;
    boolean locked() { return locked; }
    void down(int id, long now) {
        if (finger != -1) { firstUp = -1; return; }
        finger = id; down = now; unlockOnUp = locked;
        second = !locked && brakes == 0 && firstUp >= 0 && now - firstUp <= 300;
        firstUp = -1;
    }
    /** Returns true only when this completed tap first locks gas. */
    boolean up(int id, long now, boolean inside) {
        if (id != finger) return false;
        boolean quick = inside && now - down <= 250;
        boolean latch = !unlockOnUp && second && quick && brakes == 0;
        if (unlockOnUp) locked = false;
        else if (latch) locked = true;
        firstUp = quick && !second && !unlockOnUp && brakes == 0 ? now : -1;
        finger = -1; second = unlockOnUp = false;
        return latch;
    }
    /** Braking overrides the pedal output, but keeps an existing gas lock. */
    void brakeDown() { ++brakes; firstUp = -1; second = false; }
    void brakeUp() { if (brakes > 0) --brakes; }
    void abandon(int id) { if (finger == id) { finger = -1; firstUp = -1; second = unlockOnUp = false; } }
    void cancel() { finger = -1; brakes = 0; firstUp = -1; second = unlockOnUp = locked = false; }
}
