#!/bin/sh
# ============================================================================
# Host-side test battery for the Android port (no device / emulator needed):
#
#  1) jni_host_test: the SHIPPED android/jni/gba_jni.cpp compiled against the
#     host JDK's jni.h and driven through a fake JNIEnv against real ROMs
#     (create/load/run/convert/audio/keys/savestate/flush/free).
#  2) SimMain: the REAL front-end Java sources + REAL JNI glue + REAL core
#     (host libgba.so loaded via System.loadLibrary) with a stubbed Android
#     framework -- full lifecycle incl. touch, multi-touch, save states.
# ============================================================================
set -e
ROOT=/workspace/gba-emulator
JDK=/workspace/jdk17
HT=$ROOT/android/host-test
B=$ROOT/android/build

# ---- 1) host shared library for System.loadLibrary("gba") ----
mkdir -p "$HT/lib"
g++ -shared -fPIC -O2 -std=c++17 \
    -I$ROOT/include -I$ROOT/src \
    -I$JDK/include -I$JDK/include/linux \
    "$ROOT/android/jni/gba_jni.cpp" "$ROOT"/src/core/*.cpp \
    -o "$HT/lib/libgba.so"
echo "host libgba.so built"

# ---- 2) JNI boundary test ----
g++ -O2 -std=c++17 -Wall -Wextra -Wno-unused-parameter \
    -I$ROOT/include -I$ROOT/src -I$JDK/include -I$JDK/include/linux \
    "$ROOT/android/jni/gba_jni.cpp" "$HT/jni_host_test.cpp" "$ROOT"/src/core/*.cpp \
    -o "$B/jni_host_test"
for r in scroll psg keys dummy cart_sram mode3 mode4; do
    echo "----- jni_host_test $r.gba -----"
    "$B/jni_host_test" "$ROOT/tests/roms/$r.gba" 240 || exit 1
done

# ---- 3) full lifecycle simulation ----
rm -rf "$HT/sim-classes"; mkdir -p "$HT/sim-classes"
"$JDK/bin/javac" -nowarn -d "$HT/sim-classes" \
    $(find "$HT/stubs" -name '*.java') \
    "$HT/sim/R.java" "$HT/sim/SimMain.java" \
    $(find "$ROOT/android/java" -name '*.java')
echo "sim compiled"
"$JDK/bin/java" -Djava.library.path="$HT/lib" -cp "$HT/sim-classes" \
    net.compuai.gba.SimMain "$ROOT/tests/roms/scroll.gba"
echo "HOST_TEST: ALL GREEN"
