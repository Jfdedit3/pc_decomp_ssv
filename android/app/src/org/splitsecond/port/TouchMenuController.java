package org.splitsecond.port;

import android.view.MotionEvent;

/** Touch in the menus. The first finger goes unchanged to the host, which hit-tests the game's own screens
 *  (host/ss_ui_touch.c): a tap selects and opens what lies under it, a swipe moves lists, pages and cars.
 *  Keys (Back, films before the menus) stay pulses of the virtual pad and keyboard. */
final class TouchMenuController {
    static final int DOWN = 0, MOVE = 1, UP = 2, CANCEL = 3, BACK = 4;
    // Tagged packets use the existing JNI seam; input.c owns poll/Present acknowledgement.
    private static final int MENU_PULSE = 0x40000000, MENU_CANCEL = 0x20000000;
    private static final float SLOP_DP = 16;
    private final GameActivity activity;
    private boolean driving, paused;
    private int nativeScene = -1, pointer = -1;
    private float downX, downY;
    private boolean moved;
    private final boolean[] heldKeys = new boolean[256];

    TouchMenuController(GameActivity activity) { this.activity = activity; }

    private static int mask(int vk) {
        switch (vk) {
            case 38: return 1; case 40: return 2; case 37: return 4; case 39: return 8;
            case 13: return 0x1000; case 27: return 0x2000;
            case 32: return 0x4000; case 9: return 0x8000; default: return 0;
        }
    }
    private void pulse(int vk) {
        // PC prompts use keyboard bindings; simultaneous pad buttons can select a different action.
        int mask = !driving || paused ? 0 : mask(vk);
        // B is Power Play 2 during a race; pause uses Start until the menu is active.
        if (vk == 27 && driving && !paused) mask = 0x10;
        if (vk == 27) GameActivity.nativeGamepad(MENU_CANCEL, false);
        android.util.Log.i("SplitSecond", "[touchmenu] key=" + vk);
        GameActivity.nativeGamepad(MENU_PULSE | (vk << 16) | mask, true);
    }
    void heldKey(int vk, boolean down) { heldKeys[vk] = down; GameActivity.nativeKey(vk, down); }

    boolean menuLayout() { return !(driving && !paused && !awaitingRaceStart()); }
    private void forward(int action, MotionEvent e, int index) {
        GameActivity.nativeUiTouch(action, activity.pointerX(e.getX(index)), activity.pointerY(e.getY(index)), (int) e.getEventTime());
    }
    boolean handleMotion(MotionEvent e) {
        int action = e.getActionMasked();
        if (action == MotionEvent.ACTION_CANCEL) { cancelGesture(); return true; }
        if (!menuLayout()) return false;
        if (action == MotionEvent.ACTION_DOWN) {
            pointer = e.getPointerId(0); downX = e.getX(0); downY = e.getY(0); moved = false;
            forward(DOWN, e, 0);
            return true;
        }
        int index = pointer < 0 ? -1 : e.findPointerIndex(pointer);
        if (index < 0) return true;
        if (Math.hypot(e.getX(index) - downX, e.getY(index) - downY) > SLOP_DP * activity.getResources().getDisplayMetrics().density) moved = true;
        if (action == MotionEvent.ACTION_MOVE) forward(MOVE, e, index);
        else if (action == MotionEvent.ACTION_UP || action == MotionEvent.ACTION_POINTER_UP && e.getActionIndex() == index) {
            forward(UP, e, index);
            pointer = -1;
            // The films before the menus and "Press Enter to start" read the key itself, not the menu buttons.
            if (!moved && !activity.menusStarted()) pulse(13);
        }
        return true;
    }
    void cancelGesture() {
        if (pointer >= 0) { pointer = -1; GameActivity.nativeUiTouch(CANCEL, 0, 0, 0); }
        GameActivity.nativeGamepad(MENU_CANCEL, false);
        for (int vk = 0; vk < 256; vk++) if (heldKeys[vk]) { heldKeys[vk] = false; GameActivity.nativeKey(vk, false); }
    }
    void syncNativeScene() { applyNativeScene(GameActivity.nativeTouchScene()); }
    void applyNativeScene(int scene) {
        if (scene < 0) return;
        if (scene != nativeScene) cancelGesture();
        nativeScene = scene;
        driving = scene == 9 || scene == 7;
        paused = scene == 7;
    }
    void onBack() {
        cancelGesture();
        if ((GameActivity.nativeUiState() & 4) != 0) GameActivity.nativeUiTouch(BACK, 0, 0, 0);
        else pulse(27);
    }
    void skipCinematic() { pulse(13); }
    int scene() { return driving ? (paused ? 7 : 9) : 0; }
    boolean isCinematic() { return false; }
    boolean isEditor() { return false; }
    boolean isOptions() { return false; }
    boolean inGame() { return driving; }
    boolean isPaused() { return paused; }
    boolean awaitingRaceStart() { return driving && !paused && (GameActivity.nativeUiState() & 8) != 0; }
    int selection() { return 0; }
}
