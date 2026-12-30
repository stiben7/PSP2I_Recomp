package com.psp2i.recomp;

import android.animation.ValueAnimator;
import android.content.Context;
import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.graphics.LinearGradient;
import android.graphics.Matrix;
import android.graphics.Paint;
import android.graphics.RadialGradient;
import android.graphics.Shader;
import android.os.SystemClock;
import android.view.View;

import java.util.Random;

/* The launcher's background: the poster moving very slowly, darker behind the menu, with photons drifting up. */
final class PosterView extends View {
    private static final int COUNT = 46;
    private static final int[] TINTS = { 0xFFC46A, 0xFF785A, 0xFFE1AA, 0xE0B4FF };
    private final long start = SystemClock.uptimeMillis();
    private final Paint picture = new Paint(Paint.FILTER_BITMAP_FLAG), side = new Paint(), foot = new Paint();
    private final Paint[] glow = new Paint[TINTS.length];
    private final Paint core = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Matrix place = new Matrix();
    private final float[][] photons = new float[COUNT][6];   // x, y, size, speed, phase, strength
    private Bitmap poster;
    private float u = 1;

    PosterView(Context c) {
        super(c);
        setImportantForAccessibility(IMPORTANT_FOR_ACCESSIBILITY_NO);
        final Random r = new Random(0x50535032L);
        for (float[] p : photons) {
            final float near = r.nextFloat();
            p[0] = r.nextFloat(); p[1] = r.nextFloat(); p[2] = 1.8f + 4 * near; p[3] = 14 + 40 * near;
            p[4] = r.nextFloat() * 6.283f; p[5] = 0.25f + 0.6f * r.nextFloat();
        }
        for (int i = 0; i < TINTS.length; i++) {   // drawn at radius 1 and scaled: no shader is made while drawing
            glow[i] = new Paint();
            glow[i].setShader(new RadialGradient(0, 0, 1, 0x73000000 | TINTS[i], TINTS[i], Shader.TileMode.CLAMP));
        }
    }

    void setPoster(Bitmap b) { poster = b; invalidate(); }

    @Override protected void onSizeChanged(int w, int h, int ow, int oh) {
        u = Math.min(w / 1920f, h / 1080f);
        side.setShader(new LinearGradient(0, 0, w, 0, new int[] { 0xE6090709, 0xB8090709, 0x33090709, 0x00090709 },
                                          new float[] { 0f, 0.24f, 0.46f, 0.62f }, Shader.TileMode.CLAMP));
        foot.setShader(new LinearGradient(0, 0, 0, h, new int[] { 0x40090709, 0x00090709, 0x00090709, 0xCC090709 },
                                          new float[] { 0f, 0.3f, 0.7f, 1f }, Shader.TileMode.CLAMP));
    }

    @Override protected void onDraw(Canvas c) {
        final int w = getWidth(), h = getHeight();
        final boolean moving = android.os.Build.VERSION.SDK_INT < 26 || ValueAnimator.areAnimatorsEnabled();
        final float t = moving ? (SystemClock.uptimeMillis() - start) / 1000f : 0;
        c.drawColor(0xFF0B090B);
        if (poster != null) {
            final float s = Math.max((float) w / poster.getWidth(), (float) h / poster.getHeight()) * (1.04f + 0.03f * (float) Math.sin(t * 0.07f));
            final float spareX = w - poster.getWidth() * s, spareY = h - poster.getHeight() * s;
            place.setScale(s, s);
            place.postTranslate(spareX * (0.5f + 0.3f * (float) Math.sin(t * 0.05f)), spareY * 0.5f);
            c.drawBitmap(poster, place, picture);
        }
        c.drawRect(0, 0, w, h, side);
        c.drawRect(0, 0, w, h, foot);
        for (int i = 0; i < COUNT; i++) {
            final float[] p = photons[i];
            final float span = h + 60 * u, y = (((p[1] * span - p[3] * u * t) % span) + span) % span - 30 * u;
            final float x = p[0] * w + (float) Math.sin(t * 0.5f + p[4]) * 28 * u;
            final float a = p[5] * (0.65f + 0.35f * (float) Math.sin(t * 1.3f + p[4] * 3)), r = p[2] * u;
            final int k = i % TINTS.length;
            c.save();
            c.translate(x, y);
            c.scale(r * 4.5f, r * 4.5f);
            glow[k].setAlpha(Math.round(255 * a));
            c.drawCircle(0, 0, 1, glow[k]);
            c.restore();
            core.setColor(TINTS[k]);
            core.setAlpha(Math.round(230 * a));
            c.drawCircle(x, y, r, core);
        }
        if (moving && isShown()) postInvalidateDelayed(33);
    }

    @Override protected void onWindowVisibilityChanged(int v) { super.onWindowVisibilityChanged(v); if (v == VISIBLE) invalidate(); }
}
