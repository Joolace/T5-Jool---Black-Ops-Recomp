package com.joolace.t5jool;

import android.graphics.Canvas;
import android.graphics.ColorFilter;
import android.graphics.Paint;
import android.graphics.PixelFormat;
import android.graphics.RadialGradient;
import android.graphics.Rect;
import android.graphics.Shader;
import android.graphics.drawable.Drawable;

/**
 * T5Jool 0.13, the launcher's "tactical HUD" look: square panels with a thin border and, when selected, corner
 * brackets in the accent colour (HudDrawable), on a background of a faint grid with a red glow (Grid).
 */
final class HudDrawable extends Drawable {
    private final Paint mFill = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint mLine = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint mBracket = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint mBar = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final float mLineW, mBracketW, mBracketLen, mBarW;

    /**
     * fill and border colours; bracket != 0 draws the two corner brackets (top left, bottom right);
     * bar != 0 draws a solid bar on the left edge (status feed, selected category).
     */
    HudDrawable(float density, int fill, int line, int bracket, int bar) {
        mLineW = Math.max(1f, density);
        mBracketW = 3f * density;
        mBracketLen = 22f * density;
        mBarW = bar != 0 ? 3f * density : 0f;
        mFill.setColor(fill);
        mLine.setColor(line);
        mLine.setStyle(Paint.Style.STROKE);
        mLine.setStrokeWidth(mLineW);
        mBracket.setColor(bracket);
        mBar.setColor(bar);
    }

    @Override
    public void draw(Canvas c) {
        Rect b = getBounds();
        c.drawRect(b, mFill);
        if (mLine.getColor() != 0) {
            float h = mLineW / 2f;
            c.drawRect(b.left + h, b.top + h, b.right - h, b.bottom - h, mLine);
        }
        if (mBar.getColor() != 0)
            c.drawRect(b.left, b.top, b.left + mBarW, b.bottom, mBar);
        if (mBracket.getColor() != 0) {
            float w = mBracketW, l = Math.min(mBracketLen, Math.min(b.width(), b.height()) / 3f);
            c.drawRect(b.left, b.top, b.left + l, b.top + w, mBracket);
            c.drawRect(b.left, b.top, b.left + w, b.top + l, mBracket);
            c.drawRect(b.right - l, b.bottom - w, b.right, b.bottom, mBracket);
            c.drawRect(b.right - w, b.bottom - l, b.right, b.bottom, mBracket);
        }
    }

    @Override public void setAlpha(int alpha) { }
    @Override public void setColorFilter(ColorFilter cf) { }
    @Override public int getOpacity() { return PixelFormat.TRANSLUCENT; }

    /** screen background: near-black, a 40dp grid of faint lines, and a red glow from the bottom right */
    static final class Grid extends Drawable {
        private final Paint mBg = new Paint(), mLines = new Paint(), mGlow = new Paint(Paint.ANTI_ALIAS_FLAG);
        private final float mStep;
        private final int mGlowColor;

        Grid(float density, int bg, int glow) {
            mStep = 40f * density;
            mBg.setColor(bg);
            mLines.setColor(0x09FFFFFF);
            mLines.setStrokeWidth(Math.max(1f, density));
            mGlowColor = glow;
        }

        @Override
        protected void onBoundsChange(Rect b) {
            float r = Math.max(b.width(), b.height()) * 0.75f;
            if (r > 0)
                mGlow.setShader(new RadialGradient(b.right - b.width() * 0.2f, b.bottom + b.height() * 0.15f, r,
                    mGlowColor, 0x00000000, Shader.TileMode.CLAMP));
        }

        @Override
        public void draw(Canvas c) {
            Rect b = getBounds();
            c.drawRect(b, mBg);
            for (float x = b.left; x < b.right; x += mStep)
                c.drawLine(x, b.top, x, b.bottom, mLines);
            for (float y = b.top; y < b.bottom; y += mStep)
                c.drawLine(b.left, y, b.right, y, mLines);
            c.drawRect(b, mGlow);
        }

        @Override public void setAlpha(int alpha) { }
        @Override public void setColorFilter(ColorFilter cf) { }
        @Override public int getOpacity() { return PixelFormat.OPAQUE; }
    }
}
