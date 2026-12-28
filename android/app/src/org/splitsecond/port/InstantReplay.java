package org.splitsecond.port;

import android.view.MotionEvent;

/** One finger can own the live replay prompt while other fingers continue driving. */
final class InstantReplay {
    static final int OFFER = 30, STATE = OFFER + 5;
    private int pointer = -1, token;
    private float startX, startY;
    private long startTime;

    void clear() { pointer = -1; token = 0; }

    private static boolean inside(float x, float y, float[] state, int w, int h, float density) {
        return w > 0 && h > 0 && state[OFFER] > 0 &&
            Math.abs(x - state[OFFER + 1] * w) <= Math.max(24 * density, state[OFFER + 3] * w) &&
            Math.abs(y - state[OFFER + 2] * h) <= Math.max(24 * density, state[OFFER + 4] * h);
    }

    private void check(float x, float y, float density) {
        float dx = x - startX, dy = y - startY;
        if (!(dx * dx + dy * dy <= 16 * 16 * density * density)) token = 0;
    }

    /** Positive = submit this offer, -1 = owned without activation, 0 = pass to driving. */
    int motion(MotionEvent event, float[] state, int w, int h, float density) {
        int action = event.getActionMasked();
        if (action == MotionEvent.ACTION_CANCEL) { clear(); return 0; }
        if (action == MotionEvent.ACTION_DOWN) clear();
        int index = event.getActionIndex();
        if (action == MotionEvent.ACTION_DOWN || action == MotionEvent.ACTION_POINTER_DOWN) {
            if (pointer >= 0 || !inside(event.getX(index), event.getY(index), state, w, h, density)) return 0;
            pointer = event.getPointerId(index);
            token = (int) state[OFFER];
            startX = event.getX(index); startY = event.getY(index);
            startTime = event.getEventTime();
            return -1;
        }
        if (pointer < 0) return 0;
        int at = event.findPointerIndex(pointer);
        if (at < 0) { clear(); return 0; }
        for (int i = 0; i < event.getHistorySize(); i++)
            check(event.getHistoricalX(at, i), event.getHistoricalY(at, i), density);
        check(event.getX(at), event.getY(at), density);
        if (action == MotionEvent.ACTION_MOVE) return event.getPointerCount() == 1 ? -1 : 0;
        if (at != index || (action != MotionEvent.ACTION_UP && action != MotionEvent.ACTION_POINTER_UP)) return 0;
        long held = event.getEventTime() - startTime;
        int result = token != 0 && token == (int) state[OFFER] && held >= 0 && held <= 700 &&
            inside(event.getX(at), event.getY(at), state, w, h, density) ? token : -1;
        clear();
        return result;
    }
}
