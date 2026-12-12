package net.compuai.gba;

import android.app.Activity;
import android.content.Intent;
import android.media.AudioManager;
import android.net.Uri;
import android.os.Bundle;
import android.util.Log;
import android.view.WindowManager;
import android.widget.Button;
import android.widget.TextView;
import android.widget.Toast;

import java.io.FileOutputStream;
import java.io.InputStream;
import java.nio.ByteBuffer;

/**
 * Front-end shell: pick a .gba ROM (SAF), run it fullscreen in landscape,
 * touch controls, save-state save/load, and a cartridge .sav flush on
 * pause/exit (Step 15 gba_flush_save).
 *
 * NOTE: this build has NO androidx (no Gradle). The Activity result is
 * handled via onActivityResult + REQUEST_PICK_ROM to stay on the plain
 * android.jar that aapt2/javac use in the manual pipeline.
 */
public final class EmulatorActivity extends Activity {
    private static final String TAG = "gba";
    private static final int REQ_PICK_ROM = 42;

    private EmuView view;
    private ByteBuffer frameBuf;
    private Emulator emulator;
    private TextView titleView;
    private String romPath;

    @Override protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        setContentView(R.layout.activity_emulator);
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        setVolumeControlStream(AudioManager.STREAM_MUSIC);

        titleView = findViewById(R.id.title);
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
        if (emulator == null) {
            emulator = new Emulator(frameBuf, view);
        }
        if (romPath != null && emulator.loadRom(romPath)) {
            titleView.setText(emulator.getTitle());
            emulator.start();
        }
    }

    @Override protected void onPause() {
        super.onPause();
        if (emulator != null) {
            emulator.flushSave();          // persist dirty cartridge .sav NOW
            emulator.stop();               // pause (thread joined, audio released)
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
            final java.io.File dir = new java.io.File(getFilesDir(), "roms");
            if (!dir.exists() && !dir.mkdirs()) { toast(getString(R.string.copy_failed)); return; }
            String name = uri.getLastPathSegment();
            if (name == null || name.isEmpty()) name = "rom-" + System.currentTimeMillis() + ".gba";
            final java.io.File out = new java.io.File(dir, name);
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

    private java.io.File stateFile() {
        final java.io.File dir = new java.io.File(getFilesDir(), "saves");
        if (!dir.exists()) dir.mkdirs();
        return new java.io.File(dir, "gba.state");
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
}
