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
    private float neutral, rightNow, neutralRight;
    private float meanX, meanY, meanZ, neutralX, neutralY, neutralZ;
    private int rotation = -1, calibrationResult;
    private boolean calibrating, recenter, warned, filteredSample;
    private long calibrationFrom, stableFrom = -1;
    private float stableX, stableY, stableZ, stableAngle, stableRight;
    private long stableTime;
    private boolean settling = true, sampled;
    private long from, last;

    /** An accelerometer feels every bump and twitch of the hands as well: a low pass over all three axes, by time and not by
     *  samples, because phones deliver them at different rates. */
    private static final float BUMPS_MS = 67;
    private final float[] calm = new float[3];
    private long calmed;
    void accelerometer(int rotation, float x, float y, float z, long now) {
        prepareRotation(rotation);
        if (calibrating) observeStability(x, y, z, now);
        float k = !sampled || calmed == 0 || now - calmed > 500 ? 1 : 1 - (float) Math.exp(-Math.max(0, now - calmed) / BUMPS_MS);
        calm[0] += (x - calm[0]) * k; calm[1] += (y - calm[1]) * k; calm[2] += (z - calm[2]) * k;
        calmed = now;
        filteredSample = true;
        sensor(rotation, calm[0], calm[1], calm[2], now);
        filteredSample = false;
    }

    /** The gravity sensor in the axes of the device; rotation: 0 to 3 quarter turns of the picture (Surface.ROTATION_*). */
    void sensor(int rotation, float x, float y, float z, long now) {
        prepareRotation(rotation);
        switch (rotation) {
            case 1: sample(-y, x, z, now); break;
            case 2: sample(-x, -y, z, now); break;
            case 3: sample(y, -x, z, now); break;
            default: sample(x, y, z, now); break;
        }
    }

    private void prepareRotation(int rotation) {
        if (this.rotation != rotation) { restart(); this.rotation = rotation; }
    }

    /** Clockwise turns are positive. */
    void sample(float right, float up, float out, long now) {
        float length = (float) Math.sqrt(right * right + up * up + out * out);
        if (!(length > .1f)) return;
        right /= length; up /= length; out /= length;
        rightNow = right;
        float dt = sampled ? Math.max(0, now - last) : 0;
        float meanK = sampled ? 1 - (float) Math.exp(-dt / 500f) : 1;
        meanX += (right - meanX) * meanK; meanY += (up - meanY) * meanK; meanZ += (out - meanZ) * meanK;
        if (!settling && dot(neutralX, neutralY, neutralZ, meanX, meanY, meanZ) < .7071068f) recenter = true;
        if (calibrating && !filteredSample) observeStability(right, up, out, now);
        float inPlane = (float) Math.sqrt(right * right + up * up);
        float k = Math.max(0, Math.min(1, (inPlane - FLAT) / (UPRIGHT - FLAT)));
        weight = k * k * (3 - 2 * k);
        plane = inPlane > .001f ? (float) Math.toDegrees(Math.atan2(-right, up)) : 0;
        float lean = (float) Math.toDegrees(Math.asin(Math.max(-1, Math.min(1, -right))));
        /* Upside down in front of a face that looks up the plane angle passes 180 degrees; the lean does not know that. */
        raw = weight >= 1 ? plane : weight * plane + (1 - weight) * lean;
        if (settling) {
            if (!sampled) { neutral = raw; neutralRight = right; from = now; }
            if (sampled) neutralRight += (right - neutralRight) * (1 - (float) Math.exp(-Math.min(200, dt) / (held ? CALM_MS : QUICK_MS)));
            if (sampled) neutral = wrap(neutral + wrap(raw - neutral) * (1 - (float) Math.exp(-Math.min(200, now - last) / (float) (held ? CALM_MS : QUICK_MS))));
            neutralX = right; neutralY = up; neutralZ = out;
            if (!calibrating && now - from >= SETTLE_MS && !held) settling = false;
        }
        if (calibrating && stableFrom >= 0) {
            long span = stableTime == 0 ? 1 : Math.max(0, now - last);
            float average = span / (float) (stableTime + span);
            stableAngle = stableTime == 0 ? raw : wrap(stableAngle + wrap(raw - stableAngle) * average);
            stableRight += (right - stableRight) * average;
            stableTime += span;
        }
        if (calibrating && stableFrom >= 0 && now - stableFrom >= 500) {
            neutral = stableAngle; neutralRight = stableRight;
            neutralX = right; neutralY = up; neutralZ = out;
            settling = held; calibrating = false; calibrationResult = 1; recenter = false;
        } else if (calibrating && now - calibrationFrom >= 2500) {
            calibrating = false; calibrationResult = -1;
            restart();
            return;
        }
        sampled = true;
        last = now;
    }
    private boolean held;

    private void observeStability(float x, float y, float z, long now) {
        if (stableFrom < 0 || now - last > 200 || dot(x, y, z, stableX, stableY, stableZ) < .9993908f) {
            stableFrom = now; stableX = x; stableY = y; stableZ = z;
            stableTime = 0; stableAngle = stableRight = 0;
        }
    }

    /** A new middle: the way the phone is held in the next moments. With hold it follows the hands until hold(false), for
     *  the countdown before a race. */
    void restart() { settling = true; sampled = false; calmed = 0; stableFrom = -1; }
    void calibrate(long now) { restart(); calibrating = true; calibrationFrom = now; calibrationResult = 0; }
    int calibrationResult() { int result = calibrationResult; calibrationResult = 0; return result; }
    void cancelCalibration() { calibrating = false; calibrationResult = 0; restart(); }
    boolean needsCalibrationHint() {
        if (!recenter || warned) return false;
        warned = true; return true;
    }
    private static float dot(float x, float y, float z, float a, float b, float c) {
        float length = (float) Math.sqrt((x*x + y*y + z*z) * (a*a + b*b + c*c));
        return length > .01f ? (x*a + y*b + z*c) / length : 1;
    }
    float classicSteer(float lock, float dead) {
        float value = settling || !sampled ? 0 : (neutralRight - rightNow) / (float) Math.sin(Math.toRadians(Math.max(1, lock)));
        value = Math.max(-1, Math.min(1, value));
        return Math.signum(value) * Math.max(0, (Math.abs(value) - dead) / (1 - dead));
    }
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
