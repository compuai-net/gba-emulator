package android.app;
import android.content.Context;
public class AlertDialog {
    public static String lastMessage; // sim assertion hook
    public static class Builder {
        private final AlertDialog dialog;
        public Builder(Context c) { dialog = new AlertDialog(); }
        public Builder setTitle(int resId) { return this; }
        public Builder setMessage(CharSequence m) { lastMessage = String.valueOf(m); return this; }
        public Builder setPositiveButton(int textId, final OnClickListener l) { return this; }
        public AlertDialog show() { return this.dialog; }
    }
    public interface OnClickListener { void onClick(int which); }
}
