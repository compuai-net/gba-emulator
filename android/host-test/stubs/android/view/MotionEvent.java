package android.view;
public class MotionEvent {
    public static final int ACTION_DOWN = 0;
    public static final int ACTION_UP = 1;
    public static final int ACTION_MOVE = 2;
    public static final int ACTION_CANCEL = 3;
    public static final int ACTION_POINTER_DOWN = 5;
    public static final int ACTION_POINTER_UP = 6;
    private final int action, actionIndex;
    private final int[] ids; private final float[] xs, ys;
    public MotionEvent(int action, int actionIndex, int[] ids, float[] xs, float[] ys) {
        this.action = action; this.actionIndex = actionIndex;
        this.ids = ids; this.xs = xs; this.ys = ys;
    }
    public int getActionMasked() { return action & 0xff; }
    public int getActionIndex() { return actionIndex; }
    public int getPointerCount() { return ids.length; }
    public int getPointerId(int i) { return ids[i]; }
    public float getX(int i) { return xs[i]; }
    public float getY(int i) { return ys[i]; }
}
