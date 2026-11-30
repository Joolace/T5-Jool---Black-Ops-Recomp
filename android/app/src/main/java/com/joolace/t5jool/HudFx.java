package com.joolace.t5jool;

import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.Paint;
import android.graphics.RadialGradient;
import android.graphics.RectF;
import android.graphics.Shader;
import android.graphics.SweepGradient;

/**
 * T5Jool 0.15: the drawing pieces the splash and loading screens share with the launcher and the website's
 * "tactical HUD" look: the dark grid with a red glow, a scan line, corner brackets drawn in, and a radar sweep.
 */
final class HudFx {
    static final int ACCENT = Color.rgb(226, 36, 30);
    static final int ACCENT2 = Color.rgb(255, 90, 71);
    static final int TEXT = Color.rgb(233, 230, 226);
    static final int DIM = Color.rgb(169, 162, 156);
    static final int MUTED = Color.rgb(140, 132, 126);
    static final int GREEN = Color.rgb(87, 217, 119);

    private HudFx() { }

    static int alpha(int color, float a) {
        return Color.argb(Math.max(0, Math.min(255, (int) (Color.alpha(color) * a))), Color.red(color), Color.green(color),
            Color.blue(color));
    }

    /** near-black background, a grid every 40 dp, a red glow that breathes, a scan line moving down */
    static void background(Canvas c, Paint p, int w, int h, float u, float t, float a) {
        p.setShader(null);
        p.setStyle(Paint.Style.FILL);
        p.setColor(Color.argb((int) (255 * a), 7, 8, 10));
        c.drawRect(0, 0, w, h, p);
        p.setColor(Color.argb((int) (14 * a), 255, 255, 255));
        p.setStrokeWidth(Math.max(1f, u));
        float step = 40 * u * 1.5f;
        for (float x = 0; x < w; x += step)
            c.drawLine(x, 0, x, h, p);
        for (float y = 0; y < h; y += step)
            c.drawLine(0, y, w, y, p);
        float pulse = 0.8f + 0.2f * (float) Math.sin(t * 2.4);
        p.setShader(new RadialGradient(w / 2f, h * 0.45f, Math.max(w, h) * 0.55f,
            Color.argb((int) (85 * pulse * a), 160, 22, 18), Color.TRANSPARENT, Shader.TileMode.CLAMP));
        c.drawRect(0, 0, w, h, p);
        // scan line: a soft red band every 3.5 s
        float sy = ((t % 3.5f) / 3.5f) * (h + 200 * u) - 100 * u;
        p.setShader(new android.graphics.LinearGradient(0, sy - 60 * u, 0, sy + 60 * u,
            new int[] { Color.TRANSPARENT, Color.argb((int) (26 * a), 255, 90, 71), Color.TRANSPARENT }, null,
            Shader.TileMode.CLAMP));
        c.drawRect(0, sy - 60 * u, w, sy + 60 * u, p);
        p.setShader(null);
    }

    /** four corner brackets around r, each growing to its full length as k goes 0 to 1 */
    static void brackets(Canvas c, Paint p, RectF r, float len, float stroke, float k, int color) {
        if (k <= 0)
            return;
        p.setShader(null);
        p.setStyle(Paint.Style.FILL);
        p.setColor(color);
        float l = len * Math.min(1f, k);
        c.drawRect(r.left, r.top, r.left + l, r.top + stroke, p);
        c.drawRect(r.left, r.top, r.left + stroke, r.top + l, p);
        c.drawRect(r.right - l, r.top, r.right, r.top + stroke, p);
        c.drawRect(r.right - stroke, r.top, r.right, r.top + l, p);
        c.drawRect(r.left, r.bottom - stroke, r.left + l, r.bottom, p);
        c.drawRect(r.left, r.bottom - l, r.left + stroke, r.bottom, p);
        c.drawRect(r.right - l, r.bottom - stroke, r.right, r.bottom, p);
        c.drawRect(r.right - stroke, r.bottom - l, r.right, r.bottom, p);
    }

    /** a radar: two faint rings and a turning wedge */
    static void radar(Canvas c, Paint p, float cx, float cy, float r, float t, float a) {
        p.setShader(null);
        p.setStyle(Paint.Style.STROKE);
        p.setStrokeWidth(Math.max(1f, r / 110f));
        p.setColor(Color.argb((int) (70 * a), 226, 36, 30));
        c.drawCircle(cx, cy, r, p);
        p.setColor(Color.argb((int) (45 * a), 226, 36, 30));
        c.drawCircle(cx, cy, r * 0.58f, p);
        p.setStyle(Paint.Style.FILL);
        SweepGradient sweep = new SweepGradient(cx, cy, new int[] { Color.argb((int) (90 * a), 255, 90, 71), Color.TRANSPARENT,
            Color.TRANSPARENT }, new float[] { 0f, 0.22f, 1f });
        android.graphics.Matrix m = new android.graphics.Matrix();
        m.setRotate((t * 110f) % 360f, cx, cy);
        sweep.setLocalMatrix(m);
        p.setShader(sweep);
        c.drawCircle(cx, cy, r, p);
        p.setShader(null);
    }

    static float clamp01(float x) {
        return x < 0 ? 0 : x > 1 ? 1 : x;
    }

    static float easeOut(float x) {
        float y = 1 - clamp01(x);
        return 1 - y * y * y;
    }

    static float backOut(float x) {
        final float k = 1.70158f;
        float y = clamp01(x) - 1;
        return 1 + (k + 1) * y * y * y + k * y * y;
    }
}
