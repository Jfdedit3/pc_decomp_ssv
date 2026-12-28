package org.splitsecond.port;

import android.graphics.Canvas;
import android.graphics.DashPathEffect;
import android.graphics.Paint;
import android.graphics.Path;
import android.graphics.RectF;

/** The zones of the immersive layout, drawn for the first races with it: the same numbers as the fingers use
 *  (ImmersiveTouch). Only a picture; touches go through it. */
final class ImmersiveHint {
    private final GameActivity activity;
    private final Paint fill = new Paint(Paint.ANTI_ALIAS_FLAG), line = new Paint(Paint.ANTI_ALIAS_FLAG), text = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final RectF area = new RectF();
    private final Path path = new Path();
    private float alpha;

    ImmersiveHint(GameActivity activity) {
        this.activity = activity;
        fill.setStyle(Paint.Style.FILL);
        line.setStyle(Paint.Style.STROKE);
        text.setTextAlign(Paint.Align.CENTER);
        text.setTypeface(android.graphics.Typeface.DEFAULT_BOLD);
    }
    private int color(int rgb, float strength) { return Math.round(255 * strength * alpha) << 24 | rgb; }

    private void write(Canvas canvas, String words, float x, float y, float size, float room, int rgb) {
        text.setTextSize(size);
        float width = text.measureText(words);
        if (width > room) text.setTextSize(size * room / width);
        text.setColor(color(rgb, 1));
        text.setShadowLayer(size * .22f, 0, size * .05f, color(0, .9f));
        canvas.drawText(words, x, y, text);
        text.clearShadowLayer();
    }
    private void zone(Canvas canvas, float left, float top, float right, float bottom, float gap, int rgb, float strength) {
        area.set(left + gap, top + gap, right - gap, bottom - gap);
        fill.setColor(color(rgb, strength));
        canvas.drawRoundRect(area, gap * 4, gap * 4, fill);
        line.setStrokeWidth(gap * .5f);
        line.setPathEffect(new DashPathEffect(new float[] {gap * 3, gap * 2}, 0));
        line.setColor(color(0xFFFFFF, .75f));
        canvas.drawRoundRect(area, gap * 4, gap * 4, line);
        line.setPathEffect(null);
    }
    private void arrow(Canvas canvas, float x, float y, float size, int side) {
        path.reset();
        path.moveTo(x + side * size * .5f, y);
        path.lineTo(x - side * size * .35f, y - size * .55f);
        path.lineTo(x - side * size * .35f, y + size * .55f);
        path.close();
        fill.setColor(color(0xFFFFFF, .9f));
        canvas.drawPath(path, fill);
    }
    /** A phone turned to one side, with the way it turns. */
    private void phone(Canvas canvas, float x, float y, float size, int side) {
        int save = canvas.save();
        canvas.rotate(side * 20, x, y);
        line.setStrokeWidth(size * .06f);
        line.setColor(color(0xFFFFFF, .95f));
        area.set(x - size, y - size * .48f, x + size, y + size * .48f);
        fill.setColor(color(0, .35f));
        canvas.drawRoundRect(area, size * .16f, size * .16f, fill);
        canvas.drawRoundRect(area, size * .16f, size * .16f, line);
        canvas.restoreToCount(save);
        float r = size * 1.3f, end = side > 0 ? 345 : 195;
        area.set(x - r, y - r, x + r, y + r);
        canvas.drawArc(area, side > 0 ? 290 : 250, side * 55, false, line);
        float ex = x + r * (float) Math.cos(Math.toRadians(end)), ey = y + r * (float) Math.sin(Math.toRadians(end)), a = size * .2f;
        save = canvas.save();
        canvas.rotate(side * 75, ex, ey);
        path.reset(); path.moveTo(ex + side * a, ey); path.lineTo(ex - side * a * .7f, ey - a * .9f); path.lineTo(ex - side * a * .7f, ey + a * .9f); path.close();
        fill.setColor(color(0xFFFFFF, .95f));
        canvas.drawPath(path, fill);
        canvas.restoreToCount(save);
    }

    void draw(Canvas canvas, ImmersiveTouch zones, float strength, int safeLeft, int safeTop, int safeRight, int safeBottom) {
        alpha = strength;
        float w = zones.width, h = zones.height, side = zones.sideWidth(), corner = zones.cornerWidth(), top = zones.cornerHeight();
        float gap = Math.max(2, zones.density * 3), big = h * .062f, small = h * .042f;
        float left = Math.max(safeLeft, 0), right = w - Math.max(safeRight, 0), middle = w * .5f, room = w - 2 * side - gap * 8;
        /* the brake */
        if (zones.edges) zone(canvas, side, 0, w - side, h, gap, 0xE83228, .2f); else zone(canvas, 0, 0, w, h, gap, 0xE83228, .2f);
        write(canvas, activity.tr("BRAKE", "ТОРМОЗ"), middle, h * .48f, big * 1.35f, room, 0xFFFFFF);
        write(canvas, zones.edges ? activity.tr("hold the middle of the screen", "удерживайте центр экрана") :
            activity.tr("touch anywhere", "касание в любом месте"), middle, h * .48f + small * 1.5f, small, room, 0xFFFFFF);
        if (activity.drivingControls.driftOnTap()) write(canvas,
            activity.tr("Tap while steering: drift", "В повороте: касание для дрифта"), middle, h * .48f + small * 3, small, room, 0xFFFFFF);
        write(canvas, activity.tr("The gas is always on", "Газ нажат всегда"), middle, h * .11f, small, room, 0xFFFFFF);
        write(canvas, activity.tr("POWER PLAY", "ВЫБРОС СИЛЫ"), middle, h * .86f, small * 1.1f, room, 0x42EFEB);
        write(canvas, activity.tr("tap an icon (rival, route) or the bar under your car", "коснитесь значка (соперник, трасса) или полосы под машиной"),
            middle, h * .86f + small * 1.25f, small, room, 0xFFFFFF);
        /* the steering */
        for (int s = -1; s <= 1; s += 2) {
            float from = s < 0 ? 0 : w - side, x = s < 0 ? (left + side) * .5f : (w - side + right) * .5f, y = h * .56f, inner = side - gap * 6 - (s < 0 ? left : w - right);
            if (zones.edges) {
                zone(canvas, from, top, from + side, h, gap, 0x1CAFD8, .2f);
                arrow(canvas, x, y, h * .13f, s);
                write(canvas, s < 0 ? activity.tr("LEFT", "ВЛЕВО") : activity.tr("RIGHT", "ВПРАВО"), x, y + h * .17f, big, inner, 0xFFFFFF);
                write(canvas, activity.tr("tap or hold", "касание или удержание"), x, y + h * .17f + small * 1.4f, small, inner, 0xFFFFFF);
            } else {
                phone(canvas, x, y - h * .02f, h * .09f, s);
                write(canvas, s < 0 ? activity.tr("LEFT", "ВЛЕВО") : activity.tr("RIGHT", "ВПРАВО"), x, y + h * .17f, big, inner, 0xFFFFFF);
                write(canvas, activity.tr("tilt the phone", "наклоните телефон"), x, y + h * .17f + small * 1.4f, small, inner, 0xFFFFFF);
            }
        }
        /* the corners */
        float dark = zones.edges ? .25f : .6f;   /* inside the zone of the brake they have to stand out */
        zone(canvas, 0, 0, corner, top, gap, 0, dark);
        zone(canvas, w - corner, 0, w, top, gap, 0, dark);
        float px = (left + corner) * .5f, vx = (w - corner + right) * .5f, wide = corner - gap * 5 - left, wideRight = corner - gap * 5 - (w - right);
        write(canvas, activity.tr("PAUSE", "ПАУЗА"), px, top * .5f, small * 1.1f, wide, 0xFFFFFF);
        write(canvas, activity.tr("tap or Back", "касание или «Назад»"), px, top * .5f + small * 1.2f, small * .85f, wide, 0xFFFFFF);
        write(canvas, activity.tr("VIEW", "ВИД"), vx, top * .5f, small * 1.1f, wideRight, 0xFFFFFF);
        write(canvas, activity.tr("hold: rear view", "держать: назад"), vx, top * .5f + small * 1.2f, small * .85f, wideRight, 0xFFFFFF);
    }

    /** The message of the first race of all: two lines in the middle, between the corners. */
    void first(Canvas canvas, float strength, float w, float h, float density) {
        alpha = strength;
        String words = activity.tr("You can change the layout of the controls in the pause: Controls",
            "Раскладку управления можно поменять в паузе: «Управление»");
        int cut = words.indexOf(' ', words.length() / 2 - 4);
        String[] lines = cut < 0 ? new String[] {words} : new String[] {words.substring(0, cut), words.substring(cut + 1)};
        float size = h * .046f, pad = size * .6f, step = size * 1.25f, y = h * .23f, room = w * .4f - pad * 2, width = 0;
        text.setTextSize(size);
        for (String line : lines) width = Math.max(width, Math.min(room, text.measureText(line)));
        area.set(w * .5f - width * .5f - pad, y - size - pad * .5f, w * .5f + width * .5f + pad, y + step * (lines.length - 1) + pad * .8f);
        fill.setColor(color(0x101014, .85f));
        canvas.drawRoundRect(area, pad * .6f, pad * .6f, fill);
        line.setStrokeWidth(Math.max(2, density * 1.5f));
        line.setColor(color(0xE83228, 1));
        canvas.drawRoundRect(area, pad * .6f, pad * .6f, line);
        for (int i = 0; i < lines.length; ++i) write(canvas, lines[i], w * .5f, y + step * i, size, room, 0xFFFFFF);
    }
}
