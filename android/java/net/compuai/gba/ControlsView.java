package net.compuai.gba;

import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.Paint;
import android.graphics.Typeface;
import android.util.AttributeSet;
import android.view.MotionEvent;
import android.view.View;

import java.util.HashMap;
import java.util.Map;

/**
 * Touch overlay: D-Pad (left) + A/B/START/SELECT/L/R (right).
 *
 * Multi-touch contract (lesson from gboy-android): ACTION_MOVE re-runs the
 * hit test; a pointer that no longer hits a control is REMOVED from the
 * map (its key released) -- pointer IDs must never be stored as values.
 */
final class ControlsView extends View {
    static final int KEY_A = 1, KEY_B = 2, KEY_SELECT = 4, KEY_START = 8,
            KEY_RIGHT = 16, KEY_LEFT = 32, KEY_UP = 64, KEY_DOWN = 128,
            KEY_R = 256, KEY_L = 512;

    public interface KeyListener { void onKey(int mask, boolean pressed); }

    private final Paint ring = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint fill = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint text = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Map<Integer, Integer> held = new HashMap<>(); // pointerId -> key
    private KeyListener listener = (k, p) -> {};

    ControlsView(Context ctx, AttributeSet attrs) {
        super(ctx, attrs);
        ring.setStyle(Paint.Style.STROKE);
        ring.setStrokeWidth(4f);
        ring.setColor(0x66FFFFFF);
        fill.setColor(0x33FFFFFF);
        text.setColor(0xCCFFFFFF);
        text.setTextAlign(Paint.Align.CENTER);
        text.setTypeface(Typeface.DEFAULT_BOLD);
    }

    void setKeyListener(KeyListener l) { listener = l; }

    // ---- layout geometry (recomputed in onDraw/onTouchEvent) ----
    private float dpadCx, dpadCy, dpadR, abCx, abCy, abR, rr;

    private void computeGeometry(int w, int h) {
        dpadR = w * 0.115f;
        dpadCx = w * 0.17f;  dpadCy = h * 0.66f;
        abR = w * 0.062f;
        abCx = w * 0.86f;    abCy = h * 0.68f;
        rr = w * 0.045f; // small-button radius (START/SELECT/L/R)
    }

    /** Which key does (x, y) hit, or 0 for none? */
    private int hitTest(float x, float y, int w, int h) {
        computeGeometry(w, h);
        // D-Pad quadrants (up/down/left/right) around the pad centre.
        final float dx = x - dpadCx, dy = y - dpadCy;
        final float dist = (float) Math.hypot(dx, dy);
        if (dist <= dpadR) {
            if (Math.abs(dx) >= Math.abs(dy)) {
                return dx < 0 ? KEY_LEFT : KEY_RIGHT;
            }
            return dy < 0 ? KEY_UP : KEY_DOWN;
        }
        // A / B buttons (B left-lower, A right-upper, like the D-Pad side).
        if (Math.hypot(x - (abCx - abR * 1.25f), y - (abCy + abR * 0.4f)) <= abR) return KEY_B;
        if (Math.hypot(x - (abCx + abR * 0.4f), y - (abCy - abR * 1.1f)) <= abR) return KEY_A;
        // L / R shoulder buttons along the top.
        if (Math.hypot(x - w * 0.17f, y - h * 0.10f) <= rr * 1.4f) return KEY_L;
        if (Math.hypot(x - w * 0.83f, y - h * 0.10f) <= rr * 1.4f) return KEY_R;
        // START / SELECT small pills at the bottom centre.
        if (Math.hypot(x - w * 0.545f, y - h * 0.90f) <= rr) return KEY_START;
        if (Math.hypot(x - w * 0.455f, y - h * 0.90f) <= rr) return KEY_SELECT;
        return 0;
    }

    private void press(int pointerId, int key) {
        final Integer prev = held.put(pointerId, key);
        if (prev == null || prev.intValue() != key) {
            if (prev != null) listener.onKey(prev, false);
            if (key != 0) listener.onKey(key, true);
        }
    }

    private void release(int pointerId) {
        final Integer key = held.remove(pointerId);
        if (key != null) listener.onKey(key, false);
    }

    @Override public boolean onTouchEvent(MotionEvent ev) {
        final int w = getWidth(), h = getHeight();
        final int action = ev.getActionMasked();
        switch (action) {
            case MotionEvent.ACTION_DOWN:
            case MotionEvent.ACTION_POINTER_DOWN: {
                final int idx = ev.getActionIndex();
                final int id = ev.getPointerId(idx);
                press(id, hitTest(ev.getX(idx), ev.getY(idx), w, h));
                return true;
            }
            case MotionEvent.ACTION_MOVE: {
                for (int i = 0; i < ev.getPointerCount(); i++) {
                    final int id = ev.getPointerId(i);
                    final int key = hitTest(ev.getX(i), ev.getY(i), w, h);
                    if (key == 0) {
                        release(id); // hit-miss: NEVER store the pointer id (lesson learned)
                    } else {
                        press(id, key);
                    }
                }
                return true;
            }
            case MotionEvent.ACTION_UP:
            case MotionEvent.ACTION_POINTER_UP:
            case MotionEvent.ACTION_CANCEL: {
                release(ev.getPointerId(ev.getActionIndex()));
                return true;
            }
            default:
                return super.onTouchEvent(ev);
        }
    }

    @Override protected void onDraw(Canvas canvas) {
        super.onDraw(canvas);
        final int w = getWidth(), h = getHeight();
        computeGeometry(w, h);
        // D-Pad.
        canvas.drawCircle(dpadCx, dpadCy, dpadR, fill);
        canvas.drawCircle(dpadCx, dpadCy, dpadR, ring);
        canvas.drawArc(dpadCx - dpadR, dpadCy - dpadR, dpadCx + dpadR, dpadCy + dpadR,
                -135f, 90f, true, fill);
        // A / B.
        final float bx = abCx - abR * 1.25f, by = abCy + abR * 0.4f;
        final float ax = abCx + abR * 0.4f, ay = abCy - abR * 1.1f;
        canvas.drawCircle(bx, by, abR, fill); canvas.drawCircle(bx, by, abR, ring);
        canvas.drawText("B", bx, by + abR * 0.35f, text);
        canvas.drawCircle(ax, ay, abR, fill); canvas.drawCircle(ax, ay, abR, ring);
        canvas.drawText("A", ax, ay + abR * 0.35f, text);
        // Shoulders + centre buttons.
        canvas.drawCircle(w * 0.17f, h * 0.10f, rr * 1.4f, fill);
        canvas.drawText("L", w * 0.17f, h * 0.10f + rr * 0.5f, text);
        canvas.drawCircle(w * 0.83f, h * 0.10f, rr * 1.4f, fill);
        canvas.drawText("R", w * 0.83f, h * 0.10f + rr * 0.5f, text);
        canvas.drawCircle(w * 0.455f, h * 0.90f, rr, fill);
        canvas.drawCircle(w * 0.545f, h * 0.90f, rr, fill);
    }
}
