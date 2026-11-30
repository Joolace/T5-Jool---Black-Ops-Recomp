package com.joolace.t5jool;

import android.animation.ValueAnimator;
import android.content.Context;
import android.content.pm.PackageInfo;
import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.Paint;
import android.graphics.Rect;
import android.graphics.RectF;
import android.graphics.Typeface;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.View;
import android.view.ViewGroup;
import android.view.animation.LinearInterpolator;

/**
 * Launcher splash (0.15, the "tactical HUD" look of the launcher and the website): dark grid with a red glow,
 * corner brackets drawn in around the T5 logo with a radar sweep, the title with a short glitch, a typed subtitle,
 * boot lines with OK, and a progress bar; then a fade. A tap or a key skips it. Drawn here, no assets but logo_t5.
 */
public class SplashView extends View {
    private static final long DURATION = 2900;
    private static final String[] BOOT = { "> loading engine", "> vulkan / gles bridge", "> zones, shaders, input" };

    private final Bitmap mLogo;
    private final String mVersion;
    private final Paint mPaint = new Paint(Paint.ANTI_ALIAS_FLAG | Paint.FILTER_BITMAP_FLAG);
    private final Paint mText = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Typeface mHead = Typeface.create("sans-serif-condensed", Typeface.BOLD);
    private final ValueAnimator mAnim;
    private Runnable mOnDone;
    private boolean mDone;
    private float mT; // ms from the start

    public SplashView(Context ctx) {
        super(ctx);
        setFocusable(true);
        setFocusableInTouchMode(true);
        mLogo = BitmapFactory.decodeResource(ctx.getResources(), R.drawable.logo_t5);
        String v = "";
        try {
            PackageInfo pi = ctx.getPackageManager().getPackageInfo(ctx.getPackageName(), 0);
            v = pi.versionName;
        } catch (Exception ignored) {
        }
        mVersion = v;
        mAnim = ValueAnimator.ofFloat(0f, DURATION);
        mAnim.setDuration(DURATION);
        mAnim.setInterpolator(new LinearInterpolator());
        mAnim.addUpdateListener(a -> {
            mT = (float) a.getAnimatedValue();
            invalidate();
            if (mT >= DURATION)
                finish();
        });
    }

    /** Adds the splash over everything and starts it; onDone when it is gone. */
    public static void show(android.app.Activity a, Runnable onDone) {
        SplashView v = new SplashView(a);
        v.mOnDone = onDone;
        ViewGroup root = (ViewGroup) a.getWindow().getDecorView();
        root.addView(v, new ViewGroup.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));
        v.requestFocus();
        v.mAnim.start();
        // with animations off the animator jumps to its end at once: the splash then just goes away
        v.postDelayed(v::finish, DURATION + 1500);
    }

    private void finish() {
        if (mDone)
            return;
        mDone = true;
        mAnim.cancel();
        ViewGroup parent = (ViewGroup) getParent();
        if (parent != null)
            parent.removeView(this);
        if (mOnDone != null)
            mOnDone.run();
    }

    /** skip: straight to the final fade */
    private void skip() {
        if (mT < DURATION - 400)
            mAnim.setCurrentPlayTime(DURATION - 400);
    }

    @Override
    public boolean onTouchEvent(MotionEvent e) {
        if (e.getAction() == MotionEvent.ACTION_DOWN)
            skip();
        return true;
    }

    @Override
    public boolean onKeyDown(int keyCode, KeyEvent event) {
        skip();
        return true;
    }

    @Override
    public boolean dispatchKeyEvent(KeyEvent event) {
        if (event.getAction() == KeyEvent.ACTION_DOWN)
            skip();
        return true;
    }

    private float seg(float a, float b) {
        return HudFx.clamp01((mT - a) / (b - a));
    }

    @Override
    protected void onDraw(Canvas c) {
        final int w = getWidth(), h = getHeight();
        final float u = Math.min(w, h) / 720f;
        final float t = mT / 1000f;
        final float fade = 1f - seg(DURATION - 420, DURATION);

        HudFx.background(c, mPaint, w, h, u, t, fade);

        // logo in its frame: brackets draw in (250-750 ms), radar fades in, logo pops (450-1000 ms)
        final float cx = w / 2f, cy = h * 0.40f;
        final float half = 120 * u;
        RectF frame = new RectF(cx - half, cy - half, cx + half, cy + half);
        HudFx.radar(c, mPaint, cx, cy, half * 0.78f, t, seg(350, 900) * fade);
        HudFx.brackets(c, mPaint, frame, 46 * u, 5 * u, HudFx.easeOut(seg(250, 750)), HudFx.alpha(HudFx.ACCENT, fade));
        float lp = seg(450, 1000);
        if (lp > 0 && mLogo != null) {
            float s = 0.6f + 0.4f * HudFx.backOut(lp);
            float lh = 150 * u * s, lw = lh * mLogo.getWidth() / mLogo.getHeight();
            RectF dst = new RectF(cx - lw / 2, cy - lh / 2, cx + lw / 2, cy + lh / 2);
            mPaint.setShader(null);
            mPaint.setAlpha((int) (255 * Math.min(1f, lp * 1.6f) * fade));
            c.drawBitmap(mLogo, new Rect(0, 0, mLogo.getWidth(), mLogo.getHeight()), dst, mPaint);
            mPaint.setAlpha(255);
        }

        // title: in at 900 ms, a red/cyan glitch twice
        float tp = HudFx.easeOut(seg(900, 1200));
        if (tp > 0) {
            final String title = "T5JOOL";
            mText.setTextAlign(Paint.Align.CENTER);
            mText.setTypeface(mHead);
            mText.setTextSize(78 * u);
            mText.setLetterSpacing(0.22f);
            float ty = cy + half + 92 * u;
            boolean glitch = (mT > 1250 && mT < 1340) || (mT > 1900 && mT < 1960);
            if (glitch) {
                mText.setColor(HudFx.alpha(HudFx.ACCENT2, 0.9f * fade));
                c.drawText(title, cx - 6 * u, ty - 2 * u, mText);
                mText.setColor(Color.argb((int) (150 * fade), 87, 217, 255));
                c.drawText(title, cx + 5 * u, ty + 2 * u, mText);
            }
            mText.setColor(HudFx.alpha(HudFx.TEXT, tp * fade));
            c.drawText(title, cx, ty + (1 - tp) * 20 * u, mText);

            // subtitle typed in (1150-1750 ms), with a blinking caret
            final String sub = "BLACK OPS RECOMP // NATIVE 64-BIT";
            int n = (int) (sub.length() * seg(1150, 1750));
            mText.setTypeface(Typeface.MONOSPACE);
            mText.setTextSize(17 * u);
            mText.setLetterSpacing(0.24f);
            mText.setColor(HudFx.alpha(HudFx.DIM, fade));
            String shown = sub.substring(0, n) + (((int) (mT / 300)) % 2 == 0 ? "_" : " ");
            c.drawText(shown, cx, ty + 38 * u, mText);
        }

        // boot lines, bottom left (1300-2300 ms)
        mText.setTextAlign(Paint.Align.LEFT);
        mText.setTypeface(Typeface.MONOSPACE);
        mText.setTextSize(15 * u);
        mText.setLetterSpacing(0.08f);
        float bx = 36 * u, by = h - 120 * u;
        for (int i = 0; i < BOOT.length; ++i) {
            float p = seg(1300 + i * 300, 1450 + i * 300);
            if (p <= 0)
                break;
            mText.setColor(Color.argb((int) (200 * p * fade), 159, 217, 168));
            c.drawText(BOOT[i], bx, by + i * 24 * u, mText);
            float ok = seg(1450 + i * 300, 1500 + i * 300);
            if (ok > 0) {
                mText.setColor(HudFx.alpha(HudFx.ACCENT2, ok * fade));
                c.drawText("OK", bx + mText.measureText("> zones, shaders, input ...... "), by + i * 24 * u, mText);
            }
        }

        // corners: version and developer
        float bp = HudFx.easeOut(seg(1500, 1900));
        if (bp > 0) {
            mText.setTextSize(13 * u);
            mText.setLetterSpacing(0.18f);
            mText.setColor(HudFx.alpha(HudFx.MUTED, bp * fade));
            mText.setTextAlign(Paint.Align.LEFT);
            c.drawText("SYS // T5JOOL", 36 * u, 46 * u, mText);
            mText.setTextAlign(Paint.Align.RIGHT);
            c.drawText(mVersion.isEmpty() ? "" : "BUILD v" + mVersion.toUpperCase(java.util.Locale.US), w - 36 * u, 46 * u, mText);
            c.drawText("DEVELOPED BY JOOLACE", w - 36 * u, h - 34 * u, mText);
        }

        // progress bar across the bottom, a grey track and the red fill
        float lb = seg(250, DURATION - 500);
        mPaint.setShader(null);
        mPaint.setStyle(Paint.Style.FILL);
        mPaint.setColor(Color.argb((int) (40 * fade), 255, 255, 255));
        c.drawRect(0, h - 4 * u, w, h, mPaint);
        mPaint.setColor(HudFx.alpha(HudFx.ACCENT, fade));
        c.drawRect(0, h - 4 * u, w * HudFx.easeOut(lb), h, mPaint);
    }
}
