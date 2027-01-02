package com.czlang.host;

import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.view.MotionEvent;
import android.widget.FrameLayout;
import java.util.ArrayList;
import java.util.Iterator;

/**
 * Generic reusable touch-forwarding FrameLayout with optional animated ripple rings.
 * Contains zero app-specific gesture logic; all gesture classification runs in pure Cz-lang.
 */
public final class CzTouchFrame extends FrameLayout {
    public interface TouchCallback {
        void onTouch(int id, int action, float x0, float y0, float x1, float y1, int count, int vw, int vh);
    }

    private static final class Ripple {
        final float x;
        final float y;
        final int color;
        final long bornMs;
        Ripple(float x, float y, int color, long bornMs) {
            this.x = x; this.y = y; this.color = color; this.bornMs = bornMs;
        }
    }

    private final TouchCallback cb;
    private final int id;
    private final ArrayList<Ripple> ripples = new ArrayList<>();
    private final Paint paint = new Paint(Paint.ANTI_ALIAS_FLAG);

    public CzTouchFrame(Context ctx, int id, TouchCallback cb) {
        super(ctx);
        this.id = id;
        this.cb = cb;
        paint.setStyle(Paint.Style.STROKE);
        paint.setStrokeWidth(6f);
        setWillNotDraw(false);
    }

    public void addRipple(float x, float y, int argb) {
        ripples.add(new Ripple(x, y, argb, System.currentTimeMillis()));
        postInvalidateOnAnimation();
    }

    public void clearRipples() {
        ripples.clear();
        invalidate();
    }

    @Override
    public boolean onTouchEvent(MotionEvent e) {
        if (cb != null) {
            int cnt = e.getPointerCount();
            float x0 = cnt > 0 ? e.getX(0) : 0f;
            float y0 = cnt > 0 ? e.getY(0) : 0f;
            float x1 = cnt > 1 ? e.getX(1) : 0f;
            float y1 = cnt > 1 ? e.getY(1) : 0f;
            cb.onTouch(id, e.getActionMasked(), x0, y0, x1, y1, cnt, getWidth(), getHeight());
        }
        return true;
    }

    @Override
    protected void onDraw(Canvas canvas) {
        super.onDraw(canvas);
        if (ripples.isEmpty()) return;
        long now = System.currentTimeMillis();
        boolean again = false;
        Iterator<Ripple> it = ripples.iterator();
        while (it.hasNext()) {
            Ripple r = it.next();
            long age = now - r.bornMs;
            if (age > 650L) {
                it.remove();
                continue;
            }
            float p = age / 650f;
            float rad = 24f + p * 140f;
            paint.setColor(r.color);
            paint.setAlpha(Math.max(0, Math.min(255, (int)((1f - p) * 230f))));
            canvas.drawCircle(r.x, r.y, rad, paint);
            again = true;
        }
        if (again) postInvalidateOnAnimation();
    }
}
