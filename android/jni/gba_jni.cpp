// Android JNI glue for the GBA core (Step 15).
//
// Boundary contract (same rule as the SDL GUI): this file includes NOTHING
// but the public gba.h (+ jni.h). One Gba handle per native call set; the
// front-end must serialise all calls on ONE thread (see Emulator.java --
// the emulator thread is the only caller of run/convert/poll/state ops).
#include "gba.h"
#include <jni.h>
#include <cstdint>


extern "C" {

JNIEXPORT jlong JNICALL
Java_net_compuai_gba_NativeLib_nativeCreate(JNIEnv*, jclass) {
    return static_cast<jlong>(reinterpret_cast<intptr_t>(gba::gba_new()));
}

JNIEXPORT void JNICALL
Java_net_compuai_gba_NativeLib_nativeFree(JNIEnv*, jclass, jlong jhandle) {
    gba::gba_free(reinterpret_cast<gba::Gba*>(jhandle));
}

JNIEXPORT jint JNICALL
Java_net_compuai_gba_NativeLib_nativeLoadRom(JNIEnv* env, jclass,
                                             jlong jhandle, jstring path) {
    const char* p = env->GetStringUTFChars(path, nullptr);
    const int rc = gba::gba_load_rom(
        reinterpret_cast<gba::Gba*>(jhandle), p ? p : "");
    if (p) env->ReleaseStringUTFChars(path, p);
    return static_cast<jint>(rc);
}

JNIEXPORT jstring JNICALL
Java_net_compuai_gba_NativeLib_nativeTitle(JNIEnv* env, jclass, jlong jhandle) {
    return env->NewStringUTF(gba::gba_get_title(reinterpret_cast<gba::Gba*>(jhandle)));
}

JNIEXPORT jlong JNICALL
Java_net_compuai_gba_NativeLib_nativeRunFrame(JNIEnv*, jclass, jlong jhandle) {
    return static_cast<jlong>(gba::gba_run_frame(reinterpret_cast<gba::Gba*>(jhandle)));
}

// Convert the current 240x160 RGB555 frame into dst: a direct ARGB_8888
// buffer of 240*160*4 bytes in memory order R,G,B,A -- what
// Bitmap.copyPixelsFromBuffer expects for ARGB_8888. Same colour formula as
// the CLI/GUI rgb555_to_rgb888 (GBA word: R = bits 0-4, G = 5-9, B = 10-14).
JNIEXPORT void JNICALL
Java_net_compuai_gba_NativeLib_nativeConvertFrame(JNIEnv* env, jclass,
                                                  jlong jhandle, jobject dst) {
    int w = 0, h = 0;
    const uint32_t* fb = gba::gba_get_framebuffer(
        reinterpret_cast<gba::Gba*>(jhandle), &w, &h);
    if (!fb || w <= 0 || h <= 0) return;
    uint8_t* base = static_cast<uint8_t*>(env->GetDirectBufferAddress(dst));
    if (!base) return;
    const size_t n = static_cast<size_t>(w) * h;
    for (size_t i = 0; i < n; i++) {
        const uint32_t v = fb[i];
        // GBA colour word (GBATEK): R = bits 0-4, G = bits 5-9, B = bits 10-14.
        const uint32_t r5 = v & 0x1Fu;
        const uint32_t g5 = (v >> 5) & 0x1Fu;
        const uint32_t b5 = (v >> 10) & 0x1Fu;
        base[4 * i + 0] = static_cast<uint8_t>((r5 << 3) | (r5 >> 2));
        base[4 * i + 1] = static_cast<uint8_t>((g5 << 3) | (g5 >> 2));
        base[4 * i + 2] = static_cast<uint8_t>((b5 << 3) | (b5 >> 2));
        base[4 * i + 3] = 0xFFu;
    }
}

JNIEXPORT jint JNICALL
Java_net_compuai_gba_NativeLib_nativePollAudio(JNIEnv* env, jclass,
                                               jlong jhandle, jshortArray out) {
    jboolean isCopy = JNI_FALSE;
    jshort* elems = env->GetShortArrayElements(out, &isCopy);
    if (!elems) return 0;
    const jint got = static_cast<jint>(gba::gba_get_audio(
        reinterpret_cast<gba::Gba*>(jhandle),
        reinterpret_cast<int16_t*>(elems),
        static_cast<int>(env->GetArrayLength(out))));
    env->ReleaseShortArrayElements(out, elems, 0);
    return got;
}

JNIEXPORT void JNICALL
Java_net_compuai_gba_NativeLib_nativeSetKey(JNIEnv*, jclass, jlong jhandle,
                                            jint mask, jboolean pressed) {
    gba::gba_set_key(reinterpret_cast<gba::Gba*>(jhandle),
                     static_cast<uint32_t>(mask), pressed == JNI_TRUE);
}

JNIEXPORT jint JNICALL
Java_net_compuai_gba_NativeLib_nativeSaveState(JNIEnv* env, jclass,
                                               jlong jhandle, jstring path) {
    const char* p = env->GetStringUTFChars(path, nullptr);
    std::string err;
    const int rc = gba::gba_save_state(
        reinterpret_cast<gba::Gba*>(jhandle), p ? p : "", &err);
    if (p) env->ReleaseStringUTFChars(path, p);
    return static_cast<jint>(rc);
}

JNIEXPORT jint JNICALL
Java_net_compuai_gba_NativeLib_nativeLoadState(JNIEnv* env, jclass,
                                               jlong jhandle, jstring path) {
    const char* p = env->GetStringUTFChars(path, nullptr);
    std::string err;
    const int rc = gba::gba_load_state(
        reinterpret_cast<gba::Gba*>(jhandle), p ? p : "", &err);
    if (p) env->ReleaseStringUTFChars(path, p);
    return static_cast<jint>(rc);
}

// Flush a dirty cartridge .sav (Step 15 API addition). 0 = ok/no-op, 1 = error.
JNIEXPORT jint JNICALL
Java_net_compuai_gba_NativeLib_nativeFlushSave(JNIEnv*, jclass, jlong jhandle) {
    return static_cast<jint>(gba::gba_flush_save(
        reinterpret_cast<gba::Gba*>(jhandle)));
}

} // extern "C"
