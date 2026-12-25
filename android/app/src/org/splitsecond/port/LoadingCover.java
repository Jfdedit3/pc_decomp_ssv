package org.splitsecond.port;

import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.RadialGradient;
import android.graphics.Shader;
import android.graphics.drawable.Drawable;
import android.os.SystemClock;
import android.view.View;

/** The picture between "Play" and the first screen of the game: the launcher's artwork and a moving bar. */
final class LoadingCover extends View {
    private final Paint paint = new Paint(Paint.ANTI_ALIAS_FLAG), ground = new Paint();
    private final Drawable art;
    private final String caption;

    LoadingCover(Context context, String caption) {
        super(context); this.caption = caption;
        int id = getResources().getIdentifier("ic_launcher_foreground", "drawable", context.getPackageName());
        art = id == 0 ? null : context.getDrawable(id);
        setClickable(false);
    }
    @Override protected void onSizeChanged(int w, int h, int oldw, int oldh) {
        ground.setShader(new RadialGradient(w / 2f, h * .42f, Math.max(1, Math.max(w, h) * .62f),
            new int[]{0xFF351710, 0xFF1B0F0E, 0xFF0B0F14}, new float[]{0, .45f, 1}, Shader.TileMode.CLAMP));
    }
    @Override protected void onDraw(Canvas canvas) {
        int w = getWidth(), h = getHeight();
        canvas.drawRect(0, 0, w, h, ground);
        if (art != null) {
            int size = Math.round(h * 1.05f), left = (w - size) / 2, top = Math.round(h * .40f) - size / 2;
            art.setBounds(left, top, left + size, top + size); art.draw(canvas);
        }
        paint.setTextSize(h * .042f); paint.setTextAlign(Paint.Align.CENTER); paint.setColor(0xFFF2F4F7);
        canvas.drawText(caption, w / 2f, h * .84f, paint);
        float width = h * .56f, left = (w - width) / 2, y = h * .885f, thick = h * .008f;
        float at = SystemClock.uptimeMillis() % 1600 / 1600f, from = left + width * Math.max(0, at * 1.35f - .35f), to = left + width * Math.min(1, at * 1.35f);
        paint.setColor(0x40FFFFFF); canvas.drawRect(left, y, left + width, y + thick, paint);
        paint.setColor(0xFFF08048); canvas.drawRect(from, y, to, y + thick, paint);
        postInvalidateDelayed(33);
    }
}
