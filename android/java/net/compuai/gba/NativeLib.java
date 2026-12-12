package net.compuai.gba;

/**
 * JNI boundary for the GBA core. All native methods mirror the public API
 * in include/gba.h (Step 14/15). ONE Gba handle lives on the emulator
 * thread; every call below must only be made from that thread (the view
 * merely reads out a converted bitmap).
 */
final class NativeLib {
    static { System.loadLibrary("gba"); }

    private NativeLib() {}

    static native long nativeCreate();
    static native void nativeFree(long handle);
    static native int nativeLoadRom(long handle, String path);
    static native String nativeTitle(long handle);
    static native long nativeRunFrame(long handle);
    static native void nativeConvertFrame(long handle, Object dst);
    static native int nativePollAudio(long handle, short[] out);
    static native void nativeSetKey(long handle, int mask, boolean pressed);
    static native int nativeSaveState(long handle, String path);
    static native int nativeLoadState(long handle, String path);
    static native int nativeFlushSave(long handle);
}
