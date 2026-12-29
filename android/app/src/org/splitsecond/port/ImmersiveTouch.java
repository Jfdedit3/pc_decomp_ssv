package org.splitsecond.port;

/** The fingers of the immersive layout: the screen has zones instead of buttons. Pixels and milliseconds in, meaning out;
 *  no Android classes, so android/app/ImmersiveCheck.java can test it.
 *
 *  A finger that goes down on one of the game's icons or on the power bar, while that power play can be set off, is the
 *  power play and nothing else. Any other finger belongs to the zone it went down in: the two upper corners are pause and
 *  view; steering by tilting leaves all the rest to the brake, steering by the edges only the middle. */
final class ImmersiveTouch {
    static final int LEVEL1 = 1, LEVEL2 = 2, PAUSE = 4, VIEW = 8;
    private static final int NONE = 0, BRAKE = 1, SIDE = 2, CORNER_PAUSE = 3, CORNER_VIEW = 4;
    /** nativeRaceState: all HUD markers, both bar halves, driver, five replay fields and the active HUD. */
    static final int ICONS = 12, ICON = 1, BAR = ICON + ICONS * 5, DRIVER = BAR + 8;
    static final int OFFER = DRIVER + 1, ONSLAUGHT = OFFER + 5, STATE = ONSLAUGHT + 1;
    /** Longer than this the pause corner was a resting hand. */
    private static final int TAP_MS = 700;
    private static final int FINGERS = 10;

    float width, height, density = 1;
    boolean edges;
    int longPress = 500;
    private final int[] id = new int[FINGERS], zone = new int[FINGERS], side = new int[FINGERS];
    private final long[] since = new long[FINGERS];
    private final boolean[] inside = new boolean[FINGERS];
    private int count;

    void place(float width, float height, float density, boolean edges) {
        this.width = width; this.height = height; this.density = density; this.edges = edges;
        clear();
    }
    void clear() { count = 0; }

    /** Width of a side: 30 % of the screen, on a large one no more than a thumb reaches. */
    float sideWidth() { return Math.min(width * .3f, 280 * density); }
    /** Smaller than those of the classic layout, so that a thumb which steers or brakes at the side has the room. */
    float cornerWidth() { return Math.min(sideWidth(), Math.max(width * .16f, 96 * density)); }
    float cornerHeight() { return Math.max(height * .24f, 64 * density); }

    private int zoneAt(float x, float y) {
        float corner = cornerWidth();
        if (y < cornerHeight() && x < corner) return CORNER_PAUSE;
        if (y < cornerHeight() && x >= width - corner) return CORNER_VIEW;
        return edges && (x < sideWidth() || x >= width - sideWidth()) ? SIDE : BRAKE;
    }

    /** The level of the power play under the finger, or 0. ready: the levels a press would set off now. An icon counts one
     *  and a half times as large, everything at least as large as a finger (48 dp). Of two the nearer one wins. A
     *  two-coloured icon stands for both levels: the stronger one that is ready. */
    static int powerAt(float x, float y, float[] state, int ready, float width, float height, float density) {
        float nearest = 1.0001f, finger = 24 * density;
        int level = 0;
        for (int i = 0; i < Math.min(ICONS, (int) state[0]); ++i) {
            int at = ICON + i * 5, levels = (int) state[at] & ready;
            float far = distance(x, y, state[at + 1] * width, state[at + 2] * height,
                Math.max(finger, state[at + 3] * width * 1.5f), Math.max(finger, state[at + 4] * height * 1.5f));
            if (levels == 0 || far >= nearest) continue;
            nearest = far; level = (levels & LEVEL2) != 0 ? LEVEL2 : LEVEL1;
        }
        return level != 0 ? level : barAt(x, y, state, ready, width, height, density);
    }

    static int barAt(float x, float y, float[] state, int ready, float width, float height, float density) {
        float nearest = 1.0001f, finger = 24 * density;
        int level = 0;
        // The entire dial is one counterattack target. Keep the two charge
        // levels selectable when both are available, even in bumper view.
        boolean counter = state[ONSLAUGHT] != 0 && ready != 0;
        for (int i = 0; i < 2; ++i) {
            int at = BAR + i * 4;
            int cost = 1 << i;
            if (state[at + 2] <= 0 || (!counter && (ready & cost) == 0)) continue;
            float halfY = state[at + 3] * height;
            float far = distance(x, y, state[at] * width, state[at + 1] * height,
                Math.max(finger, state[at + 2] * width + 6 * density), Math.max(finger, halfY + 6 * density));
            if (far < nearest) { nearest = far; level = (ready & cost) != 0 ? cost : ready; }
        }
        return level;
    }
    private static float distance(float x, float y, float cx, float cy, float halfX, float halfY) {
        return Math.max(Math.abs(x - cx) / halfX, Math.abs(y - cy) / halfY);
    }

    private int find(int finger) {
        for (int i = 0; i < count; ++i) if (id[i] == finger) return i;
        return -1;
    }
    private void drop(int at) {
        --count;
        for (int i = at; i < count; ++i) {
            id[i] = id[i + 1]; zone[i] = zone[i + 1]; side[i] = side[i + 1]; since[i] = since[i + 1]; inside[i] = inside[i + 1];
        }
    }

    /** Returns the level of the power play that this touch sets off, or 0. */
    int down(int finger, float x, float y, long now, float[] state, int ready) {
        int old = find(finger);
        if (old >= 0) drop(old);
        int level = powerAt(x, y, state, ready, width, height, density);
        if (count == FINGERS) return level;
        id[count] = finger;
        zone[count] = level != 0 ? NONE : zoneAt(x, y);
        side[count] = x < width * .5f ? -1 : 1;
        since[count] = now;
        inside[count] = true;
        ++count;
        return level;
    }

    void move(int finger, float x, float y) {
        int i = find(finger);
        if (i < 0) return;
        /* A thumb that slides to the other side steers there; in the middle it goes on as before. */
        if (zone[i] == SIDE) { if (x < sideWidth()) side[i] = -1; else if (x >= width - sideWidth()) side[i] = 1; }
        else if (zone[i] == CORNER_PAUSE) inside[i] = x < cornerWidth() && y < cornerHeight();
        else if (zone[i] == CORNER_VIEW) inside[i] = x >= width - cornerWidth() && y < cornerHeight();
    }

    /** Returns PAUSE or VIEW for a tap in a corner, else 0. */
    int up(int finger, long now) {
        int i = find(finger);
        if (i < 0) return 0;
        long held = now - since[i];
        int event = !inside[i] ? 0 : zone[i] == CORNER_PAUSE && held <= TAP_MS ? PAUSE :
            zone[i] == CORNER_VIEW && held < longPress ? VIEW : 0;
        drop(i);
        return event;
    }

    boolean has(int finger) { return find(finger) >= 0; }
    boolean brake() {
        for (int i = 0; i < count; ++i) if (zone[i] == BRAKE) return true;
        return false;
    }
    /** -1 left, 1 right: of two thumbs the one that came last counts, so a change of side has no gap. */
    int steer() {
        for (int i = count - 1; i >= 0; --i) if (zone[i] == SIDE) return side[i];
        return 0;
    }
    boolean cornerHeld() {
        for (int i = 0; i < count; ++i) if (zone[i] == CORNER_VIEW) return true;
        return false;
    }
    boolean lookBack(long now) {
        for (int i = 0; i < count; ++i) if (zone[i] == CORNER_VIEW && now - since[i] >= longPress) return true;
        return false;
    }
}
