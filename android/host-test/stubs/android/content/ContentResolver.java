package android.content;
import android.net.Uri;
import java.io.ByteArrayInputStream;
import java.io.InputStream;
public class ContentResolver {
    public byte[] data = new byte[0];
    public InputStream openInputStream(Uri uri) { return new ByteArrayInputStream(data); }
}
