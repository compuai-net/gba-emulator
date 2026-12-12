package android.widget;
import android.content.Context;
import java.util.ArrayList;
import java.util.List;
public class Toast {
    public static final int LENGTH_SHORT = 0, LENGTH_LONG = 1;
    public static final List<String> shown = new ArrayList<>();
    public static Toast makeText(Context c, CharSequence text, int dur) { shown.add(String.valueOf(text)); return new Toast(); }
    public void show() {}
}
