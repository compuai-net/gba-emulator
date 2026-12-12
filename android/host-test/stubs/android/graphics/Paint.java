package android.graphics;
public class Paint {
    public enum Style { FILL, STROKE, FILL_AND_STROKE }
    public enum Align { LEFT, CENTER, RIGHT }
    public static final int ANTI_ALIAS_FLAG = 0x01;
    public Paint() {}
    public Paint(int flags) {}
    public void setFilterBitmap(boolean b) {}
    public void setStyle(Style s) {}
    public void setStrokeWidth(float w) {}
    public void setColor(int c) {}
    public void setTextAlign(Align a) {}
    public void setTypeface(Typeface t) {}
}
