package android.graphics;
import java.nio.ByteBuffer;
public class Bitmap {
    public enum Config { ARGB_8888, RGB_565 }
    private final int w, h; private final int[] pixels;
    private Bitmap(int w, int h) { this.w = w; this.h = h; pixels = new int[w * h]; }
    public static Bitmap createBitmap(int w, int h, Config c) { return new Bitmap(w, h); }
    public int getWidth() { return w; }
    public int getHeight() { return h; }
    public void copyPixelsFromBuffer(ByteBuffer src) {
        final int pos = src.position();
        final byte[] b = new byte[src.remaining()];
        src.get(b);
        src.position(pos);
        for (int i = 0; i < w * h && 4 * i + 3 < b.length; i++) {
            int bb = b[4*i] & 0xFF, gg = b[4*i+1] & 0xFF, rr = b[4*i+2] & 0xFF, aa = b[4*i+3] & 0xFF;
            pixels[i] = (aa << 24) | (rr << 16) | (gg << 8) | bb; // Android 0xAARRGGBB
        }
    }
    public int getPixel(int x, int y) { return pixels[y * w + x]; }
}
