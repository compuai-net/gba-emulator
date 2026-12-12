// Full-stack lifecycle simulation of the Android front-end:
// REAL app Java sources + REAL JNI glue + REAL core (host libgba.so) +
// stubbed Android framework. Drives: onCreate -> onResume -> SAF pick ->
// ~1s of frames -> touch (D-pad, multi-touch, hit-miss, CANCEL) ->
// save/load state -> onPause -> onResume -> onDestroy.
package net.compuai.gba;

import android.app.Activity;
import android.app.StubViews;
import android.content.Context;
import android.content.Intent;
import android.graphics.Bitmap;
import android.net.Uri;
import android.view.MotionEvent;
import android.widget.Button;
import android.widget.TextView;
import android.widget.Toast;

import java.io.File;
import java.lang.reflect.Field;
import java.nio.file.Files;
import java.nio.file.Paths;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;

public final class SimMain {
    static int fail = 0;
    static void check(boolean ok, String what) {
        System.out.println((ok ? "ok   " : "FAIL ") + what);
        if (!ok) fail++;
    }
    static MotionEvent ev(int action, int idx, int[] ids, float[] xs, float[] ys) {
        return new MotionEvent(action, idx, ids, xs, ys);
    }

    public static void main(String[] args) throws Exception {
        final String romPath = args.length > 0 ? args[0]
                : "/workspace/gba-emulator/tests/roms/scroll.gba";
        final File dir = new File("/tmp/gba-sim-files");
        deleteRecursively(dir);
        dir.mkdirs();
        Context.filesDir = dir;
        final byte[] romBytes = Files.readAllBytes(Paths.get(romPath));
        Context.resolver.data = romBytes;

        // ---- view tree exactly as activity_emulator.xml lays it out ----
        final Context ctx = new Context();
        final EmuView emuView = new EmuView(ctx, null);
        final ControlsView controls = new ControlsView(ctx, null);
        final Button btnRom = new Button(ctx, null);
        final Button btnSave = new Button(ctx, null);
        final Button btnLoad = new Button(ctx, null);
        final TextView title = new TextView(ctx, null);
        StubViews.map.put(R.id.emu_view, emuView);
        StubViews.map.put(R.id.controls, controls);
        StubViews.map.put(R.id.btn_rom, btnRom);
        StubViews.map.put(R.id.btn_save_state, btnSave);
        StubViews.map.put(R.id.btn_load_state, btnLoad);
        StubViews.map.put(R.id.title, title);

        final EmulatorActivity act = new EmulatorActivity();
        act.simOnCreate(null);
        check(true, "onCreate completed without exception");

        act.simOnResume(); // no ROM yet -> handle created, no thread
        check(true, "onResume without a ROM completed");

        Field ef = EmulatorActivity.class.getDeclaredField("emulator");
        ef.setAccessible(true);
        final Emulator em = (Emulator) ef.get(act);
        check(em != null, "Emulator (native handle) created on first resume");

        // observe keys AND forward to the real emulator (what onCreate wired)
        final List<String> keys = new ArrayList<>();
        controls.setKeyListener((mask, pressed) -> {
            keys.add(mask + ":" + pressed);
            em.setKey(mask, pressed);
        });

        // ---- D-pad left, then hit-miss release (the gboy phantom-id lesson) ----
        keys.clear();
        controls.onTouchEvent(ev(MotionEvent.ACTION_DOWN, 0, new int[]{1}, new float[]{100f}, new float[]{475f}));
        check(keys.equals(Arrays.asList("32:true")), "DOWN on D-pad left -> KEY_LEFT(32) pressed, got " + keys);
        controls.onTouchEvent(ev(MotionEvent.ACTION_MOVE, 0, new int[]{1}, new float[]{640f}, new float[]{360f}));
        check(keys.equals(Arrays.asList("32:true", "32:false")), "MOVE off the pad releases (pointer id never stored), got " + keys);
        controls.onTouchEvent(ev(MotionEvent.ACTION_UP, 0, new int[]{1}, new float[]{640f}, new float[]{360f}));
        check(keys.size() == 2, "UP after hit-miss does not double-release, got " + keys);

        // ---- multi-touch: real Android sequence -- finger 1 arrives as
        // ACTION_DOWN, finger 2 as ACTION_POINTER_DOWN (new pointer only). ----
        keys.clear();
        controls.onTouchEvent(ev(MotionEvent.ACTION_DOWN, 0, new int[]{1},
                new float[]{1000f}, new float[]{521f}));
        check(keys.equals(Arrays.asList("2:true")), "first finger on B -> B(2) pressed, got " + keys);
        controls.onTouchEvent(ev(MotionEvent.ACTION_POINTER_DOWN, 1, new int[]{1, 2},
                new float[]{1000f, 1131f}, new float[]{521f, 402f}));
        check(keys.equals(Arrays.asList("2:true", "1:true")), "second finger adds A(1) while B stays held, got " + keys);
        controls.onTouchEvent(ev(MotionEvent.ACTION_POINTER_UP, 1, new int[]{1, 2},
                new float[]{1000f, 1131f}, new float[]{521f, 402f}));
        check(keys.equals(Arrays.asList("2:true", "1:true", "1:false")), "pointer-up releases only its own key (A), got " + keys);
        controls.onTouchEvent(ev(MotionEvent.ACTION_POINTER_UP, 0, new int[]{1, 2},
                new float[]{1000f, 1131f}, new float[]{521f, 402f}));
        check(keys.equals(Arrays.asList("2:true", "1:true", "1:false", "2:false")), "last pointer-up releases B, got " + keys);

        // ---- START + CANCEL ----
        keys.clear();
        controls.onTouchEvent(ev(MotionEvent.ACTION_DOWN, 0, new int[]{3}, new float[]{697f}, new float[]{648f}));
        controls.onTouchEvent(ev(MotionEvent.ACTION_CANCEL, 0, new int[]{3}, new float[]{697f}, new float[]{648f}));
        check(keys.equals(Arrays.asList("8:true", "8:false")), "START press + CANCEL release, got " + keys);

        // ---- shoulders + select ----
        keys.clear();
        controls.onTouchEvent(ev(MotionEvent.ACTION_DOWN, 0, new int[]{4}, new float[]{217f}, new float[]{72f}));
        controls.onTouchEvent(ev(MotionEvent.ACTION_UP, 0, new int[]{4}, new float[]{217f}, new float[]{72f}));
        controls.onTouchEvent(ev(MotionEvent.ACTION_DOWN, 0, new int[]{5}, new float[]{1062f}, new float[]{72f}));
        controls.onTouchEvent(ev(MotionEvent.ACTION_UP, 0, new int[]{5}, new float[]{1062f}, new float[]{72f}));
        controls.onTouchEvent(ev(MotionEvent.ACTION_DOWN, 0, new int[]{6}, new float[]{582f}, new float[]{648f}));
        controls.onTouchEvent(ev(MotionEvent.ACTION_UP, 0, new int[]{6}, new float[]{582f}, new float[]{648f}));
        check(keys.equals(Arrays.asList("512:true", "512:false", "256:true", "256:false", "4:true", "4:false")),
                "L/R/SELECT taps, got " + keys);

        // ---- ROM pick via SAF ----
        final Intent pick = new Intent();
        pick.setData(new Uri("scroll.gba"));
        act.simActivityResult(42, Activity.RESULT_OK, pick);
        check(new File(dir, "roms/scroll.gba").length() == romBytes.length, "ROM copied into internal storage");
        check(String.valueOf(title.getText()).contains("GBA"), "title set from ROM header: " + title.getText());

        // ---- ~1 s of real frames through native -> shadow -> bitmap ----
        Thread.sleep(1000);
        Field bf = EmuView.class.getDeclaredField("bmp");
        bf.setAccessible(true);
        final Bitmap bmp = (Bitmap) bf.get(emuView);
        int lit = 0;
        for (int y = 0; y < 160; y++)
            for (int x = 0; x < 240; x++) {
                final int p = bmp.getPixel(x, y);
                if ((((p >> 16) & 0xFF) | ((p >> 8) & 0xFF) | (p & 0xFF)) != 0) lit++;
            }
        check(lit > 0, "frames reached the Bitmap via shadow+post (lit pixels: " + lit + ")");

        // ---- save / load state through the buttons ----
        btnSave.performClick();
        check(new File(dir, "saves/gba.state").length() > 0, "ST+ wrote a state file");
        check("res:209".equals(Toast.shown.get(Toast.shown.size() - 1)), "save toast = state_saved");
        btnLoad.performClick();
        check("res:210".equals(Toast.shown.get(Toast.shown.size() - 1)), "ST- toast = state_loaded");

        // ---- audio rate: the core ring runs at 48 kHz; the old build
        // opened AudioTrack at 32768 Hz (slow/off-pitch audio + ring backup).
        Field trf = Emulator.class.getDeclaredField("track");
        trf.setAccessible(true);
        final Object trackObj = trf.get(em);
        check(trackObj instanceof android.media.AudioTrack
                        && ((android.media.AudioTrack) trackObj).rate == 48000,
                "AudioTrack opened at core rate 48000 Hz (was 32768)");

        // ---- race stress: hammer save/load/flush/keys from a SECOND thread
        // while the emulator thread runs frames, then 5 rapid pause/resume
        // cycles. The old unprompted onPause flushSave raced nativeRunFrame;
        // coreLock must serialise everything without deadlocking. ----
        final File statePath = new File(dir, "saves/gba.state");
        final boolean[] hammerDone = {false};
        final Thread hammer = new Thread(() -> {
            for (int i = 0; i < 100; i++) {
                em.saveState(statePath.getAbsolutePath());
                em.loadState(statePath.getAbsolutePath());
                em.flushSave();
                em.setKey(1, true);
                em.setKey(1, false);
                try { Thread.sleep(3); } catch (InterruptedException e) { return; }
            }
            hammerDone[0] = true;
        }, "ui-hammer");
        hammer.start();
        hammer.join(8000);
        check(!hammer.isAlive() && hammerDone[0], "state/flush/key hammer completed (no deadlock)");
        check(statePath.length() > 0, "state file survived the hammer storm");
        Field tf2 = Emulator.class.getDeclaredField("thread");
        tf2.setAccessible(true);
        for (int i = 0; i < 5; i++) { act.simOnPause(); act.simOnResume(); }
        check(tf2.get(em) != null, "emulator thread alive after 5x pause/resume storm");

        // ---- pause / resume / destroy ----
        Field tf = Emulator.class.getDeclaredField("thread");
        tf.setAccessible(true);
        act.simOnPause();
        check(tf.get(em) == null, "onPause joined the emulator thread");
        act.simOnResume();
        Thread.sleep(300);
        check(tf.get(em) != null, "onResume restarted the emulator thread");
        act.simOnDestroy();
        check(tf.get(em) == null, "onDestroy stopped the thread");
        check(ef.get(act) == null, "onDestroy cleared the activity reference");

        // ---- EXTRA_ROM direct launch (am start --es ...ROM_PATH ...) ----
        final File directRom = new File(dir, "roms/scroll.gba");
        final EmulatorActivity act2 = new EmulatorActivity();
        act2.simSetIntent(new Intent()
                .putExtra(EmulatorActivity.EXTRA_ROM, directRom.getAbsolutePath()));
        act2.simOnCreate(null);
        act2.simOnResume();
        final Emulator em2 = (Emulator) ef.get(act2);
        check(em2 != null && tf.get(em2) != null,
                "EXTRA_ROM intent created and started the emulator thread");
        check(String.valueOf(title.getText()).contains("GBA"),
                "EXTRA_ROM load set the title again: " + title.getText());
        act2.simOnPause();
        check(tf.get(em2) == null, "EXTRA_ROM activity pauses cleanly");
        act2.simOnDestroy();

        System.out.println(fail == 0 ? "SIM: ALL OK" : "SIM: " + fail + " FAILURES");
        System.exit(fail == 0 ? 0 : 1);
    }

    static void deleteRecursively(File f) {
        if (!f.exists()) return;
        if (f.isDirectory()) { final File[] cs = f.listFiles(); if (cs != null) for (File c : cs) deleteRecursively(c); }
        f.delete();
    }
}
