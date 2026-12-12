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
 * Video surface: the emulator thread converts each frame into {@code direct}
 * (direct ARGB_8888, 240x160, native writes B,G,R,A per pixel); this view
 * copies it into a Bitmap and draws it letterboxed with nearest-neighbour
 * scaling (crisp GBA pixels).
 */
final class EmuView extends View implements Emulator.OnFrame {
    private final Bitmap bmp = Bitmap.createBitmap(Emulator.FRAME_W, Emulator.FRAME_H, Bitmap.Config.ARGB_8888);
    private final ByteBuffer direct;
    private final Paint paint = new Paint();
    private final RectF dst = new RectF();

    EmuView(Context ctx, AttributeSet attrs) {
        super(ctx, attrs);
        paint.setFilterBitmap(false); // nearest-neighbour
        direct = ByteBuffer.allocateDirect(Emulator.FRAME_W * Emulator.FRAME_H * 4)
                           .order(ByteOrder.LITTLE_ENDIAN);
    }

    /** The buffer the native converter writes into; handed to Emulator. */
    ByteBuffer frameBuffer() { return direct; }

    @Override public void onFrame() {
        direct.clear();
        bmp.copyPixelsFromBuffer(direct); // reads B,G,R,A -- matches native layout
        postInvalidate();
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
