package com.czlang.adm;

import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.RectF;
import android.view.View;
import org.json.JSONArray;

/**
 * ADM-style multi-thread segment progress bar: visualizes each parallel thread chunk filling independently.
 */
public final class SegmentBarView extends View {
    private final Paint trackPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint segDonePaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint segAltPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint pausedPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint errPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint completePaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final RectF rect = new RectF();

    private JSONArray segs;
    private int state;
    private long total;
    private long done;
    private boolean dark = true;

    public SegmentBarView(Context ctx) {
        super(ctx);
        segDonePaint.setColor(0xFF06B6D4);   // cyan
        segAltPaint.setColor(0xFF3B82F6);    // royal blue
        pausedPaint.setColor(0xFFF59E0B);    // amber
        errPaint.setColor(0xFFEF4444);       // red
        completePaint.setColor(0xFF10B981);  // emerald
        trackPaint.setColor(0xFF27272A);
    }

    public void setData(JSONArray segs, int state, long total, long done, boolean dark) {
        this.segs = segs;
        this.state = state;
        this.total = total;
        this.done = done;
        this.dark = dark;
        trackPaint.setColor(dark ? 0xFF27272A : 0xFFE2E8F0);
        invalidate();
    }

    @Override
    protected void onDraw(Canvas canvas) {
        float w = getWidth();
        float h = getHeight();
        float r = h * 0.5f;
        rect.set(0, 0, w, h);
        canvas.drawRoundRect(rect, r, r, trackPaint);

        if (state == 4) {
            canvas.drawRoundRect(rect, r, r, completePaint);
            return;
        }
        if (segs != null && segs.length() > 0 && total > 0) {
            int n = segs.length();
            float gap = n > 1 ? 2f : 0f;
            float usable = Math.max(1f, w - gap * (n - 1));
            float curX = 0f;
            for (int i = 0; i < n; i++) {
                JSONArray s = segs.optJSONArray(i);
                long sd = s != null ? s.optLong(0, 0) : 0;
                long sl = s != null ? s.optLong(1, 0) : 0;
                float sw = sl > 0 ? usable * ((float) sl / (float) total) : usable / n;
                // Subtle empty segment slot background
                rect.set(curX, 0, curX + Math.max(2f, sw), h);
                canvas.drawRect(rect, trackPaint);
                if (sl > 0 && sd > 0) {
                    float frac = Math.min(1f, (float) sd / (float) sl);
                    Paint p = (state == 3) ? pausedPaint : (state == 5) ? errPaint : ((i & 1) == 0 ? segDonePaint : segAltPaint);
                    rect.set(curX, 0, curX + Math.max(2f, sw * frac), h);
                    canvas.drawRect(rect, p);
                }
                curX += sw + gap;
            }
            return;
        }
        if (total > 0 && done > 0) {
            float frac = Math.min(1f, (float) done / (float) total);
            Paint p = (state == 3) ? pausedPaint : (state == 5) ? errPaint : segDonePaint;
            rect.set(0, 0, Math.max(r, w * frac), h);
            canvas.drawRoundRect(rect, r, r, p);
        }
    }
}
