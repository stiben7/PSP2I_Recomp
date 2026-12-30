package com.psp2i.recomp;

import android.graphics.Canvas;
import android.graphics.ColorFilter;
import android.graphics.LinearGradient;
import android.graphics.Paint;
import android.graphics.Path;
import android.graphics.PixelFormat;
import android.graphics.Rect;
import android.graphics.Shader;
import android.graphics.drawable.Drawable;

/* A launcher button's plate: red glass with two cut corners, a bright edge and a gold bar at both ends; brighter with the focus on it. */
final class Plate extends Drawable {
    private static final int[][] FILL = { { 0xDB4A1A20, 0xDB2B1115, 0xDB190B0E }, { 0xF2B51A26, 0xF27D121B, 0xF2560C13 }, { 0xFFFF4A45, 0xFFD61C29, 0xFF8F101A } };
    private static final int[] EDGE = { 0xFFC0565A, 0xFFFFB59A, 0xFFFFFFFF };
    private final Paint fill = new Paint(Paint.ANTI_ALIAS_FLAG), edge = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Path path = new Path();
    private final float u, cut;
    private final boolean strong, bars;
    private boolean lit;

    Plate(float unit, boolean strong, boolean bars) {
        u = unit;
        this.strong = strong;
        this.bars = bars;
        cut = (bars ? 22 : 16) * u;
        edge.setStyle(Paint.Style.STROKE);
    }

    private int look() { return lit ? 2 : strong ? 1 : 0; }

    private void paint(Rect b) {
        fill.setShader(new LinearGradient(0, b.top, 0, b.bottom, FILL[look()], new float[] { 0f, 0.5f, 1f }, Shader.TileMode.CLAMP));
        final float l = b.left + 4 * u, t = b.top + 4 * u, r = b.right - 4 * u, d = b.bottom - 4 * u;
        path.reset();
        path.moveTo(l + cut, t); path.lineTo(r, t); path.lineTo(r, d - cut); path.lineTo(r - cut, d); path.lineTo(l, d); path.lineTo(l, t + cut);
        path.close();
    }

    @Override protected void onBoundsChange(Rect b) { paint(b); }

    @Override public void draw(Canvas c) {
        final Rect b = getBounds();
        if (lit) { edge.setColor(0x73FF8A6A); edge.setStrokeWidth(8 * u); c.drawPath(path, edge); }
        c.drawPath(path, fill);
        edge.setColor(EDGE[look()]);
        edge.setStrokeWidth((lit ? 3 : 2) * u);
        c.drawPath(path, edge);
        if (!bars) return;
        edge.setColor(0xFFFFC46A);
        edge.setStrokeWidth(4 * u);
        final float y0 = b.top + b.height() * 0.34f, y1 = b.top + b.height() * 0.66f;
        c.drawLine(b.left + 16 * u, y0, b.left + 16 * u, y1, edge);
        c.drawLine(b.right - 16 * u, y0, b.right - 16 * u, y1, edge);
    }

    @Override public boolean isStateful() { return true; }

    @Override protected boolean onStateChange(int[] states) {
        boolean on = false;
        for (int s : states) on |= s == android.R.attr.state_focused || s == android.R.attr.state_pressed;
        if (on == lit) return false;
        lit = on;
        paint(getBounds());
        invalidateSelf();
        return true;
    }

    @Override public void setAlpha(int a) {}
    @Override public void setColorFilter(ColorFilter f) {}
    @Override public int getOpacity() { return PixelFormat.TRANSLUCENT; }
}
