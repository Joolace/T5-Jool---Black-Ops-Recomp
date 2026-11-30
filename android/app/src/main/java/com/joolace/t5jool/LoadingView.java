package com.joolace.t5jool;

import android.animation.ValueAnimator;
import android.content.Context;
import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.Paint;
import android.graphics.RectF;
import android.graphics.Typeface;
import android.view.MotionEvent;
import android.view.View;
import android.view.ViewGroup;
import android.view.animation.LinearInterpolator;

/**
 * Loading screen (0.15, the launcher's "tactical HUD" look): covers the black while the game restarts in a new
 * process (next map, a loaded save: memory freed) and while the engine starts. The T5 logo in its corner brackets
 * with a radar sweep, the map's name, a line saying what is happening, a scanning bar and corner readouts. Fades
 * out when the game draws its first frames (hide()).
 */
public class LoadingView extends View {
    private final Bitmap mLogo;
    private final String mTitle;
    private final String mSubtitle;
    private final String mCode;
    private final Paint mPaint = new Paint(Paint.ANTI_ALIAS_FLAG | Paint.FILTER_BITMAP_FLAG);
    private final Paint mText = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Typeface mHead = Typeface.create("sans-serif-condensed", Typeface.BOLD);
    private final ValueAnimator mAnim;
    private final long mStart = System.currentTimeMillis();
    private long mFadeStart = 0;

    public LoadingView(Context ctx, String title, String subtitle, String code) {
        super(ctx);
        mLogo = BitmapFactory.decodeResource(ctx.getResources(), R.drawable.logo_t5);
        mTitle = title;
        mSubtitle = subtitle;
        mCode = code;
        setBackgroundColor(Color.TRANSPARENT);
        mAnim = ValueAnimator.ofFloat(0f, 1f);
        mAnim.setDuration(1000);
        mAnim.setRepeatCount(ValueAnimator.INFINITE);
        mAnim.setInterpolator(new LinearInterpolator());
        mAnim.addUpdateListener(a -> invalidate());
    }

    /** Over all of the activity's content. */
    public static LoadingView show(android.app.Activity a, String cmd, boolean relaunch) {
        LoadingView v = new LoadingView(a, titleFor(cmd), subtitleFor(cmd, relaunch), codeFor(cmd, relaunch));
        ViewGroup root = (ViewGroup) a.getWindow().getDecorView();
        root.addView(v, new ViewGroup.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));
        v.mAnim.start();
        return v;
    }

    /** Fade out and go (from any thread). */
    public void hide() {
        post(() -> {
            if (mFadeStart == 0)
                mFadeStart = System.currentTimeMillis();
            // The fade advances in onDraw, which only the animator asks for. With animations off (battery saver,
            // "Remove animations", animator scale 0) the animator never ticks and the logo stayed over the game:
            // keep drawing by hand, and remove the view on a timer whatever happens.
            invalidate();
            postDelayed(this::invalidate, 100);
            postDelayed(this::invalidate, 250);
            postDelayed(this::remove, 500);
        });
    }

    private void remove() {
        mAnim.cancel();
        ViewGroup parent = (ViewGroup) getParent();
        if (parent != null)
            parent.removeView(this);
    }

    // touches reach the game only once the screen is gone
    @Override
    public boolean onTouchEvent(MotionEvent e) {
        return mFadeStart == 0;
    }

    /** "set systemlink 0;set t5save_continue 1;map zombie_theater" -> "Kino der Toten" */
    static String titleFor(String cmd) {
        String map = argAfter(cmd, "map");
        if (map == null)
            map = argAfter(cmd, "devmap");
        if (map != null)
            return mapTitle(map);
        if (cmd != null && cmd.contains("connect "))
            return "Joining the game";
        return "Black Ops Recomp";
    }

    static String subtitleFor(String cmd, boolean relaunch) {
        if (cmd != null && cmd.contains("t5save_continue 1"))
            return "Loading your saved game";
        if (cmd != null && cmd.contains("connect "))
            return relaunch ? "Restarting with free memory, then connecting" : "Connecting";
        if (relaunch)
            return "Restarting with free memory for the next map";
        return "Starting";
    }

    /** the top-left code: what kind of start this is */
    static String codeFor(String cmd, boolean relaunch) {
        if (cmd != null && cmd.contains("t5save_continue 1"))
            return "OP // RESUME";
        if (cmd != null && cmd.contains("connect "))
            return "OP // LINK";
        if (relaunch)
            return "OP // MEMORY FLUSH";
        return "OP // BOOT";
    }

    private static String argAfter(String cmd, String word) {
        if (cmd == null)
            return null;
        for (String part : cmd.split("[;\\n]")) {
            String[] t = part.trim().split("\\s+");
            if (t.length >= 2 && t[0].equals(word))
                return t[1];
        }
        return null;
    }

    static String mapTitle(String map) {
        switch (map) {
            case "zombie_theater": return "Kino der Toten";
            case "zombie_pentagon": return "\"Five\"";
            case "zombie_cosmodrome": return "Ascension";
            case "zombie_coast": return "Call of the Dead";
            case "zombie_temple": return "Shangri-La";
            case "zombie_moon": return "Moon";
            case "zombie_cod5_prototype": return "Nacht der Untoten";
            case "zombie_cod5_asylum": return "Verruckt";
            case "zombie_cod5_sumpf": return "Shi No Numa";
            case "zombie_cod5_factory": return "Der Riese";
            case "zombietron": return "Dead Ops Arcade";
            default: return map;
        }
    }

    @Override
    protected void onDraw(Canvas c) {
        final long now = System.currentTimeMillis();
        final float t = (now - mStart) / 1000f;
        float alpha = Math.min(1f, (now - mStart) / 250f); // comes in fast: covers the black at once
        if (mFadeStart != 0) {
            float f = (now - mFadeStart) / 400f;
            if (f >= 1f) {
                post(this::remove);
                return;
            }
            alpha *= 1f - f;
        }
        final int w = getWidth(), h = getHeight();
        final float u = Math.min(w, h) / 720f;

        HudFx.background(c, mPaint, w, h, u, t, alpha);

        // logo in brackets, radar behind, brackets "breathing" a little
        final float cx = w / 2f, cy = h * 0.40f;
        final float half = 105 * u * (1f + 0.02f * (float) Math.sin(t * 3));
        RectF frame = new RectF(cx - half, cy - half, cx + half, cy + half);
        HudFx.radar(c, mPaint, cx, cy, 82 * u, t, alpha);
        HudFx.brackets(c, mPaint, frame, 40 * u, 5 * u, 1f, HudFx.alpha(HudFx.ACCENT, alpha));
        if (mLogo != null) {
            float lh = 120 * u, lw = lh * mLogo.getWidth() / mLogo.getHeight();
            mPaint.setShader(null);
            mPaint.setAlpha((int) (255 * alpha));
            c.drawBitmap(mLogo, null, new RectF(cx - lw / 2, cy - lh / 2, cx + lw / 2, cy + lh / 2), mPaint);
            mPaint.setAlpha(255);
        }

        // map name, then what is happening, with typing dots
        mText.setTextAlign(Paint.Align.CENTER);
        mText.setTypeface(mHead);
        mText.setTextSize(46 * u);
        mText.setLetterSpacing(0.10f);
        mText.setColor(HudFx.alpha(HudFx.TEXT, alpha));
        float ty = cy + half + 76 * u;
        c.drawText(mTitle.toUpperCase(java.util.Locale.US), cx, ty, mText);
        mText.setTypeface(Typeface.MONOSPACE);
        mText.setTextSize(16 * u);
        mText.setLetterSpacing(0.14f);
        mText.setColor(HudFx.alpha(HudFx.DIM, alpha));
        int dots = (int) (t * 2.5f) % 4;
        c.drawText(mSubtitle.toUpperCase(java.util.Locale.US) + "...".substring(0, dots) + "   ".substring(0, 3 - dots),
            cx, ty + 36 * u, mText);

        // scanning bar: a red segment sweeping a grey track
        float bw = Math.min(w * 0.5f, 420 * u), bx = cx - bw / 2, byy = ty + 64 * u;
        mPaint.setShader(null);
        mPaint.setStyle(Paint.Style.FILL);
        mPaint.setColor(Color.argb((int) (40 * alpha), 255, 255, 255));
        c.drawRect(bx, byy, bx + bw, byy + 3 * u, mPaint);
        float pos = (float) (0.5 - 0.5 * Math.cos(t * 2.2));
        float seg = bw * 0.28f;
        mPaint.setColor(HudFx.alpha(HudFx.ACCENT, alpha));
        c.drawRect(bx + (bw - seg) * pos, byy, bx + (bw - seg) * pos + seg, byy + 3 * u, mPaint);

        // corner readouts
        mText.setTextSize(13 * u);
        mText.setLetterSpacing(0.18f);
        mText.setColor(HudFx.alpha(HudFx.MUTED, alpha));
        mText.setTextAlign(Paint.Align.LEFT);
        c.drawText(mCode, 36 * u, 46 * u, mText);
        mText.setTextAlign(Paint.Align.RIGHT);
        c.drawText("T5JOOL", w - 36 * u, 46 * u, mText);
        mText.setTextAlign(Paint.Align.LEFT);
        c.drawText(String.format(java.util.Locale.US, "T+%05.1fs", t), 36 * u, h - 34 * u, mText);
        // a status dot that blinks, bottom right
        mText.setTextAlign(Paint.Align.RIGHT);
        mText.setColor(HudFx.alpha(HudFx.MUTED, alpha));
        c.drawText("WORKING", w - 36 * u, h - 34 * u, mText);
        float dotX = w - 36 * u - mText.measureText("WORKING") - 14 * u;
        mPaint.setColor(HudFx.alpha(HudFx.GREEN, alpha * (((int) (t * 2)) % 2 == 0 ? 1f : 0.3f)));
        c.drawCircle(dotX, h - 39 * u, 4 * u, mPaint);
    }
}
