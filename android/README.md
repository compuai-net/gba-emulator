# Android port (Step 16)

Manual-pipeline Android port of the GBA emulator -- **no Gradle**, same
hand-rolled aapt2/javac/d8/zipalign/apksigner flow as the GameBoy project.

## Layout

    android/
      jni/gba_jni.cpp        JNI glue -- includes ONLY include/gba.h + jni.h
      java/net/compuai/gba/  NativeLib, Emulator (thread), EmuView (video),
                             ControlsView (multi-touch), EmulatorActivity
      res/                    layout, strings, theme, launcher icon
      AndroidManifest.xml     net.compuai.gba, minSdk 24, targetSdk 34
      scripts/build-apk.sh    one-shot build: [aarch64|arm|x86_64|all]

## Core boundary (unchanged rule)

The emulator core is **untouched**. The JNI layer touches nothing but the
public `include/gba.h` (Step-14 interactive API + the new `gba_flush_save`
added for this port: flushes a dirty cartridge `.sav` on pause/exit,
no-op when the media was never written).

One `Gba` handle per process, owned by the **emulator thread** (Emulator.java);
the UI threads only read the converted bitmap buffer and feed key masks.
This mirrors the SDL-GUI boundary contract.

## Threading / audio / video

- Emulator thread: `nativeRunFrame` -> `nativeConvertFrame` (direct ARGB
  buffer, B/G/R/A per pixel = `Bitmap.copyPixelsFromBuffer` layout) ->
  `nativePollAudio` -> `AudioTrack` (32.768 kHz mono PCM16), paced at 60 fps.
- EmuView copies the buffer into a 240x160 Bitmap and draws it
  letterboxed, nearest-neighbour.
- ControlsView: D-Pad + A/B/L/R/START/SELECT overlay. Multi-touch contract
  (lesson from gboy-android): on ACTION_MOVE a pointer that misses every
  control is REMOVED from the pointer map (key released) -- pointer IDs are
  never stored as values.
- `onPause`/`onDestroy`: `gba_flush_save` then thread stop -- cartridge
  saves survive process kill.

## Toolchain (no Android SDK/NDK downloadable here)

Alpine-edge clang/lld 21 + Termux `ndk-sysroot`/`ndk-multilib` (API 30)
headers and per-ABI stub libraries, assembled under `/workspace/android-port`:

- aarch64: `$AP/sysroot` (merged tree, smoke-tested)
- arm / x86_64: `scripts/build-apk.sh` builds merged sysroots on demand
  (system stubs + crt + libc++_static/libc++abi/libunwind + builtins)

Link line per ABI: `-static C++ runtime (-lc++_static -lc++abi -lunwind),
-nodefaultlibs -lc -lm -ldl -l:liblog.so -l:libclang_rt.builtins-<abi>-android.a`.
`liblog.so` needs the `-l:` syntax (stub has no `liblog` SONAME alias).

## Build

    sh android/scripts/build-apk.sh aarch64   # or arm / x86_64

Output: `android/GBA-Emulator-<abi>.apk` (signed, `apksigner verify` OK).
Signing reuses the existing dev keystore `/workspace/gboy-android/gbemu-new.p12`
(pass `gbemu`) because this JDK has no keytool; swap in a release keystore
before any real distribution.

## Verified / unverified

- Verified: all 3 ABIs compile+link+sign (BUILD_OK), JNI symbols exported
  (11/11 match NativeLib.java), `libgba.so` Stored (uncompressed) in the APK
  as required for API 23+, desktop suite still green after the
  `gba_flush_save` addition (unit 0 failures, goldens OK, api_test 38/38),
  `gba_flush_save` unit-checked (null -> 1, clean media -> 0).
- **Unverified:** no Android device/emulator available in this VM -- on-device
  run (boot, video, audio, touch, save flush) has NOT been tested.
