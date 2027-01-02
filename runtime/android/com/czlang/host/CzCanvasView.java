package com.czlang.host;

import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.RectF;
import android.view.View;

/**
 * Generic reusable Canvas View driven 100% by Cz-lang rounded-rect draw commands.
 * Each rect takes 5 floats (x_frac, y_frac, w_frac, h_frac, radius_px) and 1 ARGB color int.
 */
public final class CzCanvasView extends View {
    private final Paint paint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final RectF rf = new RectF();
    private float[] rects = new float[0];
    private int[] colors = new int[0];

    public CzCanvasView(Context ctx) {
        super(ctx);
    }

    public void setRects(float[] r, int[] c) {
        this.rects = r != null ? r : new float[0];
        this.colors = c != null ? c : new int[0];
        invalidate();
    }

    @Override
    protected void onDraw(Canvas canvas) {
        float vw = getWidth();
        float vh = getHeight();
        int n = colors.length;
        for (int i = 0; i < n && (i * 5 + 4) < rects.length; i++) {
            int o = i * 5;
            float x = rects[o] * vw;
            float y = rects[o + 1] * vh;
            float w = rects[o + 2] * vw;
            float h = rects[o + 3] * vh;
            float rad = rects[o + 4];
            paint.setColor(colors[i]);
            rf.set(x, y, x + w, y + h);
            if (rad > 0f) canvas.drawRoundRect(rf, rad, rad, paint);
            else canvas.drawRect(rf, paint);
        }
    }
}
