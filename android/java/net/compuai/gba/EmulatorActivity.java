package net.compuai.gba;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.Intent;
import android.media.AudioManager;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.util.Log;
import android.view.WindowManager;
import android.widget.TextView;
import android.widget.Toast;

import java.io.File;
import java.io.FileOutputStream;
import java.io.FileWriter;
import java.io.InputStream;
import java.io.PrintWriter;
import java.nio.ByteBuffer;
import java.text.SimpleDateFormat;
import java.util.Date;
import java.util.Locale;

/**
 * Front-end shell: pick a .gba ROM (SAF), run it fullscreen in landscape,
 * touch controls, save-state save/load, and a cartridge .sav flush on
 * pause/exit (Step 15 gba_flush_save).
 *
 * NOTE: this build has NO androidx (no Gradle). The Activity result is
 * handled via onActivityResult + REQUEST_PICK_ROM to stay on the plain
 * android.jar that aapt2/javac use in the manual pipeline.
 *
 * Debuggability (Honor-200 field report): a global uncaught-exception
 * handler writes the full stack trace to a log file AND shows a dialog,
 * so a crash is never silent -- the user can send us the log without adb.
 */
public final class EmulatorActivity extends Activity {
    private static final String TAG = "gba";
    private static final int REQ_PICK_ROM = 42;

    /** Optional launch extra carrying a plain filesystem path to a .gba
     *  ROM, e.g.
     *  am start -n net.compuai.gba/.EmulatorActivity \
     *      --es net.compuai.gba.extra.ROM_PATH /sdcard/Download/game.gba
     *  Missing extra or missing file is silently ignored (SAF picker still
     *  works as before). */
    public static final String EXTRA_ROM = "net.compuai.gba.extra.ROM_PATH";

    private EmuView view;
    private ByteBuffer frameBuf;
    private Emulator emulator;
    private TextView titleView;
    private String romPath;

    @Override protected void onCreate(Bundle savedInstanceState) {
        installCrashHandler(); // FIRST: catch everything below, too
        super.onCreate(savedInstanceState);
        setContentView(R.layout.activity_emulator);
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        setVolumeControlStream(AudioManager.STREAM_MUSIC);

        titleView = findViewById(R.id.title);

        // Optional direct-ROM launch (EXTRA_ROM); ignored if absent/invalid.
        final Intent launch = getIntent();
        if (launch != null) {
            final String p = launch.getStringExtra(EXTRA_ROM);
            if (p != null && new File(p).isFile()) romPath = p;
        }
        view = findViewById(R.id.emu_view);
        frameBuf = view.frameBuffer(); // the view owns the shared direct buffer

        ControlsView controls = findViewById(R.id.controls);
        controls.setKeyListener((mask, pressed) -> { if (emulator != null) emulator.setKey(mask, pressed); });

        findViewById(R.id.btn_rom).setOnClickListener(v -> pickRom());
        findViewById(R.id.btn_save_state).setOnClickListener(v -> saveState());
        findViewById(R.id.btn_load_state).setOnClickListener(v -> loadState());
    }

    @Override protected void onResume() {
        super.onResume();
        try {
            if (emulator == null) {
                emulator = new Emulator(frameBuf, view); // loads libgba.so
            }
            if (romPath != null && emulator.loadRom(romPath)) {
                titleView.setText(emulator.getTitle());
                emulator.start();
            }
        } catch (Throwable t) {
            // A visible message beats a silent crash (e.g. UnsatisfiedLinkError).
            Log.e(TAG, "startup failed", t);
            toast(getString(R.string.start_failed) + ": " + t);
        }
    }

    @Override protected void onPause() {
        super.onPause();
        if (emulator != null) {
            emulator.stop();               // join thread FIRST ...
            emulator.flushSave();          // ... then persist dirty .sav (no race)
        }
    }

    @Override protected void onDestroy() {
        if (emulator != null) { emulator.flushSave(); emulator.destroy(); emulator = null; }
        super.onDestroy();
    }

    // ---- ROM picking via SAF ----
    private void pickRom() {
        final Intent intent = new Intent(Intent.ACTION_GET_CONTENT);
        intent.setType("*/*");
        intent.addCategory(Intent.CATEGORY_OPENABLE);
        try {
            startActivityForResult(Intent.createChooser(intent, getString(R.string.pick_rom)), REQ_PICK_ROM);
        } catch (Exception e) {
            toast(getString(R.string.no_file_picker));
        }
    }

    @Override protected void onActivityResult(int req, int res, Intent data) {
        super.onActivityResult(req, res, data);
        if (req != REQ_PICK_ROM || res != RESULT_OK || data == null || data.getData() == null) return;
        copyToInternal(data.getData());
    }

    private void copyToInternal(Uri uri) {
        try (final InputStream in = getContentResolver().openInputStream(uri)) {
            if (in == null) { toast(getString(R.string.copy_failed)); return; }
            final File dir = new File(getFilesDir(), "roms");
            if (!dir.exists() && !dir.mkdirs()) { toast(getString(R.string.copy_failed)); return; }
            String name = uri.getLastPathSegment();
            if (name == null || name.isEmpty()) name = "rom-" + System.currentTimeMillis() + ".gba";
            final File out = new File(dir, name);
            try (final FileOutputStream fo = new FileOutputStream(out)) {
                final byte[] buf = new byte[64 * 1024];
                int n;
                while ((n = in.read(buf)) > 0) fo.write(buf, 0, n);
            }
            romPath = out.getAbsolutePath();
            if (emulator != null) emulator.stop();
            if (emulator != null && emulator.loadRom(romPath)) {
                titleView.setText(emulator.getTitle());
                emulator.start();
            } else {
                toast(getString(R.string.load_failed));
                titleView.setText(R.string.app_name);
            }
        } catch (Exception e) {
            Log.w(TAG, "copy failed", e);
            toast(getString(R.string.copy_failed));
        }
    }

    private File stateFile() {
        final File dir = new File(getFilesDir(), "saves");
        if (!dir.exists()) dir.mkdirs();
        return new File(dir, "gba.state");
    }

    private void saveState() {
        if (emulator == null || romPath == null) { toast(getString(R.string.no_rom)); return; }
        final int rc = emulator.saveState(stateFile().getAbsolutePath());
        toast(rc == 0 ? getString(R.string.state_saved) : getString(R.string.state_failed));
    }

    private void loadState() {
        if (emulator == null || romPath == null) { toast(getString(R.string.no_rom)); return; }
        final int rc = emulator.loadState(stateFile().getAbsolutePath());
        toast(rc == 0 ? getString(R.string.state_loaded) : getString(R.string.state_failed));
    }

    private void toast(String msg) {
        runOnUiThread(() -> Toast.makeText(this, msg, Toast.LENGTH_SHORT).show());
    }

    // ---- crash reporting (no adb needed) ----
    private void installCrashHandler() {
        final Thread.UncaughtExceptionHandler prev = Thread.getDefaultUncaughtExceptionHandler();
        Thread.setDefaultUncaughtExceptionHandler((t, e) -> {
            try { Log.e(TAG, "FATAL on thread " + t.getName(), e); } catch (Throwable ignored) {}
            try { writeCrashLog(e, t); } catch (Throwable ignored) {}
            try { showCrashDialog(e); } catch (Throwable ignored) {}
            if (prev != null) { try { prev.uncaughtException(t, e); } catch (Throwable ignored) {} }
        });
    }

    private void writeCrashLog(Throwable e, Thread t) {
        final String ts = new SimpleDateFormat("yyyyMMdd-HHmmss", Locale.US).format(new Date());
        File dir = getExternalFilesDir(null);
        if (dir == null) dir = getFilesDir();
        final File out = new File(dir, "crash-" + ts + ".log");
        try (final PrintWriter pw = new PrintWriter(new FileWriter(out))) {
            pw.println("app: GBA-Emulator " + BuildConfig.VERSION_NAME);
            pw.println("time: " + new Date());
            pw.println("device: " + Build.BRAND + " " + Build.MODEL + " (Android " + Build.VERSION.SDK_INT + ")");
            pw.println("thread: " + t.getName());
            e.printStackTrace(pw);
        } catch (Throwable ignored) {
            Log.w(TAG, "crash log not writable", ignored);
        }
        Log.w(TAG, "crash log: " + out);
    }

    private void showCrashDialog(final Throwable e) {
        new Handler(Looper.getMainLooper()).post(() -> {
            try {
                new AlertDialog.Builder(this)
                        .setTitle(R.string.crash_title)
                        .setMessage(e.toString()
                                + "\n\nLogdatei: Android/data/" + getPackageName() + "/files/")
                        .setPositiveButton(android.R.string.ok, null)
                        .show();
            } catch (Throwable ignored) { /* window gone -- log file is enough */ }
        });
    }
}
