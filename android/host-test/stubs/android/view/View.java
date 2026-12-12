package android.view;
import android.content.Context;
import android.graphics.Canvas;
import java.util.ArrayList;
import java.util.List;
public class View {
    public interface OnClickListener { void onClick(View v); }
    private int w = 1280, h = 720;
    private OnClickListener clickListener;
    public final List<Runnable> posted = new ArrayList<>();
    public View(Context ctx) {}
    public View(Context ctx, android.util.AttributeSet attrs) {}
    public int getWidth() { return w; }
    public int getHeight() { return h; }
    public void setSize(int w, int h) { this.w = w; this.h = h; }
    public boolean postInvalidate() { return true; }
    public boolean invalidate() { return true; }
    public boolean post(Runnable r) { r.run(); return true; } // deterministic: run inline
    public void setOnClickListener(OnClickListener l) { clickListener = l; }
    public void performClick() { if (clickListener != null) clickListener.onClick(this); }
    public boolean onTouchEvent(MotionEvent ev) { return false; }
    protected void onDraw(Canvas canvas) {}
}
