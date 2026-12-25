package org.splitsecond.port;

/** Steering by tilting the phone, from the direction of gravity alone: nothing is integrated, so nothing drifts. No Android
 *  classes, tested by android/app/ImmersiveCheck.java.
 *
 *  up = the direction away from the earth in the axes of the screen (right, up, out of the glass). Held like a steering
 *  wheel, the angle is the turn of the phone in its own plane, whatever its pitch. The flatter the phone lies, the less that
 *  angle means (it jumps when the phone is flat), so between 27 and 12 degrees from flat it goes over into the plain
 *  sideways inclination, which is calm there. */
final class TiltSteering {
    private static final float UPRIGHT = .45f, FLAT = .2f;
    /** After a pause the middle is there quickly; during the countdown there is time for a calmer mean, so that a twitch of
     *  the hands at the green light does not spoil it. */
    private static final int SETTLE_MS = 400, QUICK_MS = 120, CALM_MS = 400;
    private float raw, plane, weight;      /* of the last sample, degrees */
    private float neutral;
    private boolean settling = true, sampled;
    private long from, last;

    /** An accelerometer feels every bump and twitch of the hands as well: a low pass over all three axes, by time and not by
     *  samples, because phones deliver them at different rates. */
    private static final float BUMPS_MS = 67;
    private final float[] calm = new float[3];
    private long calmed;
    void accelerometer(int rotation, float x, float y, float z, long now) {
        float k = calmed == 0 || now - calmed > 500 ? 1 : 1 - (float) Math.exp(-Math.max(0, now - calmed) / BUMPS_MS);
        calm[0] += (x - calm[0]) * k; calm[1] += (y - calm[1]) * k; calm[2] += (z - calm[2]) * k;
        calmed = now;
        sensor(rotation, calm[0], calm[1], calm[2], now);
    }

    /** The gravity sensor in the axes of the device; rotation: 0 to 3 quarter turns of the picture (Surface.ROTATION_*). */
    void sensor(int rotation, float x, float y, float z, long now) {
        switch (rotation) {
            case 1: sample(-y, x, z, now); break;
            case 2: sample(-x, -y, z, now); break;
            case 3: sample(y, -x, z, now); break;
            default: sample(x, y, z, now); break;
        }
    }

    /** Clockwise turns are positive. */
    void sample(float right, float up, float out, long now) {
        float length = (float) Math.sqrt(right * right + up * up + out * out);
        if (!(length > .1f)) return;
        right /= length; up /= length;
        float inPlane = (float) Math.sqrt(right * right + up * up);
        float k = Math.max(0, Math.min(1, (inPlane - FLAT) / (UPRIGHT - FLAT)));
        weight = k * k * (3 - 2 * k);
        plane = inPlane > .001f ? (float) Math.toDegrees(Math.atan2(-right, up)) : 0;
        float lean = (float) Math.toDegrees(Math.asin(Math.max(-1, Math.min(1, -right))));
        /* Upside down in front of a face that looks up the plane angle passes 180 degrees; the lean does not know that. */
        raw = weight >= 1 ? plane : weight * plane + (1 - weight) * lean;
        if (settling) {
            if (!sampled) { neutral = raw; from = now; }
            else neutral = wrap(neutral + wrap(raw - neutral) * (1 - (float) Math.exp(-Math.min(200, now - last) / (float) (held ? CALM_MS : QUICK_MS))));
            if (now - from >= SETTLE_MS && !held) settling = false;
        }
        sampled = true;
        last = now;
    }
    private boolean held;

    /** A new middle: the way the phone is held in the next moments. With hold it follows the hands until hold(false), for
     *  the countdown before a race. */
    void restart() { settling = true; sampled = false; }
    void hold(boolean value) { held = value; }
    boolean settling() { return settling; }

    /** Turn of the phone against the middle, degrees. */
    float angle() { return settling || !sampled ? 0 : wrap(raw - neutral); }

    /** -1 .. 1; lock = the angle of the full turn, dead = the part of it around the middle that does nothing. */
    float steer(float lock, float dead) {
        float value = Math.max(-1, Math.min(1, angle() / Math.max(1, lock)));
        return Math.signum(value) * Math.max(0, (Math.abs(value) - dead) / (1 - dead));
    }
    /** By how much the picture has to turn against the phone for a level horizon; 0 for a phone that lies flat. */
    float roll() { return settling || !sampled ? 0 : weight * wrap(plane - neutral); }

    private static float wrap(float degrees) {
        while (degrees > 180) degrees -= 360;
        while (degrees < -180) degrees += 360;
        return degrees;
    }
}
