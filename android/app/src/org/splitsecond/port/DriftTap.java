package org.splitsecond.port;

/** Short taps get a full pulse; held braking stays continuous. */
final class DriftTap {
    float lt, rt;
    private final long pulseMs, holdMs;
    private boolean pressed, held, steered;
    private long began = -1, brakeUntil, helpUntil;
    private GasCruise cruise;
    private int cruiseFinger = -1;
    private boolean cruiseCommitted;

    DriftTap(int pulseMs) {
        if (pulseMs < 40 || pulseMs > 400) throw new IllegalArgumentException("pulseMs");
        this.pulseMs = pulseMs;
        holdMs = pulseMs;
    }

    void cancel() {
        pressed = held = false;
        began = -1;
        brakeUntil = helpUntil = 0;
        lt = rt = 0;
        cruise = null; cruiseFinger = -1; cruiseCommitted = false;
    }

    void brakeDown(GasCruise gas, int finger, float steer, boolean enabled) {
        if (enabled && cruiseFinger < 0 && gas.locked() && Math.abs(steer) > .2f) {
            cruise = gas; cruiseFinger = finger; cruiseCommitted = false;
        } else {
            commitCruise();
            gas.brakeDown();
        }
    }

    void brakeUp(GasCruise gas, int finger) {
        if (finger == cruiseFinger) {
            if (cruiseCommitted) gas.brakeUp();
            cruise = null; cruiseFinger = -1; cruiseCommitted = false;
        } else gas.brakeUp();
    }

    private void commitCruise() {
        if (cruise != null && !cruiseCommitted) { cruise.brakeDown(); cruiseCommitted = true; }
    }

    void apply(boolean down, float gas, float steer, long now, boolean enabled) {
        float pulse = brake(down, steer, now, enabled);
        lt = pulse;
        rt = enabled && (down || pulse > 0) ? 0 : gas;
    }

    float brake(boolean down, float steer, long now, boolean enabled) {
        if (!enabled) { commitCruise(); cancel(); return down ? 1 : 0; }
        boolean previous = pressed;
        if (down && !pressed) {
            began = now; brakeUntil = now + pulseMs; held = steered = false;
        }
        if (began >= 0 && (down || previous) && now - began >= holdMs) held = true;
        if (down && !held && Math.abs(steer) > .2f) steered = true;
        if (previous && !down && !held && (steered || Math.abs(steer) > .2f)) helpUntil = began + 2000;   /* a tap, not a held brake */
        pressed = down;
        if (held) { commitCruise(); return down ? 1 : 0; }
        return now < brakeUntil ? 1 : 0;
    }

    boolean blocksHelp(long now) { return now < helpUntil; }

    long next(long now) {
        long next = Long.MAX_VALUE;
        if (!held && brakeUntil > now) next = Math.min(next, brakeUntil);
        if (pressed && !held && began + holdMs > now) next = Math.min(next, began + holdMs);
        if (helpUntil > now) next = Math.min(next, helpUntil);
        return next == Long.MAX_VALUE ? 0 : next - now;
    }
}
