package net.compuai.gba;

import android.content.Context;
import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.Paint;
import android.graphics.RectF;
import android.util.AttributeSet;
import android.view.View;

import java.nio.ByteBuffer;
import java.nio.ByteOrder;

/**
 * Video surface. The emulator thread converts each frame into {@code direct}
 * (direct ARGB_8888, 240x160, native writes B,G,R,A per pixel), copies it
 * into a ping-pong shadow buffer (all on the EMULATOR thread), then posts
 * the bitmap blit to the UI thread. The Bitmap itself is therefore ONLY
 * ever touched by the UI thread -- no concurrent Skia pixel access.
 */
final class EmuView extends View implements Emulator.OnFrame {
    private final Bitmap bmp = Bitmap.createBitmap(Emulator.FRAME_W, Emulator.FRAME_H, Bitmap.Config.ARGB_8888);
    private final ByteBuffer direct;
    private final ByteBuffer[] shadow = new ByteBuffer[2]; // ping-pong, fixed size
    private int shadowIdx;                                  // emulator thread only
    private final Paint paint = new Paint();
    private final RectF dst = new RectF();

    EmuView(Context ctx, AttributeSet attrs) {
        super(ctx, attrs);
        paint.setFilterBitmap(false); // nearest-neighbour
        direct = allocDirect();
        shadow[0] = allocDirect();
        shadow[1] = allocDirect();
    }

    private static ByteBuffer allocDirect() {
        return ByteBuffer.allocateDirect(Emulator.FRAME_W * Emulator.FRAME_H * 4)
                         .order(ByteOrder.LITTLE_ENDIAN);
    }

    /** The buffer the native converter writes into; handed to Emulator. */
    ByteBuffer frameBuffer() { return direct; }

    @Override public void onFrame() {
        // EMULATOR THREAD: native just wrote `direct`. Copy it into the
        // current shadow slot, flip, and hand the PREVIOUS slot to the UI
        // thread for the blit. Even if the UI lags a frame the worst case
        // is a torn frame -- the Bitmap is never written concurrently.
        direct.clear();
        final ByteBuffer out = shadow[shadowIdx];
        out.clear();
        copyPixels(direct, out);
        shadowIdx ^= 1;
        final ByteBuffer src = shadow[shadowIdx ^ 1];
        post(new Runnable() {
            @Override public void run() {
                src.clear();
                bmp.copyPixelsFromBuffer(src);
                invalidate();
            }
        });
    }

    private static void copyPixels(ByteBuffer from, ByteBuffer to) {
        final int n = from.remaining();
        for (int i = 0; i < n; i++) to.put(i, from.get(i));
    }

    @Override protected void onDraw(Canvas canvas) {
        super.onDraw(canvas);
        canvas.drawColor(Color.BLACK);
        final int vw = getWidth(), vh = getHeight();
        if (vw == 0 || vh == 0) return;
        final float scale = Math.min(vw / (float) Emulator.FRAME_W, vh / (float) Emulator.FRAME_H);
        final int dw = Math.round(Emulator.FRAME_W * scale);
        final int dh = Math.round(Emulator.FRAME_H * scale);
        dst.set((vw - dw) / 2f, (vh - dh) / 2f, (vw - dw) / 2f + dw, (vh - dh) / 2f + dh);
        canvas.drawBitmap(bmp, null, dst, paint);
    }
}
