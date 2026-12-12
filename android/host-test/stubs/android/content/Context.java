package android.content;
import java.io.File;
public class Context {
    public static File filesDir = new File("/tmp/gba-sim-files");
    public static ContentResolver resolver = new ContentResolver();
    public File getFilesDir() { return filesDir; }
    public ContentResolver getContentResolver() { return resolver; }
    public String getString(int resId) { return "res:" + resId; }
    public File getExternalFilesDir(String type) { return filesDir; } // sim: same dir
    public String getPackageName() { return "net.compuai.gba"; }
}
