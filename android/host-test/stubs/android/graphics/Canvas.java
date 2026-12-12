package android.graphics;
public class Canvas {
    public Bitmap lastBitmap; public RectF lastDst;
    public void drawColor(int c) {}
    public void drawCircle(float x, float y, float r, Paint p) {}
    public void drawArc(float l, float t, float r, float b, float s, float sweep, boolean uc, Paint p) {}
    public void drawText(String s, float x, float y, Paint p) {}
    public void drawBitmap(Bitmap bmp, RectF src, RectF dst, Paint p) { lastBitmap = bmp; lastDst = dst; }
}
