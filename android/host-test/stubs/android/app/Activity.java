package android.app;
import android.content.Context;
import android.content.Intent;
import android.os.Bundle;
import android.view.View;
import android.view.Window;

public class Activity extends Context {
    public static final int RESULT_OK = -1;
    private final Window window = new Window();
    public void setContentView(int layoutResID) {}
    @SuppressWarnings("unchecked")
    public <T extends View> T findViewById(int id) { return (T) StubViews.map.get(id); }
    public Window getWindow() { return window; }
    public void setVolumeControlStream(int streamType) {}
    public void startActivityForResult(Intent intent, int requestCode) { StubViews.lastIntent = intent; }
    protected void onActivityResult(int requestCode, int resultCode, Intent data) {}
    protected void onCreate(Bundle savedInstanceState) {}
    protected void onResume() {}
    protected void onPause() {}
    protected void onDestroy() {}
    public void runOnUiThread(Runnable action) { action.run(); }
    private Intent intent = new Intent();
    public Intent getIntent() { return intent; }
    public void simSetIntent(Intent i) { intent = i; }
    // test bridges (real Android keeps these protected; SimMain is not a subclass)
    public void simOnCreate(Bundle b) { onCreate(b); }
    public void simOnResume() { onResume(); }
    public void simOnPause() { onPause(); }
    public void simOnDestroy() { onDestroy(); }
    public void simActivityResult(int req, int res, Intent data) { onActivityResult(req, res, data); }
}
