package android.widget;
import android.content.Context;
import android.util.AttributeSet;
import android.view.View;
public class TextView extends View {
    private CharSequence text = "";
    public TextView(Context c) { super(c); }
    public TextView(Context c, AttributeSet a) { super(c, a); }
    public void setText(CharSequence t) { text = t; }
    public void setText(int resId) { text = "res:" + resId; }
    public CharSequence getText() { return text; }
}
