package android.content;
import android.net.Uri;
public class Intent {
    public static final String ACTION_GET_CONTENT = "android.intent.action.GET_CONTENT";
    public static final String CATEGORY_OPENABLE = "android.intent.category.OPENABLE";
    private final String action;
    private Uri data;
    public Intent() { this.action = null; }
    public Intent(String action) { this.action = action; }
    public String getAction() { return action; }
    public Intent setType(String t) { return this; }
    public Intent addCategory(String c) { return this; }
    public static Intent createChooser(Intent target, CharSequence title) { return target; }
    public Intent setData(Uri u) { data = u; return this; }
    public Uri getData() { return data; }
    private final java.util.HashMap<String, String> extras = new java.util.HashMap<>();
    public Intent putExtra(String k, String v) { extras.put(k, v); return this; }
    public String getStringExtra(String k) { return extras.get(k); }
}
