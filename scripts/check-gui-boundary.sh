#!/bin/sh
# Step 14 acceptance: the GUI process includes NOTHING but gba.h (+ SDL +
# plain system headers). Any core-internal include fails the check -- the
# plan's "GUI touches nothing but gba.h" boundary, enforced in CI.
set -u
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
fail=0
for f in "$ROOT"/src/gui/*.cpp "$ROOT"/src/gui/*.hpp; do
    [ -e "$f" ] || continue
    awk '
      /^[ \t]*#include/ {
        line = $0
        sub(/^[ \t]*#include[ \t]+/, "", line)
        ok = 0
        if (line ~ /^"gba\.h"$/) ok = 1
        else if (line ~ /^<SDL2\//) ok = 1
        else if (line ~ /^<sdl2\//) ok = 1
        else if (line ~ /^<(chrono|cstdint|cstdio|cstdlib|cstring|cerrno|cmath|thread|string|vector|unistd\.h|sys\/time\.h)>$/) ok = 1
        if (!ok) {
          printf "BOUNDARY FAIL: %s: %s\n", FILENAME, $0
          bad = 1
        }
      }
      # a bare <header> line without #include is a malformed include --
      # flag it too (the Step 14 first draft shipped exactly one).
      /^[ \t]*<[^>]+>[ \t]*$/ {
        printf "BOUNDARY FAIL (malformed include, missing #include): %s: %s\n", FILENAME, $0
        bad = 1
      }
      END { exit (bad ? 1 : 0) }
    ' "$f" || fail=1
done
if [ "$fail" -ne 0 ]; then
    echo "check-gui-boundary: GUI include-boundary VIOLATED"
    exit 1
fi
echo "check-gui-boundary: OK (GUI includes only gba.h + SDL + system headers)"
