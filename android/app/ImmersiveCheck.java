package org.splitsecond.port;

import java.util.HashMap;
import java.util.Map;

/** The zones, the tilt and the hint counter of the immersive layout, without Android. Run by test_immersive.py. */
final class ImmersiveCheck {
    private static int checks;
    private static void is(boolean right, String what) {
        ++checks;
        if (!right) throw new AssertionError(what);
    }
    private static void near(float value, float wanted, float room, String what) { is(Math.abs(value - wanted) <= room, what + ": " + value + ", wanted " + wanted); }

    private static final float W = 2400, H = 1080, D = 2.625f;
    private static float[] state(float... icons) {
        float[] s = new float[ImmersiveTouch.STATE];
        s[0] = icons.length / 5;
        System.arraycopy(icons, 0, s, ImmersiveTouch.ICON, icons.length);
        return s;
    }
    private static float[] withBar(float[] s) {
        float[] bar = {.47f, .80f, .04f, .03f, .54f, .79f, .02f, .03f};
        System.arraycopy(bar, 0, s, ImmersiveTouch.BAR, 8);
        return s;
    }
    private static ImmersiveTouch zones(boolean edges) {
        ImmersiveTouch t = new ImmersiveTouch();
        t.place(W, H, D, edges);
        return t;
    }

    static void zones() {
        float[] none = state();
        ImmersiveTouch t = zones(true);
        is(t.down(0, W / 2, H / 2, 0, none, 3) == 0 && t.brake() && t.steer() == 0, "the middle brakes at once");
        is(t.down(1, 100, 800, 10, none, 0) == 0 && t.brake() && t.steer() == -1, "brake and left edge together");
        is(t.down(2, W - 100, 800, 20, none, 0) == 0 && t.steer() == 1, "the later thumb steers");
        is(t.up(2, 30) == 0 && t.steer() == -1 && t.brake(), "the first thumb goes on");
        t.move(1, W - 50, 700); is(t.steer() == 1, "a thumb that slides over steers there");
        t.move(1, W / 2, 700); is(t.steer() == 1 && t.brake(), "in the middle it goes on as before");
        is(t.up(0, 40) == 0 && !t.brake() && t.steer() == 1, "brake let go, steering held");
        t.clear(); is(t.steer() == 0, "cleared");
        t.move(0, W / 2, H / 2); is(t.steer() == 0 && !t.brake() && t.up(0, 50) == 0, "a finger that was cancelled does nothing");

        t = zones(false);
        for (float x = 10; x < W; x += 100) for (float y = 10; y < H; y += 50) {
            boolean corner = y < t.cornerHeight() && (x < t.cornerWidth() || x >= W - t.cornerWidth());
            t.clear(); t.down(0, x, y, 0, none, 3);
            is(t.brake() == !corner && t.steer() == 0, "tilting: a touch anywhere but in the corners brakes, " + x + "," + y);
        }
        t.clear(); t.down(0, 100, 800, 0, none, 0); t.down(1, W - 100, 800, 10, none, 0);
        t.up(0, 20); is(t.brake(), "two thumbs: the brake holds until the last one is up");
        t.move(1, 60, 60); is(t.brake(), "a braking thumb may slide anywhere"); is(t.up(1, 30) == 0 && !t.brake(), "all up");
        is(t.cornerWidth() <= W * .17f && t.cornerHeight() <= H * .25f, "small corners");
        near(zones(false).sideWidth(), 720, 1, "30 % on a phone");
        ImmersiveTouch tablet = new ImmersiveTouch(); tablet.place(2560, 1600, 2, true);
        near(tablet.sideWidth(), 560, 1, "a thumb's reach on a tablet");
        for (boolean edges : new boolean[] {false, true}) for (int w = 600; w <= 3200; w += 200) {
            t = new ImmersiveTouch(); t.place(w, w * .45f, 2, edges);
            is(t.cornerWidth() <= t.sideWidth() && t.cornerHeight() < t.height * .5f, "the corners never reach the brake or the middle of a side");
        }
    }

    static void corners() {
        float[] none = state();
        for (boolean edges : new boolean[] {false, true}) {
            ImmersiveTouch t = zones(edges);
            t.down(0, 60, 60, 0, none, 0); is(t.steer() == 0 && !t.brake(), "the pause corner neither steers nor brakes");
            is(t.up(0, 120) == ImmersiveTouch.PAUSE, "tap = pause");
            t.down(0, 60, 60, 0, none, 0); is(t.up(0, 2000) == 0, "a resting hand is no pause");
            t.down(0, 60, 60, 0, none, 0); t.move(0, 60, 900); is(t.up(0, 100) == 0, "slid away = no pause");
            t.down(0, W - 60, 60, 0, none, 0); is(!t.lookBack(100) && t.up(0, 120) == ImmersiveTouch.VIEW, "tap = next view");
            t.down(0, W - 60, 60, 0, none, 0); is(t.lookBack(600) && t.up(0, 700) == 0 && !t.lookBack(800), "hold = look back");
        }
    }

    static void power() {
        /* blue at the middle, red higher, two colours on the right: levels, x, y, half width, half height */
        float[] s = withBar(state(1, .5f, .5f, .04f, .09f, 2, .5f, .25f, .06f, .13f, 3, .75f, .4f, .03f, .06f));
        ImmersiveTouch t = zones(true);
        is(t.down(0, W * .5f, H * .5f, 0, s, 1) == ImmersiveTouch.LEVEL1 && !t.brake(), "a ready blue icon in the brake zone is the power play");
        t.clear();
        is(t.down(0, W * .5f, H * .5f, 0, s, 0) == 0 && t.brake(), "the same icon, not ready: brake");
        t.clear();
        is(t.down(0, W * .5f, H * .25f, 0, s, 1) == 0 && t.brake(), "a red icon while only level 1 is ready: brake");
        is(t.down(1, W * .5f, H * .25f, 0, s, 3) == ImmersiveTouch.LEVEL2 && t.brake(), "power play while braking");
        is(ImmersiveTouch.powerAt(W * .75f, H * .4f, s, 3, W, H, D) == 2, "two colours: the stronger");
        is(ImmersiveTouch.powerAt(W * .75f, H * .4f, s, 1, W, H, D) == 1, "two colours: the one that is ready");
        t.clear();
        is(t.down(0, W * .75f, H * .4f, 0, s, 2) == ImmersiveTouch.LEVEL2 && t.steer() == 0, "an icon over a side does not steer");
        t = zones(false);
        is(t.down(0, 200, H * .8f, 0, s, 3) == 0 && t.brake(), "tilting: brake at the side");
        is(t.down(1, W * .75f, H * .4f, 5, s, 3) == ImmersiveTouch.LEVEL2 && t.brake(), "a second finger on an icon: power play, still braking");
        t.up(1, 10); is(t.brake(), "that finger up: still braking"); t.up(0, 20); is(!t.brake(), "brake let go");
        is(t.down(2, W * .75f, H * .4f, 30, s, 3) == ImmersiveTouch.LEVEL2 && !t.brake(), "an active icon alone does not brake");
        is(t.down(3, W * .75f, H * .4f, 40, s, 0) == 0 && t.brake(), "the same icon, not ready: brake");
        /* the bar */
        is(ImmersiveTouch.powerAt(W * .46f, H * .80f, s, 3, W, H, D) == 1, "blue part of the bar");
        is(ImmersiveTouch.powerAt(W * .55f, H * .79f, s, 3, W, H, D) == 2, "red end of the bar");
        is(ImmersiveTouch.powerAt(W * .56f, H * .79f, s, 1, W, H, D) == 0, "red end while only blue is ready");
        is(ImmersiveTouch.powerAt(W * .44f, H * .80f, s, 2, W, H, D) == 0, "blue part while only red is ready");
        is(ImmersiveTouch.powerAt(W * .47f, H * .80f, s, 0, W, H, D) == 0, "nothing ready");
        s[ImmersiveTouch.ONSLAUGHT] = 1;
        s[0] = 12;
        int last = ImmersiveTouch.BAR - 5;
        s[last] = 2; s[last+1] = .15f; s[last+2] = .42f;
        is(ImmersiveTouch.powerAt(W * .15f, H * .42f, s, 2, W, H, D) == 2, "Onslaught: twelfth missile icon");
        is(ImmersiveTouch.barAt(W * .15f, H * .42f, s, 2, W, H, D) == 0, "bar alone ignores missiles");
        is(ImmersiveTouch.barAt(W * .5f, H * .5f, s, 2, W, H, D) == 0, "bar stays below the car");
        s[0] = 3;
        is(ImmersiveTouch.powerAt(W * .55f, H * .79f, s, 1, W, H, D) == 1, "Onslaught: blue counter from red side");
        is(ImmersiveTouch.powerAt(W * .44f, H * .80f, s, 2, W, H, D) == 2, "Onslaught: red counter from blue side");
        is(ImmersiveTouch.powerAt(W * .54f, H * .79f, s, 3, W, H, D) == 2, "Onslaught: choose red at full charge");
        is(ImmersiveTouch.powerAt(W * .47f, H * .80f, s, 0, W, H, D) == 0, "Onslaught: no charge");
        t = zones(true);
        t.down(7, 120, H * .7f, 50, s, 1);
        is(t.down(8, W * .49f, H * .76f, 60, s, 1) == 1 && t.steer() == -1 && !t.brake(),
            "Onslaught: a second finger can counter while steering");
        t.up(8, 70);
        is(t.steer() == -1 && !t.brake(), "Onslaught: counter release preserves steering");
        s[ImmersiveTouch.ONSLAUGHT] = 0;
        s[ImmersiveTouch.BAR + 2] = s[ImmersiveTouch.BAR + 6] = 0;
        is(ImmersiveTouch.powerAt(W * .46f, H * .80f, s, 3, W, H, D) == 0, "a hidden bar");
        /* the size of a finger */
        float[] small = state(1, .5f, .5f, .001f, .001f);
        is(ImmersiveTouch.powerAt(W * .5f + 23.5f * D, H * .5f - 23.5f * D, small, 1, W, H, D) == 1, "48 dp around a small icon");
        is(ImmersiveTouch.powerAt(W * .5f + 25 * D, H * .5f, small, 1, W, H, D) == 0, "and no more");
        float[] two = state(1, .5f, .5f, .02f, .045f, 2, .55f, .5f, .02f, .045f);
        is(ImmersiveTouch.powerAt(W * .515f, H * .5f, two, 3, W, H, D) == 1 && ImmersiveTouch.powerAt(W * .535f, H * .5f, two, 3, W, H, D) == 2, "of two the nearer");
    }

    private static void hold(TiltSteering t, double turn, double pitch, long from, long to) {
        for (long now = from; now <= to; now += 20) at(t, turn, pitch, now);
    }
    private static void at(TiltSteering t, double turn, double pitch, long now) {
        double r = Math.toRadians(turn), p = Math.toRadians(pitch);
        t.sample((float) (-Math.sin(r) * Math.cos(p) * 9.81), (float) (Math.cos(r) * Math.cos(p) * 9.81), (float) (Math.sin(p) * 9.81), now);
    }

    /** clockwise: turn of the device against the pose in which the picture of this rotation stands upright; leaning back 30 degrees */
    private static void device(TiltSteering t, int rotation, double clockwise, long now) {
        double turned = Math.toRadians(clockwise - 90 * rotation), lean = Math.toRadians(30);
        /* the device's right side points to (cos, -sin), its top to (sin, cos) of the room (right, up) */
        t.sensor(rotation, (float) (-Math.sin(turned) * Math.cos(lean) * 9.81), (float) (Math.cos(turned) * Math.cos(lean) * 9.81), (float) (Math.sin(lean) * 9.81), now);
    }

    static void tilt() {
        for (int pitch : new int[] {0, 20, 45}) for (int middle : new int[] {0, 8, -12}) {
            TiltSteering t = new TiltSteering();
            hold(t, middle, pitch, 0, 380); is(t.settling() && t.angle() == 0, "no steering while the middle is taken");
            hold(t, middle, pitch, 400, 440); is(!t.settling(), "taken"); near(t.angle(), 0, .01f, "middle");
            at(t, middle + 10, pitch, 460); near(t.angle(), 10, .05f, "turn right at pitch " + pitch); near(t.roll(), 10, .05f, "horizon");
            at(t, middle - 25, pitch, 480); near(t.angle(), -25, .05f, "turn left"); near(t.steer(17, .03f), -1, .001f, "full lock");
            at(t, middle + 8.5, pitch, 500); near(t.steer(17, 0), .5f, .01f, "half way"); is(t.steer(17, .03f) < .5f, "dead zone taken off");
            at(t, middle + .4, pitch, 520); is(t.steer(17, .03f) == 0, "dead zone");
            at(t, middle + 10, pitch + 15, 540); near(t.angle(), 10, .1f, "the pitch changes during the race");
        }
        /* the sensor in the device's own axes, for all four ways the picture can stand: x to the right of the device, y to
         * its top; a picture at rotation r stands upright when the device is turned r quarters against the clock */
        for (int rotation = 0; rotation < 4; ++rotation) {
            TiltSteering t = new TiltSteering();
            for (long now = 0; now <= 500; now += 20) device(t, rotation, 0, now);
            device(t, rotation, 12, 520); near(t.angle(), 12, .05f, "clockwise is right at rotation " + rotation); near(t.roll(), 12, .05f, "and the horizon");
        }
        /* flat on a table: small knocks and noise */
        TiltSteering t = new TiltSteering();
        hold(t, 0, 90, 0, 500);
        java.util.Random noise = new java.util.Random(1);
        float worst = 0, worstRoll = 0;
        for (int i = 0; i < 2000; ++i) {
            t.sample((float) noise.nextGaussian() * .1f, (float) noise.nextGaussian() * .1f, 9.8f, 520 + i * 20);
            worst = Math.max(worst, Math.abs(t.steer(17, .03f))); worstRoll = Math.max(worstRoll, Math.abs(t.roll()));
        }
        is(worst < .2f, "flat: no wild steering, worst " + worst); is(worstRoll == 0, "flat: the horizon stays");
        /* no jump anywhere between flat and upright */
        for (int turn = -40; turn <= 40; turn += 10) {
            t = new TiltSteering(); hold(t, 0, 89, 0, 500);
            float before = Float.NaN;
            for (double pitch = 89; pitch >= 0; pitch -= .25) {
                at(t, turn, pitch, 600); float now = t.angle();
                if (before == before) is(Math.abs(now - before) < 1.5f, "jump at pitch " + pitch + " turn " + turn + ": " + before + " to " + now);
                before = now;
            }
            near(before, turn, .6f, "picked up from the table: level is the middle");
        }
        /* lying on the side in bed: the middle is far from level */
        t = new TiltSteering(); hold(t, 85, 10, 0, 500);
        at(t, 95, 10, 520); near(t.angle(), 10, .1f, "in bed"); near(t.roll(), 10, .1f, "in bed, horizon");
        t = new TiltSteering(); hold(t, 178, 0, 0, 500); at(t, -172, 0, 520); near(t.angle(), 10, .1f, "over 180 degrees");
        /* countdown: the middle follows the hands until the lights go out */
        t = new TiltSteering(); t.hold(true);
        hold(t, 30, 30, 0, 3000); is(t.settling(), "countdown"); hold(t, 5, 30, 3020, 5000);
        t.hold(false); at(t, 5, 30, 5020); is(!t.settling(), "go"); at(t, 15, 30, 5040); near(t.angle(), 10, .2f, "the last way of holding counts");
        t = new TiltSteering(); t.hold(true); hold(t, 3, 30, 0, 4000); hold(t, 9, 30, 4020, 4120);
        t.hold(false); at(t, 3, 30, 4140); near(t.angle(), 0, 1.8f, "a twitch of 6 degrees at the green light");
        for (int step : new int[] { 5, 10, 20 }) {   /* an accelerometer, shaken by 2 m/s2 in all axes at 25 Hz, at three rates */
            t = new TiltSteering(); float off = 0; long now = 1000;
            for (; now < 4000; now += step) {
                double turn = Math.toRadians(now < 2500 ? 0 : 10), shake = 2 * Math.signum(Math.sin(now * Math.PI / 20 + .1));
                t.accelerometer(0, (float) (-Math.sin(turn) * 8.5 + shake), (float) (Math.cos(turn) * 8.5 - shake), (float) (4.9 + shake), now);
                if (now > 2000 && now < 2500 || now > 2900) off = Math.max(off, Math.abs(t.angle() - (now < 2500 ? 0 : 10)));
            }
            near(off, 0, 5, "a shaken accelerometer, one sample in " + step + " ms");
        }
        t.restart(); is(t.angle() == 0 && t.steer(17, 0) == 0 && t.roll() == 0, "after a pause");
        hold(t, 15, 30, 6000, 6500); near(t.angle(), 0, .01f, "a new middle after the pause");
        t.sample(0, 0, 0, 7000); near(t.angle(), 0, .01f, "free fall is ignored");
    }

    static void tiltRecovery() {
        for (int step : new int[] {5, 10, 20, 60}) for (int pitch : new int[] {0, 45, 90}) {
            for (boolean classic : new boolean[] {false, true}) {
                TiltSteering t = new TiltSteering();
                hold(t, 65, pitch, 0, 500);
                t.restart();
                near(classic ? t.classicSteer(17, 0) : t.steer(17, 0), 0, 0, "resume gates both layouts");
                for (long now = 1000; now <= 1600; now += step) at(t, 0, pitch, now);
                near(classic ? t.classicSteer(17, 0) : t.steer(17, 0), 0, .001f, "resume discards bad neutral");
                t.calibrate(2000);
                for (long now = 2000; now < 2500; now += step) {
                    at(t, 12, pitch, now);
                    is(t.calibrationResult() == 0, "calibration needs half a second");
                    near(classic ? t.classicSteer(17, 0) : t.steer(17, 0), 0, 0, "calibration suppresses steering");
                }
                at(t, 12, pitch, 2520);
                is(t.calibrationResult() == 1, "stable calibration succeeds in both layouts");
                near(classic ? t.classicSteer(17, 0) : t.steer(17, 0), 0, .001f, "calibration changes active neutral");
                t.calibrate(3000);
                for (long now = 3000; now <= 5520; now += step)
                    at(t, ((now / step) % 2 == 0 ? -25 : 25), pitch == 90 ? 45 : pitch, now);
                is(t.calibrationResult() == -1, "moving phone cannot complete calibration");
                t.restart(); hold(t, 0, pitch, 6000, 6500);
                near(t.angle(), 0, .001f, "noise failure can recover at pause");
            }
            TiltSteering t = new TiltSteering();
            for (long now = 1000; now <= 1600; now += step) t.accelerometer(0, 0, 9.81f, 0, now);
            for (long now = 1600 + step; now <= 2200; now += step) t.accelerometer(0, -1.7f, 9.66f, 0, now);
            near(t.angle(), 10, .15f, "time filter at " + step + " ms");
            t.calibrate(3000);
            for (long now = 3000; now <= 5520; now += step)
                t.accelerometer(0, (now / step) % 2 == 0 ? 3 : -3, 9.81f, 0, now);
            is(t.calibrationResult() == -1, "raw accelerometer motion is not hidden by smoothing at " + step + " ms");
            near(t.steer(17, 0), 0, 0, "failed calibration stays gated");
        }
        for (boolean accelerometer : new boolean[] {false, true}) {
            TiltSteering t = new TiltSteering();
            for (long now = 1000; now <= 1600; now += 20) {
                if (accelerometer) t.accelerometer(1, 9.81f, 0, 0, now); else t.sensor(1, 9.81f, 0, 0, now);
            }
            if (accelerometer) t.accelerometer(3, 9.81f, 0, 0, 1600); else t.sensor(3, 9.81f, 0, 0, 1600);
            is(t.settling(), "same instant 90 to 270 starts a new neutral");
            near(t.steer(17, 0), 0, 0, "flip cannot saturate immersive steering");
            near(t.classicSteer(17, 0), 0, 0, "flip cannot saturate classic steering");
            for (long now = 1620; now <= 2100; now += 20) {
                if (accelerometer) t.accelerometer(3, 9.81f, 0, 0, now); else t.sensor(3, 9.81f, 0, 0, now);
            }
            near(t.angle(), 0, .001f, "flipped neutral");
        }
        TiltSteering t = new TiltSteering(); hold(t, 0, 0, 0, 500);
        hold(t, 70, 0, 520, 4000);
        is(t.needsCalibrationHint() && !t.needsCalibrationHint(), "implausible mean pose hints once");
        near(t.angle(), 70, .01f, "implausible pose never recenters during driving");
        t.restart(); hold(t, 70, 0, 4020, 4600); near(t.angle(), 0, .01f, "next pause recenters");
    }

    static void hints() {
        Map<String, Integer> disk = new HashMap<>();
        RaceHints.Store store = new RaceHints.Store() {
            @Override public int get(String key, int missing) { return disk.getOrDefault(key, missing); }
            @Override public void put(String key, int value) { disk.put(key, value); }
        };
        RaceHints h = new RaceHints(store);
        is(h.first() && !h.first(), "the first message comes once");
        is(h.zones() && h.zones(), "first and second race");
        h = new RaceHints(store);
        is(h.zones() && !h.zones() && !h.zones() && !h.first(), "third race after a restart, then no more");
        h.changed();
        is(h.zones() && h.zones() && h.zones() && !h.zones(), "three more after a change of the layout");
        disk.put("layoutZones", 1);   /* a player of the build whose brake was the middle only */
        h = new RaceHints(store); h = new RaceHints(store);
        is(h.zones() && h.zones() && h.zones() && !h.zones() && !h.first(), "three more, once, because the zones are new");
    }

    public static void main(String[] args) {
        zones(); corners(); power(); tilt(); tiltRecovery(); hints();
        System.out.println("immersive layout: " + checks + " checks passed");
    }
}
