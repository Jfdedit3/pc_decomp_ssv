package org.splitsecond.port;

import android.content.Context;
import android.view.Display;
import android.view.WindowManager;

/** The caps above 60 share a 120 Hz simulation clock, independently of display refresh. */
public final class Fps120 {
    private Fps120() { }
    private static final int[] LIMITS = {30, 40, 45, 50, 60, 75, 90, 120};

    static boolean allowed(int value) {
        for (int limit : LIMITS) if (limit == value) return true;
        return false;
    }

    /** Prefer a whole number of refreshes per frame. Otherwise choose the fastest
     * available mode for finer spacing, without changing the game's cap. */
    static Display.Mode mode(Display display, float fps) {
        Display.Mode current = display.getMode(), exact = null, fastest = null;
        for (Display.Mode mode : display.getSupportedModes()) {
            if (mode.getPhysicalWidth() != current.getPhysicalWidth() ||
                mode.getPhysicalHeight() != current.getPhysicalHeight()) continue;
            float hz = mode.getRefreshRate();
            if (!(hz >= fps - 1f)) continue;
            if (fastest == null || hz > fastest.getRefreshRate()) fastest = mode;
            if (Math.abs(hz - fps * Math.round(hz / fps)) <= 1f &&
                (exact == null || hz < exact.getRefreshRate())) exact = mode;
        }
        return exact != null ? exact : fastest;
    }

    static int count(Context context) {
        Display display = ((WindowManager)context.getSystemService(Context.WINDOW_SERVICE)).getDefaultDisplay();
        Display.Mode current = display.getMode();
        float max = 60;
        for (Display.Mode mode : display.getSupportedModes()) {
            if (mode.getPhysicalWidth() == current.getPhysicalWidth() &&
                mode.getPhysicalHeight() == current.getPhysicalHeight()) max = Math.max(max, mode.getRefreshRate());
        }
        int n = LIMITS.length;
        while (n > 1 && LIMITS[n-1] > max + 1f) --n;
        return n;
    }

    static int next(Context context, int value, int direction) {
        int n = count(context);
        for (int i = 0; i < n; ++i)
            if (LIMITS[i] == value) return LIMITS[Math.floorMod(i + direction, n)];
        return 60;
    }

    static float effective(Context context, float value) {
        return value > 60 && value > LIMITS[count(context)-1] ? 60f : value;
    }

    static float surfaceRate(float fps, float displayRate, boolean requestDisplay60) {
        // Request the selected panel mode. Native pacing alone limits pictures
        // to e.g. 90 on a device with only 60 and 120 Hz modes.
        if (fps > 60) return displayRate > 0 ? displayRate : fps;
        return requestDisplay60 ? fps : 0f;
    }
}
