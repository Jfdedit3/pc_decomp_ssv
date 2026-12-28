package org.splitsecond.port;

/*
 * Touch layouts, controls and editor adapted from NFSMW-Recompiled-Mobile's
 * TouchControllerView.java, revision 0b3b3be1f700e2227c03b557dc33e9e50a56c6cc.
 * https://github.com/victorgbd/NFSMW-Recompiled-Mobile
 * The donor is GPLv3-licensed; this file is a modified version for SplitSecond.
 */

import android.content.Context;
import android.content.SharedPreferences;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.DashPathEffect;
import android.graphics.LinearGradient;
import android.graphics.Paint;
import android.graphics.Path;
import android.graphics.RadialGradient;
import android.graphics.RectF;
import android.graphics.Shader;
import android.hardware.Sensor;
import android.hardware.SensorEvent;
import android.hardware.SensorEventListener;
import android.hardware.SensorManager;
import android.util.SparseArray;
import android.view.Display;
import android.view.MotionEvent;
import android.view.Surface;
import android.view.View;
import java.util.ArrayList;
import java.util.List;

final class DrivingControls extends View implements SensorEventListener {
    private static native boolean nativeLanSession();
    private static native void nativeInstantReplay(int token);
    private final InstantReplay replay = new InstantReplay();
    static final int STEERING_STICK = 0, STEERING_ARROWS = 1, STEERING_TILT = 2, STEERING_WHEEL = 3, STEERING_COUNT = 4;
    // Retain the old preference indices so existing modern button positions survive.
    static final int LAYOUT_AUTO = -1, NORMAL = 0, DRAG = 1, DRIVING = 2;

    private static final int DPAD_UP = 0x0001, DPAD_DOWN = 0x0002, DPAD_LEFT = 0x0004, DPAD_RIGHT = 0x0008;
    private static final int START = 0x0010, BACK = 0x0020, L3 = 0x0040, R3 = 0x0080;
    private static final int LB = 0x0100, RB = 0x0200;
    private static final int A = 0x1000, B = 0x2000, X = 0x4000, Y = 0x8000;
    private static final int EN_NORMAL = 1 << NORMAL, EN_DRAG = 1 << DRAG, EN_DRIVING = 1 << DRIVING;
    private static final int EN_ALL = EN_NORMAL | EN_DRAG | EN_DRIVING;
    private static final String[] PREFIXES = {"", "a_", "c_"};
    private static final String PREFS = "nfsmw_touch_controller";
    private static final int PRESSED = Color.argb(190, 0xE8, 0x32, 0x28);
    private static final int PRESSED_DPAD = Color.argb(180, 0xE8, 0x32, 0x28);
    private static final int TOGGLE_BORDER = Color.argb(220, 0xE8, 0x32, 0x28);
    private static final int ACCENT = Color.rgb(0xE8, 0x32, 0x28);
    private static final int FILL = Color.argb(105, 12, 12, 15);
    private static final int BORDER = Color.argb(205, 255, 255, 255);
    private static final int BUTTON_BACKGROUND = Color.argb(175, 15, 15, 18);

    private final Paint fill = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint stroke = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint label = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint frame = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint pauseFrame = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint.FontMetrics metrics = new Paint.FontMetrics();
    private final RectF selectedBounds = new RectF(), pressedBounds = new RectF(), traceBounds = new RectF();
    private final List<Control> controls = new ArrayList<>();
    private final SparseArray<Control> pointers = new SparseArray<>();
    private final SharedPreferences preferences;
    private final SharedPreferences portPreferences;
    private final RaceHints.Store installationHints;
    private boolean brakeHelpInitialized;
    private boolean helpOfferDismissed;
    private boolean helpOfferDetached;
    private android.app.AlertDialog helpOffer;
    private final float density;
    private final SensorManager sensors;
    private final Sensor gravity;
    private final boolean accelerometer;
    private boolean enabled, controlsVisible = true, sensorActive;
    private boolean inGame, editing, listening, floatingSteering;
    private int steeringMode = STEERING_ARROWS, editedLayout = DRIVING, originalSteeringMode;
    private int width, height, builtWidth, builtHeight;
    private float viewWidth, viewHeight; /* the whole screen; in a split screen player 1's half, left or upper */
    private int split;
    private boolean builtTilt;
    private final java.util.Map<Boolean,List<Control>> profileDrafts = new java.util.HashMap<>();
    private int safeLeft, safeTop, safeRight, safeBottom;
    private float steeringDeadZone, tiltDeadZone;
    private float steeringLock = 17, opacity;
    private boolean drawingPressed;
    private final GasCruise cruise = new GasCruise();
    private boolean cruiseEnabled = true;
    private final DriftTap driftTap = new DriftTap(150);
    private boolean driftEnabled = true;
    private final Runnable driftTick = this::sendState;

    /* What the game says about the race (host/ss_race.c), see pollRace. */
    private static final int RACE_COUNTDOWN = 2, RACE_POWER = 4;
    static final int RACE_SPLIT = 16, RACE_SIDES = 32, RACE_TWO_PADS = 64, RACE_PAD_LATE = 128;
    private static final int HINT_FADE_MS = 600, HINT_NO_LIGHTS_MS = 25000, PULSE_MS = 120;
    private static final float HINT = .35f;
    private final float[] powerIcons = new float[InstantReplay.STATE];
    private int race = -1, powerReady, pulses;
    private long hintFrom, hintGo;
    private boolean hintLights, powerIconTap = true;
    private float hint;

    /* The immersive layout: no buttons, the gas is the port's, the screen has zones (ImmersiveTouch). */
    static final int IMMERSIVE = 0, CLASSIC = 1, IMMERSIVE_TILT = 0, IMMERSIVE_EDGES = 1;
    private static final int ZONES_AFTER_GO_MS = 1500, ZONES_NO_LIGHTS_MS = 7000, MESSAGE_LONGER_MS = 2500, RESEND_MS = 500;
    private int controlLayout = IMMERSIVE, immersiveSteering = IMMERSIVE_TILT, brakeHelp;
    private boolean levelHorizon = true, padInUse, gameDrives, layoutChanged;
    private final ImmersiveTouch zones = new ImmersiveTouch();
    private final TiltSteering turn = new TiltSteering();
    private final ImmersiveHint zonesHint;
    private final RaceHints hints;
    private long zonesFrom, sentAt;        /* zonesFrom: shown after a change in the pause; 0 = from the start of the race */
    private boolean zonesOn, messageOn;
    private float zonesAlpha, messageAlpha, rolled;
    private java.io.File tiltTest;

    void setSafeInsets(int left, int top, int right, int bottom) {
        safeLeft = left;
        safeTop = top;
        safeRight = right;
        safeBottom = bottom;
        release();
        rebuild();
    }
    private float tilt;
    private boolean tiltCountdown, calibrationPending, calibrationSucceeded;
    private int calibrationRequest;
    private Control selected;
    private int editorPointer = -1;
    private float grabX, grabY;
    private float lastLeftX, lastLeftY, lastRightX, lastRightY, lastLeftTrigger, lastRightTrigger;
    private int lastButtons;
    private boolean sent;

    private Stick leftStick, rightStick;
    private Wheel steeringWheel;
    private Arrow leftArrow, rightArrow;
    private Trigger leftTrigger, rightTrigger;

    private final RectF sizeMinus = new RectF(), sizePlus = new RectF();
    private final RectF widthMinus = new RectF(), widthPlus = new RectF(), heightMinus = new RectF(), heightPlus = new RectF();
    private final RectF opacityMinus = new RectF(), opacityPlus = new RectF();
    private final RectF reset = new RectF(), cancel = new RectF(), done = new RectF(), layoutButton = new RectF();
    private final RectF rebindButton = new RectF();
    private final RectF helpBackground = new RectF(), hideSelected = new RectF(), floatingButton = new RectF();
    private float sizeTextX, opacityTextX, widthTextX, heightTextX, helpSize;

    DrivingControls(Context context, String preferencesSuffix) {
        super(context);
        density = getResources().getDisplayMetrics().density;
        zonesHint = new ImmersiveHint((GameActivity) context);
        zones.longPress = android.view.ViewConfiguration.getLongPressTimeout();
        preferences = context.getSharedPreferences(PREFS + preferencesSuffix, Context.MODE_PRIVATE);
        portPreferences = context.getSharedPreferences("port" + preferencesSuffix, Context.MODE_PRIVATE);
        driftEnabled = "1".equals(org.splitsecond.port.launcher.PortOptions.value(context, "drift_tap"));
        SharedPreferences installation = context.getSharedPreferences("corner_help_offer" + preferencesSuffix, Context.MODE_PRIVATE);
        installationHints = new RaceHints.Store() {
            @Override public int get(String key, int missing) { return installation.getInt(key, missing); }
            @Override public void put(String key, int value) { installation.edit().putInt(key, value).apply(); }
        };
        hints = new RaceHints(new RaceHints.Store() {
            @Override public int get(String key, int missing) { return preferences.getInt(key, missing); }
            @Override public void put(String key, int value) { preferences.edit().putInt(key, value).apply(); }
        });
        opacity = clamp(preferences.getFloat("opacity", .6f), .2f, 1f);
        floatingSteering = preferences.getBoolean("floatingSteering", true);
        steeringDeadZone = clamp(preferences.getFloat("steeringDeadZone", .06f), 0, .3f);
        tiltDeadZone = clamp(preferences.getFloat("tiltDeadZone", .03f), 0, .3f);
        sensors = (SensorManager) context.getSystemService(Context.SENSOR_SERVICE);
        Sensor sensor = sensors == null ? null : sensors.getDefaultSensor(Sensor.TYPE_GRAVITY);
        accelerometer = sensor == null && sensors != null;
        gravity = sensor != null ? sensor : sensors == null ? null : sensors.getDefaultSensor(Sensor.TYPE_ACCELEROMETER);
        fill.setStyle(Paint.Style.FILL);
        stroke.setStyle(Paint.Style.STROKE);
        stroke.setStrokeWidth(dp(2));
        frame.setStyle(Paint.Style.STROKE);
        frame.setStrokeWidth(dp(3));
        frame.setColor(ACCENT);
        pauseFrame.setStyle(Paint.Style.STROKE);
        pauseFrame.setStrokeWidth(dp(1));
        pauseFrame.setColor(Color.argb(191, 255, 255, 255));
        pauseFrame.setPathEffect(new DashPathEffect(new float[] {dp(6), dp(4)}, 0));
        label.setColor(Color.WHITE);
        label.setTextAlign(Paint.Align.CENTER);
        label.setTypeface(android.graphics.Typeface.DEFAULT_BOLD);
        setWillNotDraw(false);
        setFocusable(false);
        updateAccessibility();
    }

    void setSteeringMode(int value) {
        steeringMode = value >= 0 && value < STEERING_COUNT ? value : STEERING_ARROWS;
        release();
        rebuild();
        updateSensor();
    }


    /** The layout with zones instead of buttons. In a split screen player 1 keeps the buttons: half a screen has no room
     *  for a middle and two sides, and tilting would turn the picture of both. */
    private boolean immersive() { return controlLayout == IMMERSIVE && split == 0 && !editing; }
    private boolean edges() { return immersiveSteering == IMMERSIVE_EDGES || gravity == null; }

    /** changed: the player has chosen it now, so the zones are shown again in the next races. */
    void setImmersive(int layout, int steering, boolean horizon, boolean changed) {
        controlLayout = layout; immersiveSteering = steering; levelHorizon = horizon;
        if (changed) { hints.changed(); layoutChanged = true; zonesOn = false; }
        release();
        rebuild();
        updateSensor();
        updateHorizon();
    }

    /** Read the saved value at startup; bridge the activity's old step callback to the displayed order. */
    void setBrakeHelp(int value) {
        int chosen = brakeHelpInitialized ? CornerHelp.legacyStep(brakeHelp, value) :
            CornerHelp.valid(portPreferences.getInt("brakeHelp", CornerHelp.DEFAULT));
        brakeHelpInitialized = true;
        chooseBrakeHelp(chosen);
    }

    private void chooseBrakeHelp(int value) {
        brakeHelp = CornerHelp.valid(value);
        ((GameActivity) getContext()).brakeHelp = brakeHelp;
        portPreferences.edit().putInt("brakeHelp", brakeHelp).apply();
        sent = false;
        if (inGame) sendState();
    }

    @Override protected void onAttachedToWindow() {
        super.onAttachedToWindow();
        helpOfferDetached = false;
        post(this::offerCornerHelp);
    }

    private void offerCornerHelp() {
        if (!isAttachedToWindow() || editing || helpOfferDismissed || helpOffer != null || !RaceHints.helpOffer(installationHints) || controlLayout != IMMERSIVE ||
            padInUse || hardwareInput || GamepadInput.externalInputAttached() || nativeLanSession() || scriptedDrive()) return;
        /* This offer belongs to the front end, never to a running grid or countdown. */
        if ((GameActivity.nativeRaceState(powerIcons) & 1) != 0) return;
        GameActivity activity = (GameActivity) getContext();
        GameActivity.nativePause(true);
        android.widget.LinearLayout box = new android.widget.LinearLayout(activity);
        box.setOrientation(android.widget.LinearLayout.VERTICAL);
        int gap = Math.round(12 * density);
        box.setPadding(gap, gap, gap, gap);
        box.setBackgroundColor(Color.rgb(16, 16, 20));
        String[] names = {activity.tr("Releases the gas (default)", "Отпускает газ (по умолчанию)"),
            activity.tr("Also brakes", "Также тормозит"), activity.tr("Off", "Выключена")};
        int[] values = {4, brakeHelp >= 1 && brakeHelp <= 3 ? brakeHelp : 2, 0};
        for (int i = 0; i < names.length; ++i) {
            final int value = values[i];
            android.widget.Button button = new android.widget.Button(activity);
            button.setText(names[i]); button.setAllCaps(false); button.setTextColor(Color.WHITE);
            button.setMinHeight(Math.round(64 * density));
            button.setBackgroundTintList(android.content.res.ColorStateList.valueOf(i == 0 ? ACCENT : Color.rgb(45, 45, 50)));
            android.widget.LinearLayout.LayoutParams row = new android.widget.LinearLayout.LayoutParams(-1, -2);
            row.bottomMargin = gap; box.addView(button, row);
            button.setOnClickListener(v -> {
                chooseBrakeHelp(value); RaceHints.helpChosen(installationHints); helpOffer.dismiss();
            });
        }
        android.widget.TextView note = new android.widget.TextView(activity);
        note.setText(activity.tr("You can change this in Controls.", "Это можно изменить в настройках управления."));
        note.setTextColor(Color.WHITE); box.addView(note);
        helpOffer = new android.app.AlertDialog.Builder(activity)
            .setTitle(activity.tr("Help in corners", "Помощь в поворотах")).setView(box).create();
        helpOffer.setOnDismissListener(dialog -> {
            helpOffer = null; helpOfferDismissed = true;
            if (!helpOfferDetached && !activity.isFinishing()) GameActivity.nativePause(false);
        });
        helpOffer.setOnKeyListener((dialog, key, event) -> {
            if (GamepadInput.isController(event)) {
                dialog.dismiss(); return activity.dispatchKeyEvent(event);
            }
            return false;
        });
        helpOffer.show();
        helpOffer.getWindow().getDecorView().setOnGenericMotionListener((view, event) -> {
            if (event.isFromSource(android.view.InputDevice.SOURCE_JOYSTICK)) {
                if (helpOffer != null) helpOffer.dismiss();
                return activity.dispatchGenericMotionEvent(event);
            }
            return false;
        });
    }

    private boolean scriptedDrive() {
        return tiltTest != null && new java.io.File(tiltTest.getParentFile(), "brake-drive").isFile();
    }

    /** A gamepad drives: no gas and no tilting from the port until the screen is touched again. */
    void setPadInUse(boolean value) {
        if (padInUse == value) return;
        padInUse = value;
        if (value && helpOffer != null) helpOffer.dismiss();
        if (controlLayout != IMMERSIVE) return;
        release();
        updateSensor();
        updateHorizon();
    }

    /** Test profiles only: a file with the turn and the pitch of an imaginary phone, in degrees, instead of the sensor. */
    void setTiltTest(java.io.File file) { tiltTest = file; }

    void setInGame(boolean value) {
        if (inGame == value) return;
        inGame = value;
        showCalibrationHint();
        turn.restart();
        tilt = 0;
        release();
        rebuild();
        updateSensor();
        updateHorizon();   /* the picture of the pause stands upright */
    }

    void setSensitivity(int value) {
        int clamped = Math.max(1, Math.min(20, value));
        double angle = 45.0 * Math.pow(6.0 / 45.0, (clamped - 1) / 19.0);
        steeringLock = (float) angle;
    }

    /** A tap on the game's own power play icon sets it off. */
    void setPowerIconTap(boolean value) { powerIconTap = value; }
    boolean powerIconTap() { return powerIconTap; }

    /** Every 33 ms while a race is on the screen. The hints of the two upper corners stay until the start lights are
     *  out and then fade; a race without lights keeps them for 25 seconds. A race shows them once, not after a pause. */
    void pollRace() {
        if (nativeLanSession() && helpOffer != null) helpOffer.dismiss();
        if (!inGame) offerCornerHelp();
        if (!inGame || editing || getVisibility() != VISIBLE) return;
        int state = GameActivity.nativeRaceState(powerIcons);
        gameDrives = powerIcons[ImmersiveTouch.DRIVER] != 0;
        refreshCruise();
        if ((state & 1) == 0 || state >>> 8 != race || powerIcons[ImmersiveTouch.DRIVER] != 0) {
            driftTap.cancel(); removeCallbacks(driftTick);
            cruise.cancel(); sendState(); invalidate();
        }
        if (splitBits(state) != split) {
            release();
            rebuild();
            updateSensor();
        }
        long now = android.os.SystemClock.uptimeMillis();
        boolean start = state >>> 8 != race;
        if (start) { race = state >>> 8; hintFrom = now; hintGo = 0; hintLights = false; }
        if ((state & RACE_COUNTDOWN) != 0) hintLights = true;
        else if (hintLights && hintGo == 0) hintGo = now;
        long over = hintGo != 0 ? now - hintGo : hintLights ? 0 : now - hintFrom - HINT_NO_LIGHTS_MS;
        float shown = HINT * clamp(1 - over / (float) HINT_FADE_MS, 0, 1);
        int ready = state / RACE_POWER & 3;
        boolean immersive = immersive();
        pollHints(start, immersive, now);
        gameDrives = powerIcons[ImmersiveTouch.DRIVER] != 0;
        boolean countdown = (state & RACE_COUNTDOWN) != 0;
        if (start || countdown && !tiltCountdown) { turn.restart(); tilt = 0; sendState(); }
        tiltCountdown = countdown;
        turn.hold(countdown);
        if (countdown) showCalibrationHint();
        if (immersive) {
            pollTiltTest(now);
            if (now - sentAt >= RESEND_MS) sent = false;   /* the host may have dropped the gas for a reason of its own */
            sendState();
            powerReady = ready;
            return;
        }
        if (shown == hint && ready == powerReady) return;
        hint = shown; powerReady = ready;
        invalidate();
    }

    /** The zones: from the start of a race until a moment after the start lights, or for some seconds when the layout was
     *  changed in the pause. The message of the very first race stays a little longer. */
    private void pollHints(boolean start, boolean immersive, long now) {
        if (start && split == 0) {
            boolean touch = !padInUse && !hardwareInput;   /* a gamepad needs no zones; they wait for a race by touch */
            zonesOn = immersive && touch && hints.zones();
            zonesFrom = 0;
            messageOn = touch && hints.first();
            layoutChanged = false;
            if (zonesOn || messageOn) android.util.Log.i("SplitSecond", "[immersive] race start: zones " + zonesOn + ", first message " + messageOn);
        } else if (layoutChanged) {
            layoutChanged = false;
            zonesOn = immersive && hints.zones();
            zonesFrom = now;
            if (zonesOn) android.util.Log.i("SplitSecond", "[immersive] new layout: zones shown");
        }
        long race = hintGo != 0 ? now - hintGo - ZONES_AFTER_GO_MS : hintLights ? 0 : now - hintFrom - ZONES_NO_LIGHTS_MS;
        long over = zonesFrom != 0 ? now - zonesFrom - ZONES_NO_LIGHTS_MS : race;
        float zonesNow = zonesOn && immersive ? clamp(1 - over / (float) HINT_FADE_MS, 0, 1) : 0;
        float messageNow = messageOn ? clamp(1 - (race - MESSAGE_LONGER_MS) / (float) HINT_FADE_MS, 0, 1) : 0;
        if (zonesNow == zonesAlpha && messageNow == messageAlpha) return;
        zonesAlpha = zonesNow; messageAlpha = messageNow;
        invalidate();
    }

    private void pollTiltTest(long now) {
        if (tiltTest == null || edges() || !tiltTest.isFile()) return;
        try (java.util.Scanner in = new java.util.Scanner(tiltTest).useLocale(java.util.Locale.ROOT)) {
            double turned = Math.toRadians(in.nextDouble()), pitch = Math.toRadians(in.hasNextDouble() ? in.nextDouble() : 30);
            turn.sample((float) (-Math.sin(turned) * Math.cos(pitch)), (float) (Math.cos(turned) * Math.cos(pitch)), (float) Math.sin(pitch), now);
            sendState();
            updateHorizon();
        } catch (java.io.IOException | RuntimeException unreadable) { /* it is being written */ }
    }

    private void drawImmersive(Canvas canvas) {
        if (zonesAlpha > 0 && immersive()) zonesHint.draw(canvas, zones, zonesAlpha, safeLeft, safeTop, safeRight, safeBottom);
        if (messageAlpha > 0) zonesHint.first(canvas, messageAlpha, width, height, density);
    }

    private boolean immersiveMotion(MotionEvent event) {
        if (!inGame || getVisibility() != VISIBLE) return false;
        int action = event.getActionMasked(), index = event.getActionIndex(), finger = event.getPointerId(index);
        long now = event.getEventTime();
        if (action == MotionEvent.ACTION_DOWN || action == MotionEvent.ACTION_POINTER_DOWN) {
            if (action == MotionEvent.ACTION_DOWN) zones.clear();
            powerReady = GameActivity.nativeRaceState(powerIcons) / RACE_POWER & 3;   /* the icons move: where they are now */
            int level = zones.down(finger, event.getX(index), event.getY(index), now, powerIcons, powerReady);
            if (level != 0) {
                android.util.Log.i("SplitSecond", "[immersive] power play level " + level + " at " + Math.round(event.getX(index)) + "," + Math.round(event.getY(index)));
                pulse(level == ImmersiveTouch.LEVEL2 ? B : A);
            }
            if (zones.cornerHeld()) postDelayed(this::sendState, zones.longPress + 10);
        } else if (action == MotionEvent.ACTION_MOVE) {
            for (int i = 0; i < event.getPointerCount(); ++i) zones.move(event.getPointerId(i), event.getX(i), event.getY(i));
        } else if (action == MotionEvent.ACTION_UP || action == MotionEvent.ACTION_POINTER_UP) {
            int corner = zones.up(finger, now);
            if (corner == ImmersiveTouch.VIEW) pulse(Y);
            else if (corner == ImmersiveTouch.PAUSE) post(((GameActivity) getContext())::onDrivingPause);
            if (action == MotionEvent.ACTION_UP) zones.clear();
        } else if (action == MotionEvent.ACTION_CANCEL) {
            release();
            return true;
        } else return false;
        sendState();
        return true;
    }

    private static int splitBits(int state) { return state & (RACE_SPLIT | RACE_SIDES); }

    /** In a split screen the pad is player 2's, so player 1 has the touch controls even when they are switched off. With a
     *  pad of his own as well: it may go at any time, and nothing may vanish under his fingers when it comes. */
    private boolean shown() { return enabled || split != 0; }

    /** A press as long as a finger's tap; the game looks at the buttons once per tick. */
    private void pulse(int mask) {
        pulses |= mask;
        sendState();
        postDelayed(() -> { pulses &= ~mask; sendState(); }, PULSE_MS);
    }

    /** The level of the game's own icon under the finger, as a button; the icon counts one and a half times as large.
     *  A two-coloured icon stands for both levels: the one that can be paid, the stronger one first. */
    private int powerIconAt(float x, float y) {
        float nearest = Float.MAX_VALUE;
        int mask = 0;
        if (x > viewWidth || y > viewHeight) return 0;
        for (int i = 0; i < Math.min(4, (int) powerIcons[0]); ++i) {
            float halfX = Math.max(dp(24), powerIcons[4 + i * 5] * width * 1.5f), halfY = Math.max(dp(24), powerIcons[5 + i * 5] * height * 1.5f);
            float dx = (x - powerIcons[2 + i * 5] * width) / halfX, dy = (y - powerIcons[3 + i * 5] * height) / halfY;
            float distance = dx * dx + dy * dy;
            if (Math.abs(dx) > 1 || Math.abs(dy) > 1 || distance >= nearest) continue;
            nearest = distance;
            int levels = (int) powerIcons[1 + i * 5];
            if (levels == 3 && powerReady != 0) levels = powerReady;
            mask = (levels & 2) != 0 ? B : A;
        }
        return mask;
    }

    static int fullLockDegrees(int value) {
        int clamped = Math.max(1, Math.min(20, value));
        return Math.round((float) (45.0 * Math.pow(6.0 / 45.0, (clamped - 1) / 19.0)));
    }

    boolean usesTilt() { return steeringMode == STEERING_TILT; }
    boolean hasTiltSensor() { return gravity != null; }
    boolean isEditing() { return editing; }
    int currentLayout() { return editing ? editedLayout : inGame ? DRIVING : NORMAL; }
    float steerValue() { return lastLeftX; }
    float throttleValue() { return lastRightTrigger; }
    float brakeValue() { return lastLeftTrigger; }

    boolean tiltCalibrationSucceeded() { return calibrationSucceeded; }

    void calibrate() {
        calibrationSucceeded = false;
        calibrationPending = true;
        turn.calibrate(android.os.SystemClock.elapsedRealtime());
        tilt = 0;
        updateSensor();
        sendState();
        updateHorizon();
        int request = ++calibrationRequest;
        postDelayed(() -> { if (request == calibrationRequest) finishCalibration(-1); }, 2700);
    }

    private void tiltMessage(String english, String russian) {
        android.widget.Toast.makeText(getContext(), ((GameActivity) getContext()).tr(english, russian), android.widget.Toast.LENGTH_LONG).show();
    }
    private void showCalibrationHint() {
        if (turn.needsCalibrationHint()) tiltMessage("Hold the phone still and calibrate again.", "Держите телефон неподвижно и повторите калибровку.");
    }
    private void finishCalibration(int result) {
        if (!calibrationPending || result == 0) return;
        calibrationPending = false;
        calibrationSucceeded = result > 0;
        if (result > 0) tiltMessage("Tilt calibrated.", "Наклон откалиброван.");
        else {
            turn.cancelCalibration();
            tiltMessage("Hold the phone still and calibrate again.", "Держите телефон неподвижно и повторите калибровку.");
        }
        updateSensor();
    }

    @Override public void setEnabled(boolean value) {
        super.setEnabled(value);
        enabled = value;
        GameActivity.nativeDriving(true);
        release();
        updateSensor();
        invalidate();
    }

    @Override public boolean isEnabled() { return enabled; }

    private void updateAccessibility() {
        GameActivity activity = (GameActivity) getContext();
        String description = editing ? activity.tr(
            "Touch layout editor. Drag a control to move it; adjust size, opacity or visibility, then save or cancel.",
            "Редактор сенсорных кнопок. Перетащите кнопку, измените размер, прозрачность или видимость, затем сохраните или отмените.") : immersive() ? activity.tr(
            "Race without buttons. The gas is always on. Steering by tilting: touch the screen anywhere to brake. Steering by the edges: hold its middle to brake. Tap the game's icons or the bar under the car for a power play. Upper left corner or Back: pause.",
            "Гонка без кнопок. Газ нажат всегда. При повороте наклоном тормозит касание в любом месте экрана, при повороте краями экрана его центр. Касание значков игры или полосы под машиной: выброс силы. Верхний левый угол или «Назад»: пауза.") : activity.tr(
            "Race touch controls. Hold a pedal to accelerate or brake; steer with your selected control mode. Slide from gas to a flame to set off a power play and keep accelerating. Upper left corner: pause. Upper right corner: tap to change the view, hold to look back.",
            "Сенсорное управление гонкой. Удерживайте педаль для газа или торможения; управляйте выбранным способом. Переместите палец с газа на огонёк, чтобы применить энергию и продолжать разгон. Верхний левый угол: пауза. Верхний правый угол: касание меняет вид, удержание показывает вид сзади.");
        if (!editing && driftEnabled) description += " " + activity.tr(
            "Tap the touch brake while steering for a short drift pulse.", "Для короткого импульса дрифта коснитесь тормоза в повороте.");
        setContentDescription(description);
    }

    private boolean hardwareInput;

    void setHardwareInput(boolean value) {
        if (hardwareInput == value) return;
        hardwareInput = value;
        release();
        updateSensor();
        updateHorizon();
    }

    void setSensorActive(boolean active) { sensorActive=active; if (!active) release(); updateSensor(); }

    private void updateSensor() {
        // Calibration also listens while the settings page is open.
        boolean wanted = sensorActive && !hardwareInput && gravity != null && (calibrationPending || (immersive() ? inGame && !padInUse && !edges() :
            shown() && !editing && steeringMode == STEERING_TILT));
        if (wanted == listening) return;
        if (wanted) { if (!calibrationPending) turn.restart(); sensors.registerListener(this, gravity, SensorManager.SENSOR_DELAY_GAME); }
        else sensors.unregisterListener(this);
        listening = wanted;
        if (!wanted) {
            tilt = 0;
            sendState();
            updateHorizon();
        }
    }

    @Override public void onSensorChanged(SensorEvent event) {
        if (hardwareInput) return;
        if (tiltTest != null && tiltTest.isFile() && immersive()) return;
        Display display = getDisplay();
        int rotation = display == null ? Surface.ROTATION_90 : display.getRotation();
        long now = event.timestamp / 1000000L;
        float[] v = event.values;
        if (accelerometer) turn.accelerometer(rotation, v[0], v[1], v[2], now); else turn.sensor(rotation, v[0], v[1], v[2], now);
        tilt = turn.classicSteer(steeringLock, tiltDeadZone);
        finishCalibration(turn.calibrationResult());
        if (!inGame || tiltCountdown) showCalibrationHint();
        sendState();
        updateHorizon();
    }

    @Override public void onAccuracyChanged(Sensor sensor, int accuracy) { }

    private void updateHorizon() {
        GameActivity.nativeHorizon(0);
        /* The phone turned clockwise: the picture turns back by the same angle. */
        float roll = immersive() && inGame && levelHorizon && !edges() && !padInUse && !hardwareInput ? -turn.roll() : 0;
        if (roll == rolled || roll != 0 && Math.abs(roll - rolled) < .05f) return;
        rolled = roll;
        GameActivity.nativeCameraRoll(roll);
    }

    void release() {
        replay.clear();
        nativeInstantReplay(0);
        cruise.cancel();
        driftTap.cancel(); removeCallbacks(driftTick);
        for (Control control : controls) control.release();
        pointers.clear();
        zones.clear();
        pulses = 0;
        editorPointer = -1;
        fallbackButtons(0, lastButtons);
        lastButtons = 0;
        lastLeftX = lastLeftY = lastRightX = lastRightY = lastLeftTrigger = lastRightTrigger = 0;
        sent = true;
        if (!hardwareInput) {
            GameActivity.nativeController(0, 0, 0, 0, 0, 0, 0);
        }
        GameActivity.nativeHorizon(0);
        updateAccessibility();
        invalidate();
    }

    private static final int GAS = 0x20000, BRAKE = 0x40000;
    /** What a button can be told to do instead, in the order of ACTION_MASKS (a stored choice is the index). */
    private static final String[] ACTION_NAMES = {"As designed", "Power play, level 1", "Power play, level 2",
        "Camera view", "Rear view", "Pause", "Gas", "Brake and reverse"};
    private static final String[] ACTION_NAMES_RUSSIAN = {"Как задумано", "Выброс силы, уровень 1", "Выброс силы, уровень 2",
        "Вид камеры", "Взгляд назад", "Пауза", "Газ", "Тормоз и задний ход"};
    private String actionName(int action) {
        return action < ACTION_NAMES.length ? ((GameActivity) getContext()).tr(ACTION_NAMES[action], ACTION_NAMES_RUSSIAN[action]) : "";
    }
    private static final int[] ACTION_MASKS = {0, A, B, Y, DPAD_DOWN, START, GAS, BRAKE,
        DPAD_UP, DPAD_DOWN, DPAD_LEFT, DPAD_RIGHT, X, BACK};
    private static final int[] MENU_MASKS = {DPAD_UP,DPAD_DOWN,DPAD_LEFT,DPAD_RIGHT,A,B,X,Y,BACK,START};
    private static final int[] MENU_KEYS = {38,40,37,39,13,27,32,9,35,13};
    private final boolean[] menuKeysDown = new boolean[256];
    private void fallbackButtons(int next, int previous) {
        boolean[] wanted = new boolean[256];
        if (currentLayout() == NORMAL) for (int i=0;i<MENU_MASKS.length;i++)
            if ((next & MENU_MASKS[i]) != 0) wanted[MENU_KEYS[i]] = true;
        for (int vk : new int[]{38,40,37,39,13,27,32,9,35}) if (wanted[vk] != menuKeysDown[vk]) {
            ((GameActivity)getContext()).menuHeldKey(vk,wanted[vk]); menuKeysDown[vk]=wanted[vk];
        }
    }
    private static float deadZone(float value, float zone) {
        return Math.signum(value) * clamp((Math.abs(value)-zone)/(1-zone),0,1);
    }
    int deadZonePercent(boolean tilt) { return Math.round((tilt ? tiltDeadZone : steeringDeadZone)*100); }
    void changeDeadZone(boolean tilt, int direction) {
        float value = Math.floorMod(deadZonePercent(tilt)+direction,31)/100f;
        if (tilt) tiltDeadZone=value; else steeringDeadZone=value;
        preferences.edit().putFloat(tilt ? "tiltDeadZone" : "steeringDeadZone",value).apply(); release();
    }
    private static boolean rebindable(Control control) {
        return control != null && !(control instanceof Zone || control instanceof Stick || control instanceof Wheel ||
            control instanceof Dpad || control instanceof Arrow);
    }
    private void rebindSelected() {
        if (!rebindable(selected)) return;
        final Control target = selected;
        GameActivity activity = (GameActivity) getContext();
        String[] names = new String[ACTION_NAMES.length];
        for (int i = 0; i < names.length; ++i) names[i] = actionName(i);
        new android.app.AlertDialog.Builder(activity).setTitle(activity.tr("What this button does", "Что делает эта кнопка"))
            .setSingleChoiceItems(names, target.binding < names.length ? target.binding : -1, (dialog,which)->{
                target.binding=which; dialog.dismiss(); invalidate();
            }).setNegativeButton(activity.tr("Cancel", "Отмена"),null).show();
    }

    private void sendImmersive() {
        long now = android.os.SystemClock.uptimeMillis();
        boolean brake = zones.brake(), edges = edges();
        float steer = edges ? zones.steer() : turn.steer(steeringLock, tiltDeadZone);
        if (padInUse) { brake = false; steer = 0; }
        applyTouchBrake(brake, brake || padInUse || gameDrives ? 0 : 1, steer, now);
        float back = zones.lookBack(now) ? 1 : 0, lt = driftTap.lt, rt = driftTap.rt;
        int help = driftTap.blocksHelp(now) ? 0 : brakeHelp;
        int buttons = padInUse ? 0 : pulses | help << 20;
        if (sent && buttons == lastButtons && steer == lastLeftX && lastLeftY == 0 && lastRightX == 0 && back == lastRightY && lt == lastLeftTrigger && rt == lastRightTrigger) return;
        GameActivity.nativeSteeringDigital(edges);
        GameActivity.nativeController(buttons, steer, 0, 0, back, lt, rt);
        lastButtons = buttons; lastLeftX = steer; lastLeftY = lastRightX = 0; lastRightY = back; lastLeftTrigger = lt; lastRightTrigger = rt;
        sent = true; sentAt = now;
    }

    private void sendState() {
        if (editing || hardwareInput || scriptedDrive()) return;
        if (immersive() && inGame && getVisibility() == VISIBLE) { sendImmersive(); return; }
        if ((!enabled && !inGame) || !controlsVisible || getVisibility() != VISIBLE) {
            if (sent && (lastButtons != 0 || lastLeftX != 0 || lastLeftY != 0 || lastRightX != 0 ||
                lastRightY != 0 || lastLeftTrigger != 0 || lastRightTrigger != 0)) release();
            return;
        }
        int buttons = pulses;
        for (Control control : controls) if (!control.hidden()) buttons |= control.outputButtons();
        float lx = leftStick == null ? 0 : leftStick.xValue;
        float ly = leftStick == null ? 0 : leftStick.yValue;
        if (leftArrow != null && currentLayout() == DRAG) {
            lx = (rightArrow.inUse ? 1 : 0) - (leftArrow.inUse ? 1 : 0);
            ly = 0;
        } else if (leftArrow != null && currentLayout() == DRIVING && steeringMode == STEERING_ARROWS) {
            lx = (rightArrow.inUse ? 1 : 0) - (leftArrow.inUse ? 1 : 0);
            ly = 0;
        } else if (currentLayout() == DRIVING && steeringMode == STEERING_TILT) {
            lx = tilt;
            ly = 0;
        } else if (currentLayout() == DRIVING && steeringMode == STEERING_WHEEL && steeringWheel != null) {
            lx = deadZone(steeringWheel.value, steeringDeadZone);
            ly = 0;
        }
        if (currentLayout() == DRIVING && (steeringMode == STEERING_STICK || steeringMode == STEERING_WHEEL))
            lx = GamepadInput.steering(lx, ((GameActivity)getContext()).turnSensitivity);
        float rx = rightStick == null ? 0 : rightStick.xValue;
        float ry = rightStick == null ? 0 : rightStick.yValue;
        float lt = (buttons & BRAKE) != 0 ? 1 : 0;
        float rt = (buttons & GAS) != 0 ? 1 : 0;
        if (currentLayout() == DRIVING) {
            long now = android.os.SystemClock.uptimeMillis();
            boolean down = lt > .5f, locked = cruise.locked();
            applyTouchBrake(down, rt, lx, now);
            if (locked && !cruise.locked()) {
                boolean gas = false;
                for (Control control : controls) if (!control.hidden()) gas |= (control.outputButtons() & GAS) != 0;
                buttons = gas ? buttons | GAS : buttons & ~GAS;
                applyTouchBrake(down, gas ? 1 : 0, lx, now);
            }
            lt = driftTap.lt; rt = driftTap.rt;
        }
        if (currentLayout() == DRIVING && (buttons & DPAD_DOWN) != 0) { ry = 1; buttons &= ~DPAD_DOWN; }
        if (!sent || buttons != lastButtons || lx != lastLeftX || ly != lastLeftY || rx != lastRightX ||
            ry != lastRightY || lt != lastLeftTrigger || rt != lastRightTrigger) {
            // Complete the touch before changing routing: an orphan UP in menu mode cancels queued pulses.
            boolean pausePressed = inGame && (buttons & START) == 0 && (lastButtons & START) != 0;
            fallbackButtons(buttons, lastButtons);
            GameActivity.nativeSteeringDigital(currentLayout() == DRIVING && steeringMode == STEERING_ARROWS);
            GameActivity.nativeController(currentLayout() == NORMAL ? 0 : buttons & ~(GAS | BRAKE | START), lx, ly, rx, ry, lt, rt);
            lastButtons = buttons;
            lastLeftX = lx; lastLeftY = ly; lastRightX = rx; lastRightY = ry;
            lastLeftTrigger = lt; lastRightTrigger = rt;
            sent = true;
            if (pausePressed) {
                ((GameActivity) getContext()).onDrivingPause();
            }
        }
    }

    boolean handleMotion(MotionEvent event) {
        return handleTransformedMotion(event);
    }

    boolean driftOnTap() { return driftEnabled; }
    private void applyTouchBrake(boolean down, float gas, float steer, long now) {
        boolean locked = cruise.locked();
        driftTap.apply(down, gas, steer, now, driftEnabled && inGame && !editing && !padInUse && !hardwareInput && !gameDrives && !tiltCountdown);
        removeCallbacks(driftTick);
        long delay = driftTap.next(now);
        if (delay > 0 && inGame) postDelayed(driftTick, delay);
        if (locked != cruise.locked()) invalidate();
    }

    private void refreshCruise() {
        boolean drift = "1".equals(org.splitsecond.port.launcher.PortOptions.value(getContext(), "drift_tap"));
        if (drift != driftEnabled) {
            driftEnabled = drift; sent = false; sendState(); updateAccessibility(); invalidate();
        }
        boolean value = "1".equals(org.splitsecond.port.launcher.PortOptions.value(getContext(), "gas_cruise"));
        if (value != cruiseEnabled) {
            cruiseEnabled = value; cruise.cancel(); driftTap.cancel(); removeCallbacks(driftTick); sendState(); invalidate();
        }
    }
    private boolean cruiseTouch() { return cruiseEnabled && inGame && !immersive() && currentLayout() == DRIVING && rightTrigger.binding == 0; }
    private void cruiseDown(Control control, int finger, long time) {
        if (!cruiseTouch()) return;
        if (control.binding == 7 || control == leftTrigger && control.binding == 0) driftTap.brakeDown(cruise, finger, lastLeftX, driftEnabled);
        else if (control == rightTrigger) cruise.down(finger, time);
    }
    private void cruiseAbandon(Control control, int finger) {
        if (control == rightTrigger) cruise.abandon(finger);
        if (control.binding == 7 || control == leftTrigger && control.binding == 0) driftTap.brakeUp(cruise, finger);
    }
    private boolean handleTransformedMotion(MotionEvent event) {
        refreshCruise();
        if (editing) return editorMotion(event);
        // The HUD is shared by the two driving layouts. Reserve only the finger on
        // the live icon before the immersive brake or a classic power play sees it.
        if (inGame && !hardwareInput && getVisibility() == VISIBLE) {
            int kind = event.getActionMasked();
            if (kind == MotionEvent.ACTION_DOWN || kind == MotionEvent.ACTION_POINTER_DOWN ||
                kind == MotionEvent.ACTION_UP || kind == MotionEvent.ACTION_POINTER_UP)
                GameActivity.nativeRaceState(powerIcons);
            int offer = replay.motion(event, powerIcons, width, height, density);
            if (offer > 0) nativeInstantReplay(offer);
            if (offer != 0) return true;
        }
        if (immersive()) return immersiveMotion(event);
        if ((!enabled && !inGame) || getVisibility() != VISIBLE) return false;
        int action = event.getActionMasked();
        int index = event.getActionIndex(), pointerId = event.getPointerId(index);
        float x = event.getX(index), y = event.getY(index);
        if (action == MotionEvent.ACTION_DOWN || action == MotionEvent.ACTION_POINTER_DOWN) {
            if (!controlsVisible) return false;
            Control hit = controlAt(x, y);
            if (hit == null && shown() && powerIconTap) {
                int power = powerIconAt(x, y);
                if (power != 0) { pulse(power); return true; }
            }
            if (hit == null) hit = zoneAt(x, y);
            if (hit == null && shown() && currentLayout() == DRIVING && steeringMode == STEERING_STICK && floatingSteering &&
                !leftStick.inUse && !leftStick.hidden() && x < viewWidth * .42f && y > viewHeight * .4f && y <= viewHeight) hit = leftStick;
            if (hit == null) return false;
            pointers.put(pointerId, hit);
            cruiseDown(hit, pointerId, event.getEventTime());
            hit.press(x, y);
            sendState();
            invalidate();
            return true;
        }
        if (action == MotionEvent.ACTION_MOVE) {
            // A held finger streams MOVE events at the touch rate; redraw (HWUI + GPU) only when a control looks different.
            boolean handled = false, changed = false;
            for (int i = pointers.size() - 1; i >= 0; --i) if (event.findPointerIndex(pointers.keyAt(i)) < 0) {
                cruiseAbandon(pointers.valueAt(i), pointers.keyAt(i));
                pointers.valueAt(i).release(); pointers.removeAt(i); handled = true; changed = true;
            }
            for (int i = 0; i < event.getPointerCount(); ++i) {
                Control control = pointers.get(event.getPointerId(i));
                if (control != null) {
                    int before = control.visualState();
                    if (control instanceof Arrow || control instanceof Trigger) {
                        Control other = control instanceof Arrow ? (control == leftArrow ? rightArrow : leftArrow) :
                            (control == leftTrigger ? rightTrigger : leftTrigger);
                        if (!other.inUse && !other.hidden() && other.contains(event.getX(i), event.getY(i))) {
                            cruiseAbandon(control, event.getPointerId(i));
                            if (other.binding == 7 || other == leftTrigger && other.binding == 0) cruiseDown(other, event.getPointerId(i), event.getEventTime());
                            control.release();
                            other.press(event.getX(i), event.getY(i));
                            pointers.put(event.getPointerId(i), other);
                            control = other;
                            changed = true;
                        }
                    }
                    control.move(event.getX(i), event.getY(i));
                    if (control.visualState() != before) changed = true;
                    handled = true;
                }
            }
            if (handled) {
                sendState();
                if (changed) invalidate();
            }
            return handled;
        }
        if (action == MotionEvent.ACTION_UP || action == MotionEvent.ACTION_POINTER_UP) {
            Control control = pointers.get(pointerId);
            if (control == null) return false;
            if (control == rightTrigger && cruiseTouch()) {
                if (cruise.up(pointerId, event.getEventTime(), control.contains(x, y))) {
                    if (((GameActivity)getContext()).deviceVibration)
                        performHapticFeedback(android.view.HapticFeedbackConstants.VIRTUAL_KEY);
                }
            } else if (control.binding == 7 || control == leftTrigger && control.binding == 0) driftTap.brakeUp(cruise, pointerId);
            control.up();
            pointers.remove(pointerId);
            sendState();
            invalidate();
            return true;
        }
        if (action == MotionEvent.ACTION_CANCEL) {
            release();
            return true;
        }
        return false;
    }

    private Control controlAt(float x, float y) {
        Control hit = null;
        float nearest = Float.MAX_VALUE;
        for (Control control : controls) {
            if (control.inUse || control instanceof Zone || !shown() || control.hidden()) continue;
            hitBounds(control, traceBounds);
            float dx = (x - control.cx) / (traceBounds.right - control.cx);
            float dy = (y - control.cy) / (traceBounds.bottom - control.cy);
            float distance = dx * dx + dy * dy;
            if (x >= traceBounds.left && x <= traceBounds.right && Math.abs(dy) <= 1 && distance < nearest) { nearest = distance; hit = control; }
        }
        return hit;
    }

    /** The two upper corners come after everything else that lies there. Without the touch buttons the pause stays. */
    private Control zoneAt(float x, float y) {
        for (Control control : controls)
            if (control instanceof Zone && !control.inUse && control.contains(x, y) && (shown() ? !control.hidden() : !((Zone) control).view)) return control;
        return null;
    }

    private void hitBounds(Control control, RectF bounds) {
        control.bounds(bounds);
        float halfX = Math.max(dp(24), bounds.width() * .5f + dp(5));
        float halfY = Math.max(dp(24), bounds.height() * .5f + dp(5));
        bounds.set(control.cx - halfX, control.cy - halfY, control.cx + halfX, control.cy + halfY);
    }

    void beginEdit() { beginEdit(DRIVING); }

    void beginEdit(int layout) {
        release();
        editedLayout = layout == NORMAL ? NORMAL : DRIVING;
        originalSteeringMode = steeringMode;
        profileDrafts.clear();
        editing = true;
        updateAccessibility();
        selected = null;
        editorPointer = -1;
        rebuild(false);
        updateSensor();
    }

    void endEdit(boolean save) {
        if (save) {
            for (Control control : controls) control.saveIn(editedLayout);
            SharedPreferences.Editor editor = preferences.edit();
            for (List<Control> draft : profileDrafts.values()) saveDraft(editor,draft);
            saveDraft(editor, controls);
            editor.putFloat("opacity", opacity).putBoolean("floatingSteering", floatingSteering)
                .putBoolean("fullDisplayLayout", true).remove("legacyLayout").apply();
        } else {
            opacity = clamp(preferences.getFloat("opacity", .6f), .2f, 1f);
            floatingSteering = preferences.getBoolean("floatingSteering", true);
            ((GameActivity)getContext()).changeSteeringMode(originalSteeringMode - steeringMode);
        }
        editing = false;
        profileDrafts.clear();
        updateAccessibility();
        selected = null;
        editorPointer = -1;
        rebuild();
        release();
        updateSensor();
    }

    private void saveDraft(SharedPreferences.Editor editor, List<Control> draft) {
            for (Control control : draft) {
                for (int d = 0; d < 3; ++d) {
                    String key = key(control, d);
                    editor.putBoolean(key + "_hidden", control.hiddenLayout[d]);
                    editor.putInt(key + "_binding",control.bindings[d]);
                    editor.putFloat(key + "_opacity", control.pa[d]);
                    if (control.custom[d]) {
                        editor.putFloat(key + "_x", control.px[d] / control.designWidth);
                        editor.putFloat(key + "_y", control.py[d] / control.designHeight);
                        editor.putFloat(key + "_s", control.ps[d]);
                        editor.putFloat(key + "_w", control.pw[d]);
                        editor.putFloat(key + "_h", control.ph[d]);
                    } else {
                        editor.remove(key + "_x").remove(key + "_y").remove(key + "_s").remove(key + "_w").remove(key + "_h");
                    }
                }
            }
    }

    private boolean editorMotion(MotionEvent event) {
        int action = event.getActionMasked(), index = event.getActionIndex();
        float x = event.getX(index), y = event.getY(index);
        switch (action) {
            case MotionEvent.ACTION_DOWN:
            case MotionEvent.ACTION_POINTER_DOWN:
                if (editorPointer != -1) return true;
                if (sizeMinus.contains(x, y)) changeScale(-.1f);
                else if (sizePlus.contains(x, y)) changeScale(.1f);
                else if (widthMinus.contains(x, y)) changeDimension(true, -.1f);
                else if (widthPlus.contains(x, y)) changeDimension(true, .1f);
                else if (heightMinus.contains(x, y)) changeDimension(false, -.1f);
                else if (heightPlus.contains(x, y)) changeDimension(false, .1f);
                else if (opacityMinus.contains(x, y)) changeOpacity(-.1f);
                else if (opacityPlus.contains(x, y)) changeOpacity(.1f);
                else if (rebindButton.contains(x,y)) rebindSelected();
                else if (layoutButton.contains(x, y)) ((GameActivity)getContext()).changeSteeringMode(1);
                else if (hideSelected.contains(x, y) && selected != null) { selected.userHidden = !selected.userHidden; invalidate(); }
                else if (steeringMode == STEERING_STICK && floatingButton.contains(x, y)) { floatingSteering = !floatingSteering; invalidate(); }
                else if (reset.contains(x, y)) resetLayout();
                else if (cancel.contains(x, y)) ((GameActivity) getContext()).closeTouchEditor(false);
                else if (done.contains(x, y)) ((GameActivity) getContext()).closeTouchEditor(true);
                else {
                    selected = null;
                    for (int i = controls.size() - 1; i >= 0; --i) {
                        Control control = controls.get(i);
                        if (!control.hidden() && control.contains(x, y)) { selected = control; break; }
                    }
                    if (selected != null) {
                        editorPointer = event.getPointerId(index);
                        grabX = x - selected.cx;
                        grabY = y - selected.cy;
                    }
                    invalidate();
                }
                return true;
            case MotionEvent.ACTION_MOVE: {
                int i = editorPointer == -1 ? -1 : event.findPointerIndex(editorPointer);
                if (i < 0 || selected == null) return true;
                selected.moveTo(event.getX(i) - grabX, event.getY(i) - grabY);
                selected.personalized = true;
                invalidate();
                return true;
            }
            case MotionEvent.ACTION_UP:
            case MotionEvent.ACTION_POINTER_UP:
                if (event.getPointerId(index) == editorPointer) editorPointer = -1;
                return true;
            case MotionEvent.ACTION_CANCEL:
                editorPointer = -1;
                return true;
            default: return true;
        }
    }

    private void changeScale(float step) {
        if (selected != null) scale(selected, step);
        else for (Control control : controls) if (!control.hidden()) scale(control, step);
        invalidate();
    }

    private void scale(Control control, float step) {
        float designed = control.designedScale();   /* the player's 100 % */
        control.scale = clamp(Math.round((control.scale / designed + step) * 10) / 10f, .5f, 2) * designed;
        control.personalized = true;
        control.fit();
    }

    private void changeDimension(boolean horizontal, float step) {
        for (Control control : controls) if (selected == control || (selected == null && !control.hidden())) {
            if (horizontal) control.stretchX = clamp(Math.round((control.stretchX + step) * 10) / 10f, .5f, 2);
            else control.stretchY = clamp(Math.round((control.stretchY + step) * 10) / 10f, .5f, 2);
            control.personalized = true;
            control.fit();
        }
        invalidate();
    }

    private String dimensionPercent(boolean horizontal) { return controlPercent(horizontal ? 0 : 1); }

    private String controlPercent(int axis) {
        if (selected != null) return Math.round((axis == 0 ? selected.stretchX : axis == 1 ? selected.stretchY : selected.alpha) * 100) + " %";
        int min = 200, max = 0;
        for (Control control : controls) if (!control.hidden()) {
            int value = Math.round((axis == 0 ? control.stretchX : axis == 1 ? control.stretchY : control.alpha) * 100);
            min = Math.min(min, value); max = Math.max(max, value);
        }
        return min == max ? min + " %" : min + "–" + max + " %";
    }

    private void changeOpacity(float step) {
        if (selected == null) opacity = clamp(Math.round((opacity + step) * 10) / 10f, .2f, 1);
        for (Control control : controls) if (selected == null || selected == control)
            control.alpha = clamp(Math.round((control.alpha + step) * 10) / 10f, .2f, 1);
        invalidate();
    }

    private void resetLayout() {
        for (Control control : controls) {
            control.pa[editedLayout] = .6f;
            control.custom[editedLayout] = false;
            control.hiddenLayout[editedLayout] = false;
            control.bindings[editedLayout]=0;
            control.use(editedLayout);
        }
        opacity = .6f; floatingSteering = true;
        selected = null;
        invalidate();
    }

    @Override protected void onVisibilityChanged(View changedView, int visibility) {
        super.onVisibilityChanged(changedView, visibility);
        if (visibility == VISIBLE) {
            rebuild();
        } else release();
        updateSensor();
    }

    @Override protected void onSizeChanged(int w, int h, int oldw, int oldh) {
        release();
        width = w;
        height = h;
        rebuild();
    }

    @Override protected void onDetachedFromWindow() {
        helpOfferDetached = true;
        if (helpOffer != null) helpOffer.dismiss();
        sensorActive=false;
        if (listening) sensors.unregisterListener(this);
        listening = false;
        release();
        super.onDetachedFromWindow();
    }

    private void rebuild() { rebuild(true); }

    private void rebuild(boolean preserveDraft) {
        if (width <= 0 || height <= 0) return;
        List<Control> draft = editing && preserveDraft ? new ArrayList<>(controls) : null;
        if (draft != null) {
            for (Control control : draft) control.saveIn(editedLayout);
            profileDrafts.put(builtTilt,draft);
        }
        selected = null;
        editorPointer = -1;
        buildControls(width, height);
        zones.place(width, height, density, edges());
        keepBackGesture();
        if (editing && preserveDraft && builtWidth > 0 && builtHeight > 0) {
            List<Control> profile = profileDrafts.get(steeringMode == STEERING_TILT);
            if (profile != null) copyDraft(profile,-1);
            // Menu geometry is shared by the separate tilt and non-tilt driving profiles.
            if (draft != null) copyDraft(draft,NORMAL);
            useLayout(editedLayout);
        }
        builtTilt = steeringMode == STEERING_TILT;
        builtWidth = width;
        builtHeight = height;
        sendState();
        invalidate();
    }

    /** A thumb that steers or brakes at the edge of the glass must not become Android's "back" gesture, which would open the
     *  pause. The upper corners keep it. */
    private void keepBackGesture() {
        if (android.os.Build.VERSION.SDK_INT < 29) return;
        List<android.graphics.Rect> strips = new ArrayList<>();
        if (immersive() && inGame) {
            int side = Math.round(edges() ? zones.sideWidth() : 48 * density), top = Math.round(zones.cornerHeight());
            strips.add(new android.graphics.Rect(0, top, side, height));
            strips.add(new android.graphics.Rect(width - side, top, width, height));
        }
        setSystemGestureExclusionRects(strips);
    }

    private void copyDraft(List<Control> draft, int onlyLayout) {
        for (Control control : controls) for (Control previous : draft) if (control.id.equals(previous.id)) {
                for (int d = 0; d < 3; ++d) {
                    if (onlyLayout >= 0 && d != onlyLayout) continue;
                    control.px[d] = previous.px[d] * width / previous.designWidth;
                    control.py[d] = previous.py[d] * height / previous.designHeight;
                    control.ps[d] = previous.ps[d];
                    control.pw[d] = previous.pw[d]; control.ph[d] = previous.ph[d];
                    control.pa[d] = previous.pa[d];
                    control.custom[d] = previous.custom[d];
                    control.hiddenLayout[d] = previous.hiddenLayout[d];
                    control.bindings[d]=previous.bindings[d];
                }
                break;
        }
    }

    private void buildControls(float w, float h) {
        controls.clear();
        viewWidth = w; viewHeight = h;
        split = inGame && !editing ? splitBits(GameActivity.nativeRaceState(null)) : 0;
        /* First in the list: every other control is drawn over them and wins the finger. */
        controls.add(new Zone("zone_pause", false));
        controls.add(new Zone("zone_view", true));
        float unit = Math.min(w / 16f, h / 9f);
        float stickRadius = unit * .78f, buttonRadius = unit * .38f;
        leftStick = new Stick("ls", "L", w * .16f, h * .73f, stickRadius);
        rightStick = new Stick("rs", "R", w * .67f, h * .77f, stickRadius);
        controls.add(leftStick);
        controls.add(rightStick);
        leftStick.visibleOn = steeringMode == STEERING_STICK ? EN_DRIVING : 0;
        steeringWheel = new Wheel("wheel", w * .16f, h * .73f, stickRadius);
        steeringWheel.visibleOn = steeringMode == STEERING_WHEEL ? EN_DRIVING : 0;
        controls.add(steeringWheel);
        float arrowSide = unit * 1.15f;
        leftArrow = new Arrow("carril_izq", w * .16f, h * .73f, arrowSide, -1);
        rightArrow = new Arrow("carril_der", w * .16f, h * .73f, arrowSide, 1);
        if (steeringMode == STEERING_ARROWS) {
            leftArrow.visibleOn |= EN_DRIVING;
            rightArrow.visibleOn |= EN_DRIVING;
        }
        controls.add(leftArrow);
        controls.add(rightArrow);
        Dpad dpad = new Dpad("dpad", w * .32f, h * .72f, unit * .98f);
        dpad.visibleOn = EN_NORMAL | EN_DRIVING;
        controls.add(dpad);
        float lookSide = unit * .8f;
        RectButton look = new RectButton("look_back", "Look back", w * .32f, h * .72f, lookSide, lookSide, DPAD_DOWN);
        look.drivingText = "LOOK";
        look.visibleOn = 0;
        controls.add(look);

        float faceX = w * .85f, faceY = h * .68f;
        ButtonControl a = new PowerButton("a", "Accept", faceX, faceY + unit * .68f, buttonRadius, A, 1);
        ButtonControl b = new PowerButton("b", "Back", faceX + unit * .68f, faceY, buttonRadius, B, 2);
        ButtonControl x = new ButtonControl("x", "Space", faceX - unit * .68f, faceY, buttonRadius, X);
        ButtonControl y = new ButtonControl("y", "Tab", faceX, faceY - unit * .68f, buttonRadius, Y);
        controls.add(a); controls.add(b); controls.add(x); controls.add(y);

        float shoulderW = unit * 1.25f, shoulderH = unit * .55f;
        leftTrigger = new Trigger("lt", "Brake", w * .07f, h * .10f, shoulderW, shoulderH, true);
        rightTrigger = new Trigger("rt", "Accelerate", w * .93f, h * .10f, shoulderW, shoulderH, false);
        controls.add(leftTrigger);
        x.visibleOn = y.visibleOn = EN_NORMAL;
        leftTrigger.visibleOn = rightTrigger.visibleOn = EN_DRIVING;
        controls.add(rightTrigger);
        RectButton back = new RectButton("back", "End", w * .44f, h * .79f, unit * .82f, unit * .45f, BACK);
        RectButton start = new RectButton("start", "Enter", w * .55f, h * .79f, unit * .92f, unit * .45f, START);
        controls.add(back); controls.add(start);
        // Thumb clusters follow the safe corners, as in UT3; utilities keep the top row.
        float fit = Math.min(1, Math.min(w / dp(760), h / dp(360))), u = dp(1) * fit;
        for (int d : new int[] {DRIVING, DRAG}) {
            leftStick.defaultFor(d, 112 * u, h - 102 * u, 62 * u / stickRadius);
            steeringWheel.defaultFor(d, 112 * u, h - 102 * u, 72 * u / stickRadius);
            leftArrow.defaultFor(d, 54 * u, h - 64 * u, 76 * u / arrowSide);
            rightArrow.defaultFor(d, 146 * u, h - 64 * u, 76 * u / arrowSide);
            // Both flames stand over the gas: the thumb slides up to either and goes on accelerating.
            rightTrigger.defaultFor(d, w - 66 * u, h - 82 * u, 120 * u / (shoulderW * 1.15f));
            leftTrigger.defaultFor(d, w - 152 * u, h - 66 * u, 84 * u / (shoulderW * .9f));
            a.defaultFor(d, w - 106 * u, h - 180 * u, 29 * u / buttonRadius);
            b.defaultFor(d, w - 40 * u, h - 180 * u, 29 * u / buttonRadius);
            rightStick.defaultFor(d, w * .5f, h - 82 * u, 54 * u / stickRadius);
        }
        dpad.visibleOn = EN_NORMAL;
        back.visibleOn = EN_NORMAL;
        rightStick.visibleOn = 0;
        start.visibleOn = EN_NORMAL;
        float menuY = h - 32 * u, menuStep = 66 * u, menuX = w * .5f - 2.5f * menuStep;
        Control[] shortcuts = {a, b, x, y, back, start};
        for (int i = 0; i < shortcuts.length; ++i)
            shortcuts[i].defaultFor(NORMAL, menuX + i * menuStep, menuY, .65f);
        for (Control control : controls) load(control);
        useLayout(currentLayout());
        if (split != 0) intoHalf();
        placeButtons(w, h, unit);
    }

    private float viewRight() { return viewWidth < width ? viewWidth : width - safeRight; }
    private float viewBottom() { return viewHeight < height ? viewHeight : height - safeBottom; }

    /** Player 1's half: every control keeps its corner and its distance from it. When both sides together leave too little
     *  between them, all get smaller by the same factor. The two upper corners just get half as wide or half as high. */
    private void intoHalf() {
        boolean sides = (split & RACE_SIDES) != 0;
        float near = 0, far = 0;
        for (Control control : controls) if (!(control instanceof Zone) && !control.hidden()) {
            control.bounds(traceBounds);
            if (sides ? control.cx < width * .5f : control.cy < height * .5f)
                near = Math.max(near, sides ? traceBounds.right - safeLeft : traceBounds.bottom - safeTop);
            else far = Math.max(far, sides ? width - safeRight - traceBounds.left : height - safeBottom - traceBounds.top);
        }
        if (sides) viewWidth = width * .5f; else viewHeight = height * .5f;
        float room = sides ? viewRight() - safeLeft : viewBottom() - safeTop;
        float k = clamp((room - Math.max(dp(24), sides ? room * .18f : 0)) / Math.max(1, near + far), .5f, 1); /* the car stays free */
        for (Control control : controls) {
            if (control instanceof Zone) {
                control.cx *= viewWidth / width; control.cy *= viewHeight / height;
            } else {
                control.cx = control.cx < width * .5f ? safeLeft + (control.cx - safeLeft) * k : viewRight() - (width - safeRight - control.cx) * k;
                control.cy = control.cy < height * .5f ? safeTop + (control.cy - safeTop) * k : viewBottom() - (height - safeBottom - control.cy) * k;
                control.scale *= k;
            }
            control.fit();
        }
        android.util.Log.i("SplitSecond", "[split] touch controls in the " + (sides ? "left" : "upper") + " half, size " + Math.round(k * 100) + " %");
    }

    private String key(Control control, int d) {
        return (d == NORMAL ? "" : "v2_") + (control.profileTilt && d == DRIVING ? "ci_" : PREFIXES[d]) + control.id;
    }

    private void load(Control control) {
        for (int d = 0; d < 3; ++d) {
            String key = key(control, d);
            control.pa[d] = clamp(preferences.getFloat(key + "_opacity", opacity), .2f, 1);
            control.hiddenLayout[d] = preferences.getBoolean(key + "_hidden", false);
            int action = preferences.getInt(key + "_binding", 0);
            control.bindings[d] = action > 0 && action < ACTION_NAMES.length ? action : 0;
            if (!preferences.contains(key + "_x")) continue;
            control.px[d] = clamp(preferences.getFloat(key + "_x", 0), 0, 1) * width;
            control.py[d] = clamp(preferences.getFloat(key + "_y", 0), 0, 1) * height;
            if (!preferences.getBoolean("fullDisplayLayout", false)) {
                control.px[d] = safeLeft + control.px[d] * (width - safeLeft - safeRight) / width;
                control.py[d] = safeTop + control.py[d] * (height - safeTop - safeBottom) / height;
            }
            control.ps[d] = clamp(preferences.getFloat(key + "_s", 1), .5f, 2);
            control.pw[d] = clamp(preferences.getFloat(key + "_w", 1), .5f, 2);
            control.ph[d] = clamp(preferences.getFloat(key + "_h", 1), .5f, 2);
            control.custom[d] = true;
        }
    }

    private void useLayout(int d) {
        for (Control control : controls) control.use(d);
        invalidate();
    }

    private void placeButtons(float w, float h, float unit) {
        label.setTextSize(dp(12));
        float side = Math.max(dp(44), unit * .6f), gap = dp(8);
        float sizeWidth = label.measureText(tr("SIZE") + " 200 %") + dp(16);
        float opacityWidth = label.measureText(tr("OPACITY") + " 20–100 %") + dp(16);
        float rowWidth = side * 4 + sizeWidth + opacityWidth + gap * 7;
        float x = w * .5f - rowWidth * .5f, y = dp(8);
        sizeMinus.set(x, y, x + side, y + side); x += side + gap;
        sizeTextX = x + sizeWidth * .5f; x += sizeWidth + gap;
        sizePlus.set(x, y, x + side, y + side); x += side + gap * 3;
        opacityMinus.set(x, y, x + side, y + side); x += side + gap;
        opacityTextX = x + opacityWidth * .5f; x += opacityWidth + gap;
        opacityPlus.set(x, y, x + side, y + side);
        y += side + gap;
        float widthWidth = label.measureText(tr("WIDTH") + " 50–200 %") + dp(16), heightWidth = label.measureText(tr("HEIGHT") + " 50–200 %") + dp(16);
        x = w * .5f - (side * 4 + widthWidth + heightWidth + gap * 7) * .5f;
        widthMinus.set(x, y, x + side, y + side); x += side + gap;
        widthTextX = x + widthWidth * .5f; x += widthWidth + gap;
        widthPlus.set(x, y, x + side, y + side); x += side + gap * 3;
        heightMinus.set(x, y, x + side, y + side); x += side + gap;
        heightTextX = x + heightWidth * .5f; x += heightWidth + gap;
        heightPlus.set(x, y, x + side, y + side);
        float layoutWidth = label.measureText(tr("STEERING: ") + ((GameActivity)getContext()).steeringName()) + dp(28);
        float resetWidth = label.measureText(tr("RESET")) + dp(28);
        float cancelWidth = label.measureText(tr("CANCEL")) + dp(28);
        float doneWidth = label.measureText(tr("DONE")) + dp(28);
        rowWidth = layoutWidth + resetWidth + cancelWidth + doneWidth + gap * 3;
        x = w * .5f - rowWidth * .5f; y += side + gap;
        layoutButton.set(x, y, x + layoutWidth, y + side); x += layoutWidth + gap;
        reset.set(x, y, x + resetWidth, y + side); x += resetWidth + gap;
        cancel.set(x, y, x + cancelWidth, y + side); x += cancelWidth + gap;
        done.set(x, y, x + doneWidth, y + side);
        float optionsWidth = Math.min((w * .58f - gap * 2) / 3, dp(160)), optionsCenter = w * .5f;
        y += side + gap;
        hideSelected.set(optionsCenter - optionsWidth * 1.5f - gap, y, optionsCenter - optionsWidth * .5f - gap, y + side);
        floatingButton.set(optionsCenter - optionsWidth * .5f, y, optionsCenter + optionsWidth * .5f, y + side);
        rebindButton.set(optionsCenter+optionsWidth*.5f+gap,y,optionsCenter+optionsWidth*1.5f+gap,y+side);
        String help = tr("Drag a control. Size, width and height affect the selection, or all. Red outlines mark overlaps.");
        helpSize = dp(12);
        label.setTextSize(helpSize);
        float helpWidth = label.measureText(help);
        if (helpWidth > w * .9f) {
            helpSize *= w * .9f / helpWidth;
            helpWidth = w * .9f;
        }
        y += side + gap;
        helpBackground.set(w * .5f - helpWidth * .5f - dp(10), y, w * .5f + helpWidth * .5f + dp(10), y + helpSize * 2);
    }

    @Override protected void onDraw(Canvas canvas) {
        super.onDraw(canvas);
        int save = canvas.save();
        if (editing) {
            canvas.drawColor(0xDD08080A);
            for (Control control : controls) if (!control.hidden()) {
                drawControl(canvas, control);
                if (overlaps(control)) { control.bounds(traceBounds); canvas.drawRect(traceBounds, frame); }
                if (control.userHidden) {
                    control.bounds(traceBounds);
                    canvas.drawLine(traceBounds.left, traceBounds.top, traceBounds.right, traceBounds.bottom, frame);
                }
            }
            if (selected != null) {
                selected.bounds(selectedBounds);
                selectedBounds.inset(-dp(6), -dp(6));
                canvas.drawRect(selectedBounds, frame);
            }
            drawEditor(canvas);
            canvas.restoreToCount(save);
            return;
        }
        drawImmersive(canvas);
        if (controlsVisible && !immersive()) for (Control control : controls) if (shown() ? !control.hidden() : control instanceof Zone && !((Zone) control).view)
            drawControl(canvas, control);
        canvas.restoreToCount(save);
    }

    private void drawControl(Canvas canvas, Control control) {
        float globalOpacity = opacity;
        opacity = 1;
        control.bounds(traceBounds);
        traceBounds.inset(-traceBounds.width(), -traceBounds.height());
        int save = canvas.saveLayerAlpha(traceBounds, Math.round(255 * (editing ? Math.max(.35f, control.alpha) : control.alpha)));
        canvas.translate(control.cx, control.cy);
        canvas.scale(control.stretchX, control.stretchY);
        canvas.translate(-control.cx, -control.cy);
        int mask = control instanceof ButtonControl ? ((ButtonControl)control).mask : control instanceof RectButton ? ((RectButton)control).mask : 0;
        drawingPressed = control.inUse || 
            (rightTrigger != null && rightTrigger.inUse && (rightTrigger.slideButtons & mask) != 0);
        control.draw(canvas);
        if (control == rightTrigger && cruise.locked()) {
            control.baseBounds(pressedBounds); pressedBounds.inset(-dp(4), -dp(4));
            stroke.setColor(TOGGLE_BORDER);
            canvas.drawRoundRect(pressedBounds, dp(10), dp(10), stroke);
        }
        if (control.binding!=0) {
            control.bounds(traceBounds);
            fill.setColor(BUTTON_BACKGROUND); canvas.drawRoundRect(traceBounds,dp(8),dp(8),fill);
            String action=actionName(control.binding);
            drawLabel(canvas,action,control.cx,control.cy,Math.min(dp(11),traceBounds.width()/Math.max(5,action.length())*1.5f),opacity);
        }
        drawingPressed = false;
        opacity = globalOpacity;
        canvas.restoreToCount(save);
    }

    private boolean overlaps(Control control) {
        if (control instanceof Zone) return false;   /* a button inside a corner simply wins there */
        control.bounds(selectedBounds);
        for (Control other : controls) if (other != control && !(other instanceof Zone) && !other.hidden() && !other.userHidden) {
            other.bounds(pressedBounds);
            if (selectedBounds.left < pressedBounds.right && pressedBounds.left < selectedBounds.right &&
                selectedBounds.top < pressedBounds.bottom && pressedBounds.top < selectedBounds.bottom) return true;
        }
        return false;
    }

    private void drawEditor(Canvas canvas) {
        float textSize = dp(12);
        drawButton(canvas, sizeMinus, "−", dp(18));
        drawButton(canvas, sizePlus, "+", dp(18));
        drawButton(canvas, widthMinus, "−", dp(18)); drawButton(canvas, widthPlus, "+", dp(18));
        drawButton(canvas, heightMinus, "−", dp(18)); drawButton(canvas, heightPlus, "+", dp(18));
        drawText(canvas, "WIDTH " + dimensionPercent(true), widthTextX, widthMinus.centerY(), textSize);
        drawText(canvas, "HEIGHT " + dimensionPercent(false), heightTextX, heightMinus.centerY(), textSize);
        drawButton(canvas, opacityMinus, "−", dp(18));
        drawButton(canvas, opacityPlus, "+", dp(18));
        drawText(canvas, selected == null ? "SIZE" : "SIZE " + Math.round(selected.scale / selected.designedScale() * 100) + " %", sizeTextX, sizeMinus.centerY(), textSize);
        drawText(canvas, "OPACITY " + controlPercent(2), opacityTextX, opacityMinus.centerY(), textSize);
        drawButton(canvas, layoutButton, "STEERING: " + ((GameActivity)getContext()).steeringName(), textSize);
        drawButton(canvas, reset, "RESET", textSize);
        drawButton(canvas, cancel, "CANCEL", textSize);
        drawButton(canvas, done, "DONE", textSize);
        drawButton(canvas, hideSelected, selected != null && selected.userHidden ? "SHOW BUTTON" : "HIDE BUTTON", textSize);
        if (steeringMode == STEERING_STICK) drawButton(canvas, floatingButton, floatingSteering ? "STICK UNDER THE THUMB: ON" : "STICK UNDER THE THUMB: OFF", textSize);
        drawButton(canvas, rebindButton, rebindable(selected) && selected.binding != 0 ? actionName(selected.binding) : "REBIND", textSize);
        fill.setColor(BUTTON_BACKGROUND);
        canvas.drawRoundRect(helpBackground, dp(8), dp(8), fill);
        drawLabel(canvas, tr("Drag a control. Size, width and height affect the selection, or all. Red outlines mark overlaps."),
            helpBackground.centerX(), helpBackground.centerY(), helpSize, 1);
    }

    private String tr(String text) {
        GameActivity activity = (GameActivity) getContext();
        if (text.startsWith("Drag a control")) return activity.tr(text,
            "Перетащите кнопку. Размер, ширина и высота: выбранная или все. Красная рамка — пересечение.");
        if (text.startsWith("STEERING: ")) return activity.tr("Steering: ", "Руление: ") + text.substring(10);
        if (text.equals("HIDE")) return activity.tr("HIDE", "СКРЫТЬ");
        if (text.equals("TOUCH")) return activity.tr("TOUCH", "СЕНСОР");
        if (text.equals("EDIT")) return activity.tr("EDIT", "ИЗМЕНИТЬ");
        if (text.equals("SIZE")) return activity.tr(text, "РАЗМЕР");
        if (text.equals("WIDTH")) return activity.tr(text, "ШИРИНА");
        if (text.equals("HEIGHT")) return activity.tr(text, "ВЫСОТА");
        if (text.equals("OPACITY")) return activity.tr(text, "НЕПРОЗРАЧНОСТЬ");
        if (text.equals("GAS")) return activity.tr(text, "ГАЗ");
        if (text.equals("BRAKE")) return activity.tr(text, "ТОРМОЗ");
        if (text.equals("RESET")) return activity.tr("RESET", "СБРОС");
        if (text.equals("CANCEL")) return activity.tr("CANCEL", "ОТМЕНА");
        if (text.equals("DONE")) return activity.tr("DONE", "ГОТОВО");
        if (text.equals("HIDE BUTTON")) return activity.tr(text, "СКРЫТЬ КНОПКУ");
        if (text.equals("SHOW BUTTON")) return activity.tr(text, "ПОКАЗАТЬ КНОПКУ");
        if (text.equals("STICK UNDER THE THUMB: ON")) return activity.tr(text, "СТИК ПОД ПАЛЬЦЕМ: ВКЛ");
        if (text.equals("REBIND")) return activity.tr(text, "ДЕЙСТВИЕ");
        if (text.equals("STICK UNDER THE THUMB: OFF")) return activity.tr(text, "СТИК ПОД ПАЛЬЦЕМ: ВЫКЛ");
        return text;
    }

    private void drawButton(Canvas canvas, RectF bounds, String text, float size) {
        text = tr(text);
        fill.setColor(BUTTON_BACKGROUND);
        stroke.setColor(TOGGLE_BORDER);
        canvas.drawRoundRect(bounds, dp(9), dp(9), fill);
        canvas.drawRoundRect(bounds, dp(9), dp(9), stroke);
        label.setTextSize(size);
        float measured = label.measureText(text);
        if (measured > bounds.width() - dp(12)) size *= Math.max(1, bounds.width() - dp(12)) / measured;
        drawLabel(canvas, text, bounds.centerX(), bounds.centerY(), size, 1);
    }

    private void drawText(Canvas canvas, String text, float x, float y, float size) {
        GameActivity activity = (GameActivity) getContext();
        if (text.startsWith("SIZE")) text = activity.tr("SIZE", "РАЗМЕР") + text.substring("SIZE".length());
        else if (text.startsWith("OPACITY")) text = activity.tr("OPACITY", "НЕПРОЗРАЧНОСТЬ") + text.substring("OPACITY".length());
        else if (text.startsWith("WIDTH")) text = activity.tr("WIDTH", "ШИРИНА") + text.substring("WIDTH".length());
        else if (text.startsWith("HEIGHT")) text = activity.tr("HEIGHT", "ВЫСОТА") + text.substring("HEIGHT".length());
        label.setTextSize(size);
        float half = label.measureText(text) * .5f + dp(8);
        fill.setColor(BUTTON_BACKGROUND);
        canvas.drawRoundRect(x - half, y - size, x + half, y + size, dp(8), dp(8), fill);
        drawLabel(canvas, text, x, y, size, 1);
    }

    private abstract class Control {
        final String id;
        final int designWidth = width, designHeight = height;
        final boolean profileTilt = steeringMode == STEERING_TILT;
        int binding;
        final int[] bindings = new int[3];
        float cx, cy, scale = 1, stretchX = 1, stretchY = 1;
        final float[] px = new float[3], py = new float[3], ps = {1, 1, 1};
        final float[] pw = {1, 1, 1}, ph = {1, 1, 1};
        final float[] pa = {.6f, .6f, .6f};
        float alpha = .6f;
        final boolean[] custom = new boolean[3], hiddenLayout = new boolean[3];
        final float[] fx = new float[3], fy = new float[3], fs = {1, 1, 1};
        boolean personalized, inUse, userHidden;
        int visibleOn = EN_ALL;

        Control(String id, float x, float y) {
            this.id = id;
            cx = x; cy = y;
            java.util.Arrays.fill(fx, x);
            java.util.Arrays.fill(fy, y);
        }
        void defaultFor(int d, float x, float y, float s) { fx[d] = x; fy[d] = y; fs[d] = s; }
        float designedScale() { float s = fs[editedLayout]; return s > 0 ? s : 1; }
        void use(int d) {
            if (custom[d]) { cx = px[d]; cy = py[d]; scale = ps[d]; }
            else {
                cx = safeLeft + fx[d] * (width - safeLeft - safeRight) / width;
                cy = safeTop + fy[d] * (height - safeTop - safeBottom) / height;
                scale = fs[d];
            }
            stretchX = custom[d] ? pw[d] : 1; stretchY = custom[d] ? ph[d] : 1;
            alpha = pa[d];
            personalized = custom[d]; userHidden = hiddenLayout[d]; binding=bindings[d];
            fit();
        }
        void saveIn(int d) { pa[d] = alpha; px[d] = cx; py[d] = cy; ps[d] = scale; pw[d] = stretchX; ph[d] = stretchY; custom[d] = personalized; hiddenLayout[d] = userHidden; bindings[d]=binding; }
        abstract void place();
        void fit() {
            place(); bounds(traceBounds);
            float halfX = traceBounds.width() * .5f, halfY = traceBounds.height() * .5f;
            float centerX = (safeLeft + viewRight()) * .5f, centerY = (safeTop + viewBottom()) * .5f;
            cx = clamp(cx, Math.min(centerX, safeLeft + halfX + dp(4)), Math.max(centerX, viewRight() - halfX - dp(4)));
            cy = clamp(cy, Math.min(centerY, safeTop + halfY + dp(4)), Math.max(centerY, viewBottom() - halfY - dp(4)));
            place();
        }
        void moveTo(float x, float y) { cx = x; cy = y; fit(); }
        abstract void baseBounds(RectF out);
        final void bounds(RectF out) {
            baseBounds(out);
            out.set(cx + (out.left - cx) * stretchX, cy + (out.top - cy) * stretchY,
                cx + (out.right - cx) * stretchX, cy + (out.bottom - cy) * stretchY);
        }
        abstract boolean baseContains(float x, float y);
        final boolean contains(float x, float y) { return baseContains(cx + (x - cx) / stretchX, cy + (y - cy) / stretchY); }
        void press(float x, float y) { inUse = true; move(x, y); }
        void move(float x, float y) { }
        /** What draw() shows that move() can change; MOVE events redraw only when it differs. */
        int visualState() { return inUse ? 1 : 0; }
        void release() { inUse = false; }
        void up() { release(); }
        int buttons() { return 0; }
        final int outputButtons() {
            return binding!=0 && inUse ? ACTION_MASKS[binding] : binding!=0 ? 0 : buttons();
        }
        boolean hidden() { return (visibleOn & (1 << currentLayout())) == 0 || (userHidden && !editing); }
        abstract void draw(Canvas canvas);
    }

    private class ButtonControl extends Control {
        final String text;
        final float baseRadius;
        final int mask;
        float radius;
        String drivingText;
        ButtonControl(String id, String text, float x, float y, float radius, int mask) {
            super(id, x, y); this.text = text; baseRadius = radius; this.mask = mask; place();
        }
        void place() { radius = Math.max(dp(24), baseRadius * scale); }
        void baseBounds(RectF out) { out.set(cx - radius, cy - radius, cx + radius, cy + radius); }
        boolean baseContains(float x, float y) {
            float dx = x - cx, dy = y - cy;
            return dx * dx + dy * dy <= radius * radius * 1.35f;
        }
        int buttons() { return inUse ? mask : 0; }
        void draw(Canvas canvas) {
            if (currentLayout() == NORMAL) drawCircle(canvas, cx, cy, radius, inUse);
            else {
                fill.setColor(withOpacity(drawingPressed ? PRESSED : FILL)); stroke.setColor(withOpacity(BORDER));
                canvas.drawRoundRect(cx - radius, cy - radius, cx + radius, cy + radius, dp(10), dp(10), fill);
                canvas.drawRoundRect(cx - radius, cy - radius, cx + radius, cy + radius, dp(10), dp(10), stroke);
            }
                drawLabel(canvas, currentLayout() == NORMAL || drivingText == null ? text : drivingText,
                    cx, cy, Math.min(radius * .72f, radius * 2.5f / Math.max(2, (currentLayout() == NORMAL || drivingText == null ? text : drivingText).length())), opacity);
        }
    }

    /** One flame = the first level, three = the second, in the two colours of the game's own icons and power bar. Dim
     *  while a press would do nothing; lit as long as the game would set off a power play at once. */
    private final class PowerButton extends ButtonControl {
        final int level, main, light, core;
        final Path flame = new Path();
        PowerButton(String id, String text, float x, float y, float radius, int mask, int level) {
            super(id, text, x, y, radius, mask);
            this.level = level;
            /* the game's icons and power bar as they look on the screen: 2BC2CC and 42EFEB, FD704A and FB8551 */
            main = level == 1 ? 0x1CAFD8 : 0xFD5228;
            light = level == 1 ? 0x42E0F0 : 0xFF8551;
            core = level == 1 ? 0xE2FCFF : 0xFFE9C4;
        }
        private int color(int rgb, float alpha) { return rgb | Math.round(255 * clamp(alpha, 0, 1)) << 24; }
        /** Around the middle of the foot, one high. */
        private void flame(Canvas canvas, float x, float foot, float height, float lean, boolean lit, float strength) {
            int save = canvas.save();
            canvas.translate(x, foot); canvas.rotate(lean); canvas.scale(height, height);
            for (int part = 0; part < 2; ++part) {
                flame.reset();
                flame.moveTo(.04f, -1);
                flame.cubicTo(.08f, -.78f, .36f, -.64f, .36f, -.33f);
                flame.cubicTo(.36f, -.12f, .2f, 0, 0, 0);
                flame.cubicTo(-.2f, 0, -.36f, -.12f, -.36f, -.34f);
                flame.cubicTo(-.36f, -.5f, -.28f, -.6f, -.2f, -.7f);
                flame.cubicTo(-.18f, -.6f, -.14f, -.55f, -.08f, -.52f);
                flame.cubicTo(-.12f, -.7f, -.08f, -.88f, .04f, -1);
                flame.close();
                fill.setShader(part == 0 ?
                    new LinearGradient(0, -1, 0, 0, color(lit ? light : main, strength), color(main, strength), Shader.TileMode.CLAMP) :
                    new LinearGradient(0, -1, 0, 0, color(light, 0), color(lit ? core : light, strength), Shader.TileMode.CLAMP));
                fill.setColor(Color.BLACK);
                canvas.drawPath(flame, fill);
                canvas.scale(.5f, .55f); canvas.translate(.02f, -.06f);
            }
            fill.setShader(null);
            canvas.restoreToCount(save);
        }
        @Override void draw(Canvas canvas) {
            boolean lit = editing || (powerReady & level) != 0;
            float strength = drawingPressed || lit && !editing ? 1 : opacity * (lit ? 1 : .55f), corner = dp(10);
            if (lit && !editing) {
                fill.setShader(new RadialGradient(cx, cy, radius * 1.75f, new int[] {color(main, .85f), color(main, .5f), color(main, 0)},
                    new float[] {0, .57f, 1}, Shader.TileMode.CLAMP));
                fill.setColor(Color.BLACK);
                canvas.drawCircle(cx, cy, radius * 1.75f, fill);
                fill.setShader(null);
            }
            fill.setColor(drawingPressed ? color(main, .6f) : lit && !editing ? color(0x101014, .5f) : withOpacity(FILL));
            stroke.setColor(lit ? color(light, strength) : withOpacity(BORDER & 0x7FFFFFFF));
            canvas.drawRoundRect(cx - radius, cy - radius, cx + radius, cy + radius, corner, corner, fill);
            canvas.drawRoundRect(cx - radius, cy - radius, cx + radius, cy + radius, corner, corner, stroke);
            float foot = cy + radius * .68f;
            if (level == 1) flame(canvas, cx, foot, radius * 1.4f, 0, lit, strength);
            else {
                flame(canvas, cx - radius * .4f, foot, radius * .95f, -14, lit, strength);
                flame(canvas, cx + radius * .4f, foot, radius * .95f, 14, lit, strength);
                flame(canvas, cx, foot, radius * 1.4f, 0, lit, strength);
            }
        }
    }

    /** Pause (upper left corner) and view (upper right: tap = next view, hold = look back), the zones and hints of the
     *  owner's Real Racing 3: 28 x 34 % of the screen, icon and labels at the same places, active also without the hint. */
    private final class Zone extends Control {
        final boolean view;
        final RectF area = new RectF();
        private boolean inside, back;
        private final Runnable hold = () -> { if (inUse) { back = true; sendState(); } };
        Zone(String id, boolean view) {
            super(id, view ? width * .86f : width * .14f, height * .17f);
            this.view = view; visibleOn = EN_DRIVING; place();
        }
        @Override void place() { area.set(cx - viewWidth * .14f * scale, cy - viewHeight * .17f * scale, cx + viewWidth * .14f * scale, cy + viewHeight * .17f * scale); }
        @Override void use(int d) {
            super.use(d);
            if (!custom[d]) { cx = fx[d]; cy = fy[d]; fit(); }   /* the corner of the screen itself, not of the safe area */
        }
        @Override void fit() {
            place(); bounds(traceBounds);
            float halfX = Math.min(viewWidth * .5f, traceBounds.width() * .5f), halfY = Math.min(viewHeight * .5f, traceBounds.height() * .5f);
            cx = clamp(cx, halfX, viewWidth - halfX); cy = clamp(cy, halfY, viewHeight - halfY);
            place();
        }
        @Override void baseBounds(RectF out) { out.set(area); }
        @Override boolean baseContains(float x, float y) { return area.contains(x, y); }
        @Override void press(float x, float y) {
            super.press(x, y);
            if (view) postDelayed(hold, android.view.ViewConfiguration.getLongPressTimeout());
        }
        @Override void move(float x, float y) { inside = contains(x, y); }
        @Override void release() { super.release(); back = false; removeCallbacks(hold); }
        @Override void up() {
            boolean tap = inside && !back;
            release();
            if (!tap) return;
            if (view) pulse(Y);
            else DrivingControls.this.post(((GameActivity) getContext())::onDrivingPause);
        }
        @Override int buttons() { return back ? DPAD_DOWN : 0; }
        @Override void draw(Canvas canvas) {
            float alpha = editing ? .8f : hint;
            if (alpha <= 0) return;
            float w = area.width(), h = area.height(), icon = h * .25f, line = icon * .09f;
            float x = clamp(area.left + w * (view ? .536f : .464f), safeLeft + w * .3f, viewRight() - w * .3f), y = area.top + h * .412f;
            if (editing) {
                canvas.drawRoundRect(area.left + dp(1), area.top + dp(1), area.right - dp(1), area.bottom - dp(1), dp(6), dp(6), pauseFrame);
            }
            int white = Math.round(255 * alpha) << 24 | 0xFFFFFF;
            fill.setColor(white); stroke.setColor(white); stroke.setStrokeWidth(line);
            if (view) {
                canvas.drawRoundRect(x - icon * .62f, y - icon * .36f, x + icon * .62f, y + icon * .46f, icon * .12f, icon * .12f, stroke);
                canvas.drawRect(x - icon * .22f, y - icon * .52f, x + icon * .22f, y - icon * .36f, fill);
                canvas.drawCircle(x, y + icon * .05f, icon * .27f, stroke);
                canvas.drawCircle(x, y + icon * .05f, icon * .11f, fill);
            } else {
                canvas.drawRect(x - icon * .34f, y - icon * .5f, x - icon * .1f, y + icon * .5f, fill);
                canvas.drawRect(x + icon * .1f, y - icon * .5f, x + icon * .34f, y + icon * .5f, fill);
            }
            stroke.setStrokeWidth(dp(2));
            GameActivity activity = (GameActivity) getContext();
            text(canvas, view ? activity.tr("VIEW", "ВИД") : activity.tr("PAUSE", "ПАУЗА"), x, area.top + h * .64f, h * .115f, w * .7f, alpha);
            if (view) text(canvas, activity.tr("HOLD: REAR VIEW", "УДЕРЖИВАЙТЕ — ВИД СЗАДИ"), x, area.top + h * .787f, h * .085f, w * .9f, alpha);
        }
        private void text(Canvas canvas, String text, float x, float y, float size, float room, float alpha) {
            label.setTextSize(size);
            drawLabel(canvas, text, x, y, size * Math.min(1, room / label.measureText(text)), alpha);
        }
    }

    private class RectButton extends Control {
        final String text;
        final float baseWidth, baseHeight;
        final int mask;
        final RectF bounds = new RectF();
        String drivingText;
        RectButton(String id, String text, float x, float y, float width, float height, int mask) {
            super(id, x, y); this.text = text; baseWidth = width; baseHeight = height; this.mask = mask; place();
        }
        void place() {
            float w = Math.max(dp(24), baseWidth * scale * .5f), h = Math.max(dp(24), baseHeight * scale * .5f);
            bounds.set(cx - w, cy - h, cx + w, cy + h);
        }
        void baseBounds(RectF out) { out.set(bounds); }
        boolean baseContains(float x, float y) { return bounds.contains(x, y); }
        int buttons() { return inUse ? mask : 0; }
        void draw(Canvas canvas) {
            if (mask == START && currentLayout() != NORMAL) {
                drawPause(canvas, cx, cy, Math.min(bounds.width(), bounds.height()) * .62f);
                return;
            }
            float radius = Math.min(dp(10), bounds.height() * .5f);
            fill.setColor(withOpacity(drawingPressed ? PRESSED : FILL));
            stroke.setColor(withOpacity(BORDER));
            canvas.drawRoundRect(bounds, radius, radius, fill);
            canvas.drawRoundRect(bounds, radius, radius, stroke);
                drawLabel(canvas, currentLayout() == NORMAL || drivingText == null ? text : drivingText,
                    bounds.centerX(), bounds.centerY(), dp(11) * scale, opacity);
        }
    }

    private final class Trigger extends RectButton {
        final boolean brake;
        int slideButtons;
        final RectF pedal = new RectF();
        Trigger(String id, String text, float x, float y, float width, float height, boolean brake) {
            super(id, text, x, y, width, height, 0); this.brake = brake; place();
        }
        @Override void place() {
            super.place();
            if (pedal == null) return;
            float w = baseWidth * scale * (brake ? .74f : .6f);
            float h = baseWidth * scale * (brake ? .9f : 1.15f);
            float x = clamp(cx, w * .5f + dp(4), width - w * .5f - dp(4));
            float y = clamp(cy, h * .5f + dp(4), height - h * .5f - dp(4));
            pedal.set(x - w * .5f, y - h * .5f, x + w * .5f, y + h * .5f);
        }
        @Override void move(float x, float y) {
            slideButtons = 0;
            if (brake || currentLayout() == NORMAL) return;
            for (Control control : controls) {
                int mask = control instanceof ButtonControl ? ((ButtonControl)control).mask :
                    control instanceof RectButton ? ((RectButton)control).mask : 0;
                if ((mask == A || mask == B) && !control.hidden() && control.contains(x, y))
                    slideButtons |= control.binding == 0 ? mask : ACTION_MASKS[control.binding];
            }
        }
        @Override int buttons() { return inUse ? slideButtons | (brake ? BRAKE : GAS) : !brake && cruise.locked() ? GAS : 0; }
        @Override void release() { super.release(); slideButtons = 0; }
        @Override int visualState() { return super.visualState() * 31 + slideButtons; }
        @Override boolean baseContains(float x, float y) { return currentLayout() == NORMAL ? super.baseContains(x, y) : pedal.contains(x, y); }
        @Override void baseBounds(RectF out) { if (currentLayout() == NORMAL) super.baseBounds(out); else out.set(pedal); }
        @Override void draw(Canvas canvas) { if (currentLayout() == NORMAL) super.draw(canvas); else drawPedal(canvas, pedal, brake, inUse); }
    }

    private final class Wheel extends Control {
        final float baseRadius;
        float radius, angle, previousAngle, value;
        Wheel(String id, float x, float y, float radius) { super(id, x, y); baseRadius = radius; place(); }
        void place() { radius = baseRadius * scale; }
        void baseBounds(RectF out) { out.set(cx - radius, cy - radius, cx + radius, cy + radius); }
        boolean baseContains(float x, float y) { return Math.hypot(x - cx, y - cy) <= radius * 1.1f; }
        float pointerAngle(float x, float y) { return (float)Math.toDegrees(Math.atan2((y - cy) / stretchY, (x - cx) / stretchX)); }
        @Override void press(float x, float y) { inUse = true; previousAngle = pointerAngle(x, y); }
        void move(float x, float y) {
            if (Math.hypot((x - cx) / stretchX, (y - cy) / stretchY) < radius * .2f) return;
            float next = pointerAngle(x, y), delta = next - previousAngle;
            if (delta > 180) delta -= 360;
            if (delta < -180) delta += 360;
            previousAngle = next;
            angle = clamp(angle + delta, -135, 135);
            value = angle / 135;
        }
        void release() { super.release(); angle = value = 0; }
        @Override int visualState() { return super.visualState() * 31 + Float.floatToIntBits(angle); }
        void draw(Canvas canvas) {
            drawCircle(canvas, cx, cy, radius, inUse);
            int save = canvas.save(); canvas.rotate(angle, cx, cy);
            stroke.setColor(withOpacity(BORDER)); stroke.setStrokeWidth(dp(5));
            canvas.drawCircle(cx, cy, radius * .78f, stroke);
            canvas.drawLine(cx - radius * .75f, cy - radius * .15f, cx, cy, stroke);
            canvas.drawLine(cx + radius * .75f, cy - radius * .15f, cx, cy, stroke);
            canvas.drawLine(cx, cy, cx, cy + radius * .76f, stroke);
            stroke.setStrokeWidth(dp(2));
            canvas.restoreToCount(save);
        }
    }

    private final class Stick extends Control {
        final String text;
        final float baseRadius;
        float radius, xValue, yValue, anchorX, anchorY;
        Stick(String id, String text, float x, float y, float radius) {
            super(id, x, y); this.text = text; baseRadius = radius; place();
        }
        void place() { radius = baseRadius * scale; }
        void baseBounds(RectF out) {
            out.set(cx - radius, cy - radius, cx + radius, cy + radius);
        }
        boolean baseContains(float x, float y) {
            float dx = x - cx, dy = y - cy;
            return dx * dx + dy * dy <= radius * radius * 1.55f;
        }
        @Override void press(float x, float y) {
            anchorX = currentLayout() == DRIVING && this == leftStick && floatingSteering ? x : cx;
            anchorY = currentLayout() == DRIVING && this == leftStick && floatingSteering ? y : cy;
            super.press(x, y);
        }
        void move(float x, float y) {
            float dx = (x - anchorX) / (radius * stretchX), dy = (y - anchorY) / (radius * stretchY);
            if (this == leftStick && currentLayout() == DRIVING) {
                xValue = deadZone(dx, steeringDeadZone);
                yValue = 0;
                return;
            }
            float length = (float) Math.sqrt(dx * dx + dy * dy);
            if (length > 1) { dx /= length; dy /= length; }
            xValue = Math.abs(dx) < .08f ? 0 : dx;
            yValue = Math.abs(dy) < .08f ? 0 : dy;
        }
        void release() { super.release(); xValue = yValue = 0; }
        @Override int visualState() {
            return (super.visualState() * 31 + Float.floatToIntBits(xValue)) * 31 + Float.floatToIntBits(yValue);
        }
        void draw(Canvas canvas) {
            float x = inUse ? anchorX : cx, y = inUse ? anchorY : cy;
            drawCircle(canvas, x, y, radius, false);
            float knobX = x + xValue * radius * .58f, knobY = y + yValue * radius * .58f;
            drawCircle(canvas, knobX, knobY, radius * .43f, inUse);
            drawLabel(canvas, text, knobX, knobY, radius * .34f, opacity);
        }
    }

    private final class Arrow extends Control {
        final float baseSide;
        final int side;
        final RectF box = new RectF();
        final Path path = new Path();
        Arrow(String id, float x, float y, float side, int direction) {
            super(id, x, y); baseSide = side; this.side = direction; visibleOn = EN_DRAG; place();
        }
        void place() {
            float m = baseSide * scale * .5f;
            box.set(cx - m, cy - m, cx + m, cy + m);
            float t = m * .42f;
            path.reset();
            path.moveTo(cx + side * t, cy);
            path.lineTo(cx - side * t * .75f, cy - t);
            path.lineTo(cx - side * t * .75f, cy + t);
            path.close();
        }
        void baseBounds(RectF out) { out.set(box); }
        boolean baseContains(float x, float y) { return box.contains(x, y); }
        void draw(Canvas canvas) {
            float radius = Math.min(dp(10), box.height() * .2f);
            fill.setColor(withOpacity(drawingPressed ? PRESSED : FILL)); stroke.setColor(withOpacity(BORDER));
            canvas.drawRoundRect(box, radius, radius, fill);
            canvas.drawRoundRect(box, radius, radius, stroke);
            fill.setColor(withOpacity(BORDER));
            canvas.drawPath(path, fill);
        }
    }

    private final class Dpad extends Control {
        final float baseRadius;
        float radius;
        final RectF vertical = new RectF(), horizontal = new RectF();
        int mask;
        Dpad(String id, float x, float y, float radius) { super(id, x, y); baseRadius = radius; place(); }
        void place() {
            radius = baseRadius * scale;
            float arm = radius * .36f;
            vertical.set(cx - arm, cy - radius, cx + arm, cy + radius);
            horizontal.set(cx - radius, cy - arm, cx + radius, cy + arm);
        }
        void baseBounds(RectF out) { out.set(cx - radius, cy - radius, cx + radius, cy + radius); }
        boolean baseContains(float x, float y) { return Math.abs(x - cx) <= radius && Math.abs(y - cy) <= radius; }
        void move(float x, float y) {
            float dx = x - cx, dy = y - cy, threshold = radius * .2f;
            mask = 0;
            if (dx < -threshold) mask |= DPAD_LEFT;
            if (dx > threshold) mask |= DPAD_RIGHT;
            if (dy < -threshold) mask |= DPAD_UP;
            if (dy > threshold) mask |= DPAD_DOWN;
        }
        void release() { super.release(); mask = 0; }
        @Override int visualState() { return super.visualState() * 31 + mask; }
        int buttons() { return inUse ? mask : 0; }
        void draw(Canvas canvas) {
            fill.setColor(withOpacity(inUse ? PRESSED_DPAD : FILL)); stroke.setColor(withOpacity(BORDER));
            float r = dp(6);
            canvas.drawRoundRect(vertical, r, r, fill); canvas.drawRoundRect(horizontal, r, r, fill);
            canvas.drawRoundRect(vertical, r, r, stroke); canvas.drawRoundRect(horizontal, r, r, stroke);
        }
    }

    private void drawPedal(Canvas canvas, RectF bounds, boolean brake, boolean pressed) {
        pressedBounds.set(bounds);
        if (pressed) pressedBounds.inset(bounds.width() * .05f, bounds.height() * .05f);
        float radius = pressedBounds.width() * (brake ? .18f : .28f);
        fill.setColor(withOpacity(pressed || drawingPressed ? PRESSED : FILL)); stroke.setColor(withOpacity(BORDER));
        canvas.drawRoundRect(pressedBounds, radius, radius, fill);
        canvas.drawRoundRect(pressedBounds, radius, radius, stroke);
        float margin = pressedBounds.width() * .22f;
        canvas.drawLine(pressedBounds.left + margin, pressedBounds.top + margin, pressedBounds.right - margin, pressedBounds.top + margin, stroke);
        canvas.drawLine(pressedBounds.left + margin, pressedBounds.bottom - margin, pressedBounds.right - margin, pressedBounds.bottom - margin, stroke);
        drawLabel(canvas, tr(brake ? "BRAKE" : "GAS"), pressedBounds.centerX(), pressedBounds.centerY(), dp(12), opacity);
    }

    private void drawCircle(Canvas canvas, float x, float y, float radius, boolean pressed) {
        fill.setColor(withOpacity(pressed || drawingPressed ? PRESSED : FILL)); stroke.setColor(withOpacity(BORDER));
        canvas.drawCircle(x, y, radius, fill);
        canvas.drawCircle(x, y, radius, stroke);
    }

    private int withOpacity(int color) {
        return (color & 0x00FFFFFF) | (Math.round(Color.alpha(color) * (drawingPressed ? 1 : opacity)) << 24);
    }

    private void drawPause(Canvas canvas, float x, float y, float size) {
        float bar = size * .22f, gap = size * .22f;
        stroke.setColor(Color.argb(255, 0, 0, 0)); stroke.setStrokeWidth(dp(3));
        fill.setColor(Color.WHITE);
        for (int i = 0; i < 2; ++i) {
            float left = x - bar - gap * .5f + i * (bar + gap);
            pressedBounds.set(left, y - size * .5f, left + bar, y + size * .5f);
            canvas.drawRect(pressedBounds, stroke);
            canvas.drawRect(pressedBounds, fill);
        }
        stroke.setStrokeWidth(dp(2));
    }

    private void drawLabel(Canvas canvas, String text, float x, float y, float size, float alpha) {
        label.setTextSize(size);
        label.setAlpha(Math.round(255 * (drawingPressed ? 1 : alpha)));
        label.getFontMetrics(metrics);
        canvas.drawText(text, x, y - (metrics.ascent + metrics.descent) / 2, label);
    }

    private float dp(float value) { return value * density; }
    private static float clamp(float value, float min, float max) { return Float.isFinite(value) ? Math.max(min, Math.min(max, value)) : min; }
}
