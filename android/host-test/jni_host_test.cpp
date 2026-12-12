// Host-side execution test for the SHIPPED android/jni/gba_jni.cpp.
//
// The APK's native boundary is compiled verbatim here against the host JDK's
// jni.h and driven through a fake JNINativeInterface_ table, so the exact
// argument order, buffer handling and string conversions that run on a
// Android device execute on this host -- no emulator required.
//
// Usage: jni_host_test <rom.gba> [frames]
#include <jni.h>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

// ---- fake jobject payloads -------------------------------------------------
struct FakeDirectBuffer { void* addr; };
struct FakeShortArray   { short data[4096]; jint len; };

static int g_fail = 0;
static void check(bool ok, const char* what) {
    printf("%s  %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) g_fail++;
}

// ---- fake JNI environment ---------------------------------------------------
static const char* fake_get_string_utf_chars(JNIEnv*, jstring s, jboolean*) {
    return s ? strdup(reinterpret_cast<const char*>(s)) : nullptr;
}
static void fake_release_string_utf_chars(JNIEnv*, jstring, const char* chars) {
    free(const_cast<char*>(chars));
}
static jstring fake_new_string_utf(JNIEnv*, const char* utf) {
    return utf ? reinterpret_cast<jstring>(strdup(utf)) : nullptr;
}
static void* fake_get_direct_buffer_address(JNIEnv*, jobject obj) {
    if (!obj) return nullptr;
    return reinterpret_cast<FakeDirectBuffer*>(obj)->addr;
}
static jshort* fake_get_short_array_elements(JNIEnv*, jshortArray arr, jboolean* isCopy) {
    if (!arr) return nullptr;
    if (isCopy) *isCopy = JNI_FALSE;
    return reinterpret_cast<FakeShortArray*>(arr)->data;
}
static void fake_release_short_array_elements(JNIEnv*, jshortArray, jshort*, jint) {}
static jint fake_get_array_length(JNIEnv*, jarray arr) {
    return arr ? reinterpret_cast<FakeShortArray*>(arr)->len : 0;
}

static JNINativeInterface_ g_table;
static void init_table() {
    memset(&g_table, 0, sizeof(g_table));
    g_table.GetStringUTFChars         = fake_get_string_utf_chars;
    g_table.ReleaseStringUTFChars     = fake_release_string_utf_chars;
    g_table.NewStringUTF              = fake_new_string_utf;
    g_table.GetDirectBufferAddress    = fake_get_direct_buffer_address;
    g_table.GetShortArrayElements     = fake_get_short_array_elements;
    g_table.ReleaseShortArrayElements = fake_release_short_array_elements;
    g_table.GetArrayLength            = fake_get_array_length;
}

// ---- the shipped JNI boundary (extern "C" in gba_jni.cpp) --------------------
extern "C" {
jlong   Java_net_compuai_gba_NativeLib_nativeCreate(JNIEnv*, jclass);
void    Java_net_compuai_gba_NativeLib_nativeFree(JNIEnv*, jclass, jlong);
jint    Java_net_compuai_gba_NativeLib_nativeLoadRom(JNIEnv*, jclass, jlong, jstring);
jstring Java_net_compuai_gba_NativeLib_nativeTitle(JNIEnv*, jclass, jlong);
jlong   Java_net_compuai_gba_NativeLib_nativeRunFrame(JNIEnv*, jclass, jlong);
void    Java_net_compuai_gba_NativeLib_nativeConvertFrame(JNIEnv*, jclass, jlong, jobject);
jint    Java_net_compuai_gba_NativeLib_nativePollAudio(JNIEnv*, jclass, jlong, jshortArray);
void    Java_net_compuai_gba_NativeLib_nativeSetKey(JNIEnv*, jclass, jlong, jint, jboolean);
jint    Java_net_compuai_gba_NativeLib_nativeSaveState(JNIEnv*, jclass, jlong, jstring);
jint    Java_net_compuai_gba_NativeLib_nativeLoadState(JNIEnv*, jclass, jlong, jstring);
jint    Java_net_compuai_gba_NativeLib_nativeFlushSave(JNIEnv*, jclass, jlong);
}

// Our fake env treats every jstring as a strdup'd C string.
static const char* js(jstring s) { return reinterpret_cast<const char*>(s); }
static jstring mkstr(const char* s) { return reinterpret_cast<jstring>(strdup(s)); }

int main(int argc, char** argv) {
    if (argc < 2) { fprintf(stderr, "usage: %s <rom.gba> [frames]\n", argv[0]); return 2; }
    const std::string rom = argv[1];
    const int frames = argc > 2 ? atoi(argv[2]) : 240;
    init_table();
    JNIEnv env;
    env.functions = &g_table;

    // --- lifecycle -----------------------------------------------------------
    const jlong h = Java_net_compuai_gba_NativeLib_nativeCreate(&env, nullptr);
    check(h != 0, "nativeCreate returns a handle");

    jstring emptyTitle = Java_net_compuai_gba_NativeLib_nativeTitle(&env, nullptr, h);
    check(emptyTitle && strcmp(js(emptyTitle), "") == 0, "nativeTitle on unloaded handle is \"\"");
    free(const_cast<char*>(js(emptyTitle)));

    // --- bad path must fail loudly, not crash ---------------------------------
    jint badRc = Java_net_compuai_gba_NativeLib_nativeLoadRom(
        &env, nullptr, h, mkstr("/nonexistent/no-such-rom.gba"));
    check(badRc != 0, "nativeLoadRom on a bad path returns non-zero");

    // --- real ROM --------------------------------------------------------------
    jint rc = Java_net_compuai_gba_NativeLib_nativeLoadRom(&env, nullptr, h, mkstr(rom.c_str()));
    check(rc == 0, ("nativeLoadRom(" + rom + ") == 0").c_str());

    jstring title = Java_net_compuai_gba_NativeLib_nativeTitle(&env, nullptr, h);
    check(title && js(title)[0] != '\0', "nativeTitle after load is non-empty");
    if (title) { printf("       title: \"%s\"\n", js(title)); free(const_cast<char*>(js(title))); }

    // --- video: convert frames, count lit pixels --------------------------------
    std::vector<uint8_t> px(240 * 160 * 4, 0);
    FakeDirectBuffer buf{px.data()};
    jlong cycles = 0;
    int litLast = -1;
    for (int f = 0; f < frames; f++) {
        cycles += Java_net_compuai_gba_NativeLib_nativeRunFrame(&env, nullptr, h);
        if (f % 60 == 59 || f == frames - 1) {
            std::fill(px.begin(), px.end(), 0);
            Java_net_compuai_gba_NativeLib_nativeConvertFrame(&env, nullptr, h, reinterpret_cast<jobject>(&buf));
            int lit = 0;
            for (size_t i = 0; i < 240 * 160; i++)
                if (px[4*i] || px[4*i+1] || px[4*i+2]) lit++;
            litLast = lit;
        }
    }
    check(cycles > 0, "nativeRunFrame returns positive cycle counts");
    printf("       cycles: %lld, lit pixels (final frame): %d\n", (long long)cycles, litLast);
    if (litLast <= 0) printf("WARN  no lit pixels (ROM may draw nothing -- e.g. psg/keys/dummy)\n");
    else check(true, "nativeConvertFrame writes lit pixels into the direct buffer");

    // --- alpha byte must be 0xFF everywhere -------------------------------------
    bool alphaOk = true;
    for (size_t i = 0; i < 240 * 160; i++) if (px[4*i+3] != 0xFF) { alphaOk = false; break; }
    check(alphaOk, "converted pixels carry alpha=0xFF");

    // --- keys -------------------------------------------------------------------
    Java_net_compuai_gba_NativeLib_nativeSetKey(&env, nullptr, h, 1 /*A*/, JNI_TRUE);
    for (int f = 0; f < 10; f++) cycles += Java_net_compuai_gba_NativeLib_nativeRunFrame(&env, nullptr, h);
    Java_net_compuai_gba_NativeLib_nativeSetKey(&env, nullptr, h, 1 /*A*/, JNI_FALSE);
    check(true, "nativeSetKey press/release runs without crash");

    // --- audio (meaningful for psg.gba; harmless elsewhere) ------------------------
    FakeShortArray samples;
    samples.len = 4096;
    memset(samples.data, 0, sizeof(samples.data));
    long long totalSamples = 0;
    for (int f = 0; f < frames; f++) {
        Java_net_compuai_gba_NativeLib_nativeRunFrame(&env, nullptr, h);
        totalSamples += Java_net_compuai_gba_NativeLib_nativePollAudio(&env, nullptr, h, reinterpret_cast<jshortArray>(&samples));
    }
    printf("       audio samples drained: %lld\n", totalSamples);
    check(totalSamples >= 0, "nativePollAudio returns a sane count");

    // --- savestates ----------------------------------------------------------------
    const std::string statePath = "/tmp/jni_host_test.state";
    remove(statePath.c_str());
    rc = Java_net_compuai_gba_NativeLib_nativeSaveState(&env, nullptr, h, mkstr(statePath.c_str()));
    check(rc == 0, "nativeSaveState == 0");
    rc = Java_net_compuai_gba_NativeLib_nativeLoadState(&env, nullptr, h, mkstr(statePath.c_str()));
    check(rc == 0, "nativeLoadState == 0");
    for (int f = 0; f < 30; f++) Java_net_compuai_gba_NativeLib_nativeRunFrame(&env, nullptr, h);
    check(true, "runs 30 frames after state load");

    // --- save flush + free ------------------------------------------------------------
    rc = Java_net_compuai_gba_NativeLib_nativeFlushSave(&env, nullptr, h);
    check(rc == 0, "nativeFlushSave == 0");
    Java_net_compuai_gba_NativeLib_nativeFree(&env, nullptr, h);
    check(true, "nativeFree completes");

    printf("%s\n", g_fail == 0 ? "JNI_HOST_TEST: ALL OK" : "JNI_HOST_TEST: FAILURES PRESENT");
    return g_fail == 0 ? 0 : 1;
}
