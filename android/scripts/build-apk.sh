#!/bin/sh
# ============================================================================
# GBA-Emulator Android APK -- manual pipeline (no Gradle), Step 15.
#
#   ./build-apk.sh [aarch64|arm|x86_64|i686|all]   (default: aarch64)
#
# Native side: the gba-emulator CORE sources + android/jni/gba_jni.cpp are
# compiled with the Alpine-edge clang-21 + Termux NDK-sysroot/multilib
# toolchain into lib/<abi>/libgba.so. The core itself is UNTOUCHED: only
# include/gba.h (public API) + the new gba_flush_save are used.
# Java side: plain javac/d8/aapt2 against android.jar (API 34), then
# zipalign + apksigner (keystore android/gba-keystore.p12, pass "gbaemu").
# ============================================================================
set -e
ROOT=/workspace/gba-emulator
AP=/workspace/android-port
MDL=$AP/sysroot-dl/data/data/com.termux/files/usr
JAR=/workspace/gbapk/tools/android.jar
BT=/workspace/apk-project/android-sdk/build-tools/34.0.0
BT35=/workspace/apk-project/android-sdk/build-tools/35.0.0  # zipalign/apksigner (34.0.0 lacks zipalign)
AAPT2=/workspace/aapt2run/aapt2
JDK=/workspace/jdk17
B=$ROOT/android/build
ANDROID_DIR=$ROOT/android
ABI=${1:-aarch64}

# ---- clang toolchain env (verified working, see smoke test) ----
export LD_LIBRARY_PATH="$AP/tc/scudo-malloc/usr/lib:$AP/tc/clang21-libs/usr/lib:$AP/tc/clang21-libs/usr/lib/llvm21/lib:$AP/tc/llvm21-libs/usr/lib:$AP/tc/lld21-libs/usr/lib:$AP/tc/clang21/usr/lib/llvm21/lib:$AP/tc/llvm21/usr/lib/llvm21/lib"
export PATH="$AP/tc/lld21/usr/bin:$PATH"
CLANG="$AP/tc/clang21/usr/lib/llvm21/bin/clang-21 -resource-dir $AP/tc/clang21-headers/usr/lib/llvm21/lib/clang/21"

# ---- per-ABI sysroot: aarch64 uses the assembled $AP/sysroot (smoke-tested);
#      arm/x86_64 get a merged tree (system stubs + crt/C++ runtime). ----
merge_sysroot() { # $1=triple $2=builtins-archive-name
    triple=$1; builtins=$2
    d=$AP/sysroot-$ABI
    if [ ! -d "$d" ]; then
        mkdir -p "$d/usr/lib/$triple"
        ln -sfn "$AP/sysroot/usr/include" "$d/usr/include"
        cp -a "$MDL/opt/ndk-multilib/$triple/lib/." "$d/usr/lib/$triple/" 2>/dev/null || true
        cp -a "$MDL/$triple/lib/." "$d/usr/lib/$triple/"
        cp -a "$MDL/opt/ndk-multilib/cross-compiler-rt/$builtins" "$d/usr/lib/$triple/"
    fi
    echo "$d"
}

case "$ABI" in
    aarch64) TRIPLE=aarch64-linux-android; TARGET=aarch64-linux-android24; SYSROOT=$AP/sysroot
             BUILTINS=libclang_rt.builtins-aarch64-android.a; APK_ABI=arm64-v8a ;;
    arm)     TRIPLE=arm-linux-androideabi; TARGET=armv7a-linux-androideabi24
             BUILTINS=libclang_rt.builtins-arm-android.a; APK_ABI=armeabi-v7a
             SYSROOT=$(merge_sysroot $TRIPLE $BUILTINS) ;;
    x86_64)  TRIPLE=x86_64-linux-android;  TARGET=x86_64-linux-android24
             BUILTINS=libclang_rt.builtins-x86_64-android.a; APK_ABI=x86_64
             SYSROOT=$(merge_sysroot $TRIPLE $BUILTINS) ;;
    i686)    TRIPLE=i686-linux-android;  TARGET=i686-linux-android24
             BUILTINS=libclang_rt.builtins-i686-android.a; APK_ABI=x86
             SYSROOT=$(merge_sysroot $TRIPLE $BUILTINS) ;;
    *) echo "unknown ABI: $ABI"; exit 2 ;;
esac

# ---- 1) compile the GBA core (untouched sources) ----
rm -rf "$B/native-$ABI"; mkdir -p "$B/native-$ABI"
CORE_SRC="apu bios_hle bus cart_save cpu dma gba gba_api machine mmio ppu savestate timers"
for f in $CORE_SRC; do
    $CLANG -target $TARGET --sysroot=$SYSROOT -fPIC -O2 -std=c++17 -w \
        -I$ROOT/include -I$ROOT/src -I$ROOT/src/core \
        -c $ROOT/src/core/$f.cpp -o "$B/native-$ABI/$f.o"
done
# ---- 2) JNI glue ----
$CLANG -target $TARGET --sysroot=$SYSROOT -fPIC -O2 -std=c++17 -w \
    -I$ROOT/include -c $ANDROID_DIR/jni/gba_jni.cpp -o "$B/native-$ABI/gba_jni.o"
# ---- 3) link libgba.so (static C++ runtime; -l: syntax for log stub) ----
$CLANG -target $TARGET --sysroot=$SYSROOT -fPIC -shared -O2 -std=c++17 \
    "$B"/native-$ABI/*.o -o "$B/native-$ABI/libgba.so" \
    -L$SYSROOT/usr/lib/$TRIPLE \
    -lc++_static -lc++abi -lunwind -l:$BUILTINS \
    -nodefaultlibs -lc -lm -ldl -l:liblog.so
file "$B/native-$ABI/libgba.so"

# ---- 4) Java pipeline (aapt2 -> javac -> d8 -> dex into APK) ----
rm -rf "$B/java"; mkdir -p "$B/java/obj" "$B/java/dex" "$B/java/gen"
$AAPT2 compile --dir $ANDROID_DIR/res -o "$B/java/res.zip"
$AAPT2 link -o "$B/java/app.apk" -I $JAR \
    --manifest $ANDROID_DIR/AndroidManifest.xml "$B/java/res.zip" \
    --java "$B/java/gen" --min-sdk-version 24 --target-sdk-version 34
$JDK/bin/javac -encoding UTF-8 -source 8 -target 8 -nowarn \
    -classpath $JAR -d "$B/java/obj" \
    "$B/java/gen/net/compuai/gba/R.java" $(find $ANDROID_DIR/java -name '*.java')
PATH=$JDK/bin:$PATH $BT/d8 --lib $JAR --min-api 24 \
    --output "$B/java/dex" $(find "$B/java/obj" -name '*.class')
( cd "$B/java/dex" && zip -q ../app.apk classes.dex )
# native lib: uncompressed (required for API 23+ direct loading)
mkdir -p "$B/java/lib/$APK_ABI"
cp "$B/native-$ABI/libgba.so" "$B/java/lib/$APK_ABI/libgba.so"
( cd "$B/java" && zip -q -0 app.apk lib/$APK_ABI/libgba.so )
PATH=$JDK/bin:$PATH $BT35/zipalign -f -p 16384 "$B/java/app.apk" "$B/java/app-aligned.apk"

# ---- 5) sign ----
# jdk17 here has no keytool (JRE-ish); reuse the proven dev keystore from
# the GameBoy project (password "gbemu", single self-signed key).
KS=$ANDROID_DIR/gba-keystore.p12
if [ ! -f "$KS" ]; then
    cp /workspace/gboy-android/gbemu-new.p12 "$KS"
fi
PATH=$JDK/bin:$PATH $BT35/apksigner sign --ks "$KS" --ks-type PKCS12 \
    --ks-pass pass:gbemu --key-pass pass:gbemu \
    --out $ROOT/android/GBA-Emulator-$ABI.apk "$B/java/app-aligned.apk"
PATH=$JDK/bin:$PATH $BT35/apksigner verify $ROOT/android/GBA-Emulator-$ABI.apk \
    && echo "BUILD_OK $ROOT/android/GBA-Emulator-$ABI.apk"
