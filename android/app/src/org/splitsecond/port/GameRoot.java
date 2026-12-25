package org.splitsecond.port;

import android.content.Context;
import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.graphics.Region;
import android.os.SystemClock;
import android.view.View;
import android.widget.FrameLayout;

/** The game surface and every view above it. While a race runs the renderer draws a picture of those views itself,
 *  together with its frame (d3d9_gl.c, overlay_draw), and this window reports itself as fully transparent: the system
 *  then has one layer to compose instead of two. On devices that compose on the GPU (e-ink tablets do, always) the
 *  second full-screen layer cost 5.6 ms of GPU time in every frame. The views stay in place and keep the touch input. */
final class GameRoot extends FrameLayout {
    private static final int FADE_MS = 400;
    private static final int MIN_INTERVAL_MS = 50;   /* a dragged steering control changes the picture on every touch event */
    private View surface;
    private Bitmap image;
    private boolean wanted, empty, arriving, scheduled, capturing, unsupported;
    private long lastCapture;

    GameRoot(Context context) { super(context); }
    void setSurface(View view) { surface = view; }

    private final Runnable capture = new Runnable() { @Override public void run() {
        scheduled = false;
        int width = getWidth(), height = getHeight();
        if (!wanted || width <= 0 || height <= 0) return;
        if (image == null || image.getWidth() != width || image.getHeight() != height)
            image = Bitmap.createBitmap(width, height, Bitmap.Config.ARGB_8888);
        else image.eraseColor(0);
        Canvas canvas = new Canvas(image);
        capturing = true;
        for (int i = 0; i < getChildCount(); ++i) {
            View child = getChildAt(i);
            if (child == surface || child.getVisibility() != VISIBLE || child.getAlpha() <= 0) continue;
            int save = canvas.save();
            canvas.translate(child.getX(), child.getY());
            child.draw(canvas);
            canvas.restoreToCount(save);
        }
        capturing = false;
        lastCapture = SystemClock.uptimeMillis();
        if (!GameActivity.nativeOverlayImage(image, arriving ? FADE_MS : 0)) { unsupported = true; setRendererControls(false, false); }
        else if (!empty) post(handOver);
    } };

    /* The window gives up its picture only after a game frame has shown the same one. */
    private final Runnable handOver = new Runnable() { @Override public void run() {
        if (!wanted || empty) return;
        if (GameActivity.nativeOverlayShown()) { arriving = false; setEmpty(true); } else postDelayed(this, 20);
    } };

    private final Runnable release = () -> { if (!wanted) { GameActivity.nativeOverlayImage(null, 0); image = null; } };

    /** On while the game presents frames and nothing but the controls lies above it. fade: the controls have just come
     *  back (a race starts, the pause menu closes); they work at once and grow visible within FADE_MS. */
    void setRendererControls(boolean on, boolean fade) {
        if (on && unsupported) {
            if (fade) for (int i = 0; i < getChildCount(); ++i) {
                View child = getChildAt(i);
                if (child == surface || child.getVisibility() != VISIBLE) continue;
                child.setAlpha(0);
                child.animate().alpha(1).setDuration(FADE_MS);
            }
            return;
        }
        if (on == wanted) return;
        wanted = on;
        arriving = on && fade;   /* this window shows nothing of them until the renderer has them */
        if (on) { removeCallbacks(release); if (arriving) GameActivity.nativeOverlayImage(null, 0); invalidate(); schedule(); return; }
        invalidate();
        setEmpty(false);
        postDelayed(release, 50);   /* after this window has drawn the controls again */
    }

    private void setEmpty(boolean value) {
        if (empty == value) return;
        empty = value;
        requestLayout();   /* the transparent region is collected after a layout only */
        invalidate();
        if (!value) for (int i = 0; i < getChildCount(); ++i) getChildAt(i).invalidate();
    }

    private void schedule() {
        if (!wanted || scheduled) return;
        scheduled = true;
        postDelayed(capture, Math.max(0, lastCapture + MIN_INTERVAL_MS - SystemClock.uptimeMillis()));
    }

    @Override public void onDescendantInvalidated(View child, View target) {
        if (wanted && child != surface && !capturing) schedule();
        if (!empty || child == surface) super.onDescendantInvalidated(child, target);
    }

    @Override protected void onLayout(boolean changed, int left, int top, int right, int bottom) {
        super.onLayout(changed, left, top, right, bottom);
        schedule();
    }

    @Override protected void dispatchDraw(Canvas canvas) {
        if ((empty || arriving) && surface != null) drawChild(canvas, surface, getDrawingTime());
        else super.dispatchDraw(canvas);
    }

    @Override public boolean gatherTransparentRegion(Region region) {
        if (!empty || region == null) return super.gatherTransparentRegion(region);
        int[] at = new int[2];
        getLocationInWindow(at);
        region.op(at[0], at[1], at[0] + getWidth(), at[1] + getHeight(), Region.Op.UNION);
        return false;
    }
}
