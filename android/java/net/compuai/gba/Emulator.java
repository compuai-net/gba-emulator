package net.compuai.gba;

import android.media.AudioAttributes;
import android.media.AudioFormat;
import android.media.AudioManager;
import android.media.AudioTrack;
import android.util.Log;

import java.nio.ByteBuffer;
import java.util.concurrent.locks.ReentrantLock;

/**
 * The emulator thread: loads the ROM, then runs the core at ~60 fps,
 * converts each frame into a shared ARGB_8888 ByteBuffer and drains the
 * audio ring into an AudioTrack. This is the ONLY thread that runs the
 * core; UI-thread operations (load/save state, flush) take the same
 * {@code coreLock}, so no two native calls ever overlap (the core is NOT
 * thread-safe -- an unprompted onPause flushSave used to race nativeRunFrame
 * and could corrupt state or crash the process).
 */
final class Emulator implements Runnable {
    private static final String TAG = "gba";
    static final int FRAME_W = 240;
    static final int FRAME_H = 160;
    private static final long FRAME_NS = 1_000_000_000L / 60L;
    private static final int AUDIO_SAMPLES_PER_FRAME = 1024; // ring drain cap
    // The core's AudioRing runs at 48 kHz (src/core/audio.hpp). Opening the
    // AudioTrack at a different rate would play audio slow/off-pitch and
    // let the ring back up -- 32768 Hz (the old value) was simply wrong.
    private static final int[] AUDIO_RATES = {48000, 44100, 32768};

    private long handle;
    private final ByteBuffer frameBuf;           // 240*160*4 ARGB, written by native
    private final OnFrame onFrame;               // called on the emulator thread
    private volatile boolean running;
    private Thread thread;
    private AudioTrack track;
    private String title = "";
    private long cycles;
    // Key events arrive on the UI thread (touch); the core is NOT
    // thread-safe, so they are queued and applied on the emulator thread.
    private final java.util.ArrayDeque<int[]> pendingKeys = new java.util.ArrayDeque<>();
    // Serialises EVERY native core call: emulator-thread frame batch vs.
    // UI-thread loadRom/saveState/loadState/flushSave. Join in stop() /
    // destroy() happens WITHOUT this lock, so no deadlock is possible.
    private final ReentrantLock coreLock = new ReentrantLock();

    interface OnFrame { void onFrame(); }

    Emulator(ByteBuffer frameBuf, OnFrame onFrame) {
        this.handle = NativeLib.nativeCreate();
        this.frameBuf = frameBuf;
        this.onFrame = onFrame;
    }

    String getTitle() { return title; }

    /** Load a ROM file; returns true on success (title then available). */
    boolean loadRom(String path) {
        coreLock.lock();
        try {
            // Keys are transient -- release anything held before (re)loading.
            for (int bit = 0; bit < 10; bit++) NativeLib.nativeSetKey(handle, 1 << bit, false);
            final int rc = NativeLib.nativeLoadRom(handle, path);
            if (rc != 0) { Log.w(TAG, "loadRom failed rc=" + rc); return false; }
            title = NativeLib.nativeTitle(handle);
            return true;
        } finally {
            coreLock.unlock();
        }
    }

    /** Flush a dirty cartridge .sav (no-op when never written). */
    void flushSave() {
        if (handle == 0) return;
        coreLock.lock();
        try { NativeLib.nativeFlushSave(handle); } finally { coreLock.unlock(); }
    }

    int saveState(String path) {
        if (handle == 0) return 1;
        coreLock.lock();
        try { return NativeLib.nativeSaveState(handle, path); } finally { coreLock.unlock(); }
    }

    int loadState(String path) {
        if (handle == 0) return 1;
        coreLock.lock();
        try { return NativeLib.nativeLoadState(handle, path); } finally { coreLock.unlock(); }
    }

    void setKey(int mask, boolean pressed) {
        if (handle == 0) return;
        synchronized (pendingKeys) {
            if (pendingKeys.size() < 64) pendingKeys.addLast(new int[]{mask, pressed ? 1 : 0});
        }
    }

    /** Apply queued key changes -- emulator thread only. */
    private void applyPendingKeys() {
        for (;;) {
            int[] kv;
            synchronized (pendingKeys) {
                if (pendingKeys.isEmpty()) break;
                kv = pendingKeys.removeFirst();
            }
            NativeLib.nativeSetKey(handle, kv[0], kv[1] != 0);
        }
    }

    void start() {
        if (thread != null) return;
        running = true;
        thread = new Thread(this, "gba-emulator");
        thread.start();
    }

    void stop() {
        running = false;
        if (thread != null) {
            try { thread.join(2000); } catch (InterruptedException ignored) { Thread.currentThread().interrupt(); }
            thread = null;
        }
        synchronized (pendingKeys) { pendingKeys.clear(); }
        if (track != null) { try { track.stop(); } catch (Exception ignored) {} try { track.release(); } catch (Exception ignored) {} track = null; }
    }

    void destroy() {
        running = false;
        final Thread t = thread;
        if (t != null) {
            try { t.join(5000); } catch (InterruptedException ignored) { Thread.currentThread().interrupt(); }
            if (t.isAlive()) {
                // Still inside native code: freeing the handle now would be
                // use-after-free. Leak it instead -- the process is exiting.
                Log.w(TAG, "emulator thread alive at destroy; leaking handle");
                return;
            }
            thread = null;
        }
        synchronized (pendingKeys) { pendingKeys.clear(); }
        if (track != null) { try { track.stop(); } catch (Exception ignored) {} try { track.release(); } catch (Exception ignored) {} track = null; }
        if (handle != 0) {
            coreLock.lock();
            try { NativeLib.nativeFree(handle); } finally { coreLock.unlock(); }
            handle = 0;
        }
    }

    @Override public void run() {
        openAudio();
        final short[] audio = new short[AUDIO_SAMPLES_PER_FRAME];
        long next = System.nanoTime();
        while (running) {
            long sleepMs;
            // One locked batch: keys + frame + convert + audio. UI-thread
            // ops (loadRom/saveState/...) interleave ONLY between batches.
            coreLock.lock();
            try {
                applyPendingKeys();
                final long frameStart = next;
                cycles += NativeLib.nativeRunFrame(handle);
                NativeLib.nativeConvertFrame(handle, frameBuf);
                onFrame.onFrame();
                drainAudio(audio);
                // Sleep to hold 60 fps (skip sleep if we are already behind).
                next = frameStart + FRAME_NS;
                sleepMs = (next - System.nanoTime()) / 1_000_000L;
            } finally {
                coreLock.unlock();
            }
            if (!running) break;
            if (sleepMs > 0) {
                try { Thread.sleep(sleepMs); }
                catch (InterruptedException e) { Thread.currentThread().interrupt(); break; }
            } else {
                next = System.nanoTime(); // behind schedule: resync
            }
        }
        if (track != null) { try { track.stop(); } catch (Exception ignored) {} }
    }

    private void openAudio() {
        for (final int rate : AUDIO_RATES) {
            try {
                final int minBytes = AudioTrack.getMinBufferSize(rate,
                        AudioFormat.CHANNEL_OUT_MONO, AudioFormat.ENCODING_PCM_16BIT);
                final int bufBytes = Math.max(minBytes, 8192);
                final AudioTrack t = new AudioTrack(
                        new AudioAttributes.Builder()
                                .setUsage(AudioAttributes.USAGE_GAME)
                                .setContentType(AudioAttributes.CONTENT_TYPE_SONIFICATION)
                                .build(),
                        new AudioFormat.Builder()
                                .setSampleRate(rate)
                                .setChannelMask(AudioFormat.CHANNEL_OUT_MONO)
                                .setEncoding(AudioFormat.ENCODING_PCM_16BIT)
                                .build(),
                        bufBytes, AudioTrack.MODE_STREAM, AudioManager.AUDIO_SESSION_ID_GENERATE);
                t.play();
                track = t;
                if (rate != AUDIO_RATES[0]) Log.w(TAG, "audio rate " + rate + " Hz fallback (core runs 48000)");
                else Log.i(TAG, "audio opened at " + rate + " Hz");
                return;
            } catch (Exception e) {
                Log.w(TAG, "audio " + rate + " Hz unavailable: " + e);
            }
        }
        track = null; // video-only, no crash
    }

    private void drainAudio(short[] out) {
        if (track == null) return;
        final int got = NativeLib.nativePollAudio(handle, out);
        if (got > 0) { try { track.write(out, 0, got); } catch (Exception ignored) {} }
    }
}
