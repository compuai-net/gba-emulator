#!/usr/bin/env bash
# Step 13: compatibility + performance sweep. Runs every homebrew test ROM for
# 60 s of gameplay (3600 frames = ~60.3 s at 59.73 Hz) with --bench, and (if
# the commercial test ROM is present and passed via $1) the same for it.
# Homebrew ROMs are the reproducible, repo-owned compatibility list; the
# commercial title is external and never copied into the repo.
set -u
BIN="${BIN:-build-rel/gba_cli}"
FR="${FRAMES:-3600}"
OUT="${OUT:-build/compat}"
mkdir -p "$OUT"
: > "$OUT/summary.txt"

run_one() {
    local rom="$1" label="$2"
    local name; name="$(basename "$rom" .gba)"
    local t0 t1 wall rc
    t0=$(date +%s.%N)
    "$BIN" --rom "$rom" --frames "$FR" --bench \
          --png "$OUT/$name.png" --sav "$OUT/$name.sav" \
          >"$OUT/$name.log" 2>&1
    rc=$?
    t1=$(date +%s.%N)
    wall=$(echo "$t1 $t0" | awk '{printf "%.2f", $1-$2}')
    local bench; bench=$(grep -o 'bench:.*' "$OUT/$name.log" || echo "n/a")
    printf '%-14s rc=%d  %ss  %s\n' "$label" "$rc" "$wall" "$bench" | tee -a "$OUT/summary.txt"
}

for rom in tests/roms/*.gba; do
    run_one "$rom" "$(basename "$rom")"
done

if [ $# -ge 1 ] && [ -f "$1" ]; then
    run_one "$1" "SPONGEBOB(c)"
fi

echo "--- summary ($OUT/summary.txt) ---"
cat "$OUT/summary.txt"
