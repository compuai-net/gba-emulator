#!/usr/bin/env bash
# Runs gba_cli over every ROM in tests/roms/ and verifies golden outputs
# (trace log, PNG, WAV) byte-for-byte. RECORD=1 re-records the goldens.
set -u
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
CLI="${CLI:-$ROOT/build/gba_cli}"
FRAMES="${FRAMES:-10}"
GOLDEN="$ROOT/tests/golden"
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT
fail=0
if [ ! -x "$CLI" ]; then echo "run-tests: gba_cli not found at $CLI (build first)"; exit 2; fi
# Step 03: MMIO registry unit tests + loop-trace acceptance harness.
TESTS="$ROOT/build/gba_tests"
if [ -x "$TESTS" ]; then
  echo "== gba_tests (unit) =="
  if ! "$TESTS"; then echo "run-tests: unit tests FAILED"; exit 1; fi
else
  echo "run-tests: warning: build/gba_tests missing (build first)"; fail=1
fi
# Step 04: ARM-mode CPU acceptance harness (golden-verified, RECORD=1 re-records).
CPUTESTS="$ROOT/build/gba_cpu_tests"
CPU_GOLDEN="$GOLDEN/cpu_arm.txt"
if [ -x "$CPUTESTS" ]; then
  echo "== gba_cpu_tests (ARM CPU) =="
  if [ "${RECORD:-0}" = "1" ]; then
    "$CPUTESTS" > "$TMP/cpu_arm.txt" && cp "$TMP/cpu_arm.txt" "$CPU_GOLDEN" \
      && echo "   recorded cpu_arm.txt"
  elif [ -f "$CPU_GOLDEN" ]; then
    if "$CPUTESTS" | cmp -s - "$CPU_GOLDEN"; then
      echo "   golden cpu_arm.txt OK"
    else
      echo "   golden cpu_arm.txt MISMATCH"; "$CPUTESTS" | diff - "$CPU_GOLDEN" | head -40; fail=1
    fi
  else
    echo "   no golden for cpu_arm.txt (run RECORD=1 scripts/run-tests.sh)"; fail=1
  fi
  # also surface a hard pass/fail so a CPU regression fails the suite even if a
  # stale golden somehow matched.
  if ! "$CPUTESTS" > /dev/null; then echo "run-tests: gba_cpu_tests FAILED"; fail=1; fi
fi
# Step 05: Thumb-mode + Exceptions acceptance harness (golden-verified).
THUMBT="$ROOT/build/gba_cpu_thumb_tests"
THUMB_GOLDEN="$GOLDEN/cpu_thumb.txt"
if [ -x "$THUMBT" ]; then
  echo "== gba_cpu_thumb_tests (Thumb CPU + exceptions) =="
  if [ "${RECORD:-0}" = "1" ]; then
    "$THUMBT" > "$TMP/cpu_thumb.txt" && cp "$TMP/cpu_thumb.txt" "$THUMB_GOLDEN" \
      && echo "   recorded cpu_thumb.txt"
  elif [ -f "$THUMB_GOLDEN" ]; then
    if "$THUMBT" | cmp -s - "$THUMB_GOLDEN"; then
      echo "   golden cpu_thumb.txt OK"
    else
      echo "   golden cpu_thumb.txt MISMATCH"; "$THUMBT" | diff - "$THUMB_GOLDEN" | head -40; fail=1
    fi
  else
    echo "   no golden for cpu_thumb.txt (run RECORD=1 scripts/run-tests.sh)"; fail=1
  fi
  if ! "$THUMBT" > /dev/null; then echo "run-tests: gba_cpu_thumb_tests FAILED"; fail=1; fi
fi
# Step 06: PPU timing/rendering + DMA engine self-checking harnesses.
PPUT="$ROOT/build/gba_ppu_tests"
if [ -x "$PPUT" ]; then
  echo "== gba_ppu_tests (PPU) =="
  if ! "$PPUT"; then echo "run-tests: gba_ppu_tests FAILED"; exit 1; fi
else
  echo "run-tests: warning: build/gba_ppu_tests missing (build first)"; fail=1
fi
DMAT="$ROOT/build/gba_dma_tests"
if [ -x "$DMAT" ]; then
  echo "== gba_dma_tests (DMA) =="
  if ! "$DMAT"; then echo "run-tests: gba_dma_tests FAILED"; exit 1; fi
else
  echo "run-tests: warning: build/gba_dma_tests missing (build first)"; fail=1
fi
# Step 10: APU sound FIFO + direct-sound playback self-checking harness.
APUT="$ROOT/build/gba_apu_tests"
if [ -x "$APUT" ]; then
  echo "== gba_apu_tests (APU) =="
  if ! "$APUT"; then echo "run-tests: gba_apu_tests FAILED"; exit 1; fi
else
  echo "run-tests: warning: build/gba_apu_tests missing (build first)"; fail=1
fi
# Step 11: Cart saves (SRAM/Flash/EEPROM). Verified by unit tests plus a
# persistence acceptance check: a fresh run must WRITE the save (GREEN banner),
# a second run loading that .sav must find it already present (BLUE banner).
# These ROMs are stateful, so they are intentionally excluded from the golden
# loop below and exercised here instead.
CARTT="$ROOT/build/gba_cart_tests"
if [ -x "$CARTT" ]; then
  echo "== gba_cart_tests (cart saves unit) =="
  if ! "$CARTT"; then echo "run-tests: gba_cart_tests FAILED"; fail=1; fi
  for m in sram flash eeprom; do
    rom="$ROOT/tests/roms/cart_$m.gba"
    if [ ! -f "$rom" ]; then echo "   cart_$m: missing ROM"; fail=1; continue; fi
    sav="$TMP/cart_$m.sav"
    "$CLI" --rom "$rom" --frames "$FRAMES" --sav "$sav" --png "$TMP/cart_$m.fresh.png" >/dev/null 2>&1
    "$CLI" --rom "$rom" --frames "$FRAMES" --sav "$sav" --png "$TMP/cart_$m.reload.png" >/dev/null 2>&1
    fg="$(convert "$TMP/cart_$m.fresh.png"  -format '%[pixel:p{120,20}]' info: 2>/dev/null)"
    rg="$(convert "$TMP/cart_$m.reload.png" -format '%[pixel:p{120,20}]' info: 2>/dev/null)"
    if [ "$fg" = "srgb(0,255,0)" ] && [ "$rg" = "srgb(0,0,255)" ]; then
      echo "   cart_$m: fresh=WRITE(GREEN) reload=PERSIST(BLUE) OK"
    else
      echo "   cart_$m: PERSISTENCE FAIL fresh=$fg reload=$rg"; fail=1
    fi
  done
else
  echo "run-tests: warning: build/gba_cart_tests missing (build first)"; fail=1
fi
# Step 12: Savestates. Verified by a unit harness (round-trip framebuffer
# byte-identical + cycle count identical + loud rejection of wrong-version /
# bad-magic / truncated files) plus a CLI-level acceptance check: save the
# machine state mid-run, restore it into a fresh process, and confirm the final
# framebuffer is byte-identical to an uninterrupted run.
SAVET="$ROOT/build/gba_savestate_tests"
SSROM="$ROOT/tests/roms/scroll.gba"
if [ -x "$SAVET" ] && [ -f "$SSROM" ]; then
  echo "== gba_savestate_tests (savestate round-trip unit) =="
  if ! "$SAVET" "$SSROM"; then echo "run-tests: gba_savestate_tests FAILED"; fail=1; fi
  half=$(( FRAMES / 2 )); rest=$(( FRAMES - half ))
  "$CLI" --rom "$SSROM" --frames "$FRAMES" --png "$TMP/ss.ref.png" >/dev/null 2>&1
  "$CLI" --rom "$SSROM" --frames "$half" --save-state "$TMP/ss.state" >/dev/null 2>&1
  "$CLI" --rom "$SSROM" --load-state "$TMP/ss.state" --frames "$rest" \
        --png "$TMP/ss.restored.png" >/dev/null 2>&1
  if cmp -s "$TMP/ss.ref.png" "$TMP/ss.restored.png"; then
    echo "   savestate CLI round-trip: PNG byte-identical OK"
  else
    echo "   savestate CLI round-trip: PNG MISMATCH"; fail=1
  fi
  rm -f "$TMP/ss.state" "$TMP/ss.ref.png" "$TMP/ss.restored.png"
else
  echo "run-tests: warning: build/gba_savestate_tests or scroll.gba missing"; fail=1
fi
# Step 14: GUI boundary + public front-end API. The boundary check enforces
# "GUI includes nothing but gba.h"; gba_api_tests compiles against gba.h
# ALONE (the boundary compile test) and verifies API==CLI parity, keys
# end-to-end via keys.gba, audio streaming, and API savestate round-trips.
echo "== check-gui-boundary (GUI includes only gba.h) =="
if ! sh "$ROOT/scripts/check-gui-boundary.sh"; then
  echo "run-tests: GUI boundary check FAILED"; fail=1
fi
APIT="$ROOT/build/gba_api_tests"
if [ -x "$APIT" ]; then
  echo "== gba_api_tests (public front-end API) =="
  if ! "$APIT" "$ROOT/tests/roms/scroll.gba" "$ROOT/tests/roms/keys.gba" \
        "$ROOT/tests/roms/psg.gba"; then
    echo "run-tests: gba_api_tests FAILED"; fail=1
  fi
else
  echo "run-tests: warning: build/gba_api_tests missing (build first)"; fail=1
fi
# Optional GUI smoke run (only when gba_gui was built with -DGBA_BUILD_GUI=ON
# into build-gui/; the default core build has no SDL2 dependency):
GUIBIN="$ROOT/build-gui/gba_gui"
if [ -x "$GUIBIN" ]; then
  echo "== gba_gui smoke (headless, SDL dummy drivers) =="
  export SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy
  GUIOK=1
  # 1) pixels: GUI render == CLI render of the same run (scroll.gba, 120 frames)
  "$GUIBIN" "$ROOT/tests/roms/scroll.gba" --frames 120 \
        --screenshot "$TMP/gui_scroll.ppm" >/dev/null 2>&1 || GUIOK=0
  "$CLI" --rom "$ROOT/tests/roms/scroll.gba" --frames 120 \
        --png "$TMP/cli_scroll.png" >/dev/null 2>&1 || GUIOK=0
  convert "$TMP/gui_scroll.ppm" "$TMP/gui_scroll.png" 2>/dev/null || GUIOK=0
  # compare prints "<count> (<percent>)" on stderr -- take the count only.
  ae=$(compare -metric AE "$TMP/gui_scroll.png" "$TMP/cli_scroll.png" null: 2>&1 | sed 's/ .*//' || true)
  if [ "$ae" = "0" ]; then
    echo "   gui==cli pixels: OK (0 differing pixels)"
  else
    echo "   gui==cli pixels: MISMATCH ($ae)"; GUIOK=0
  fi
  # 2) keys at window level: A held -> red backdrop
  "$GUIBIN" "$ROOT/tests/roms/keys.gba" --frames 30 --press A \
        --screenshot "$TMP/gui_keys.ppm" >/dev/null 2>&1 || GUIOK=0
  convert "$TMP/gui_keys.ppm" "$TMP/gui_keys.png" 2>/dev/null || GUIOK=0
  fg=$(convert "$TMP/gui_keys.png" -format '%[pixel:p{120,80}]' info: 2>/dev/null)
  if [ "$fg" = "srgb(255,0,0)" ]; then
    echo "   gui keys: A-held -> red OK"
  else
    echo "   gui keys: FAIL (center pixel $fg)"; GUIOK=0
  fi
  # 3) audio drain path: psg.gba manual pump delivers non-zero samples
  aout=$("$GUIBIN" "$ROOT/tests/roms/psg.gba" --frames 120 2>/dev/null)
  pumped=$(echo "$aout" | sed -n 's/.*pumped=\([0-9]*\).*/\1/p')
  if [ -n "$pumped" ] && [ "$pumped" -gt 0 ]; then
    echo "   gui audio: pumped=$pumped samples OK"
  else
    echo "   gui audio: FAIL (pumped='$pumped')"; GUIOK=0
  fi
  # 4) 60 fps: throttled 600-frame run stays inside the 16.74 ms/frame budget
  t0=$(date +%s%N)
  "$GUIBIN" "$ROOT/tests/roms/scroll.gba" --frames 600 --throttle >/dev/null 2>&1 || GUIOK=0
  t1=$(date +%s%N)
  ms=$(( (t1 - t0) / 1000000 ))
  # 600 frames at ~59.73 Hz need ~10.05 s; allow 10.0-13.0 s (CI jitter slack)
  if [ "$ms" -ge 9800 ] && [ "$ms" -le 13000 ]; then
    echo "   gui throttle: 600 frames in ${ms} ms (~59.7 fps) OK"
  else
    echo "   gui throttle: FAIL (${ms} ms for 600 frames)"; GUIOK=0
  fi
  [ "$GUIOK" = "1" ] || fail=1
  unset SDL_VIDEODRIVER SDL_AUDIODRIVER
else
  echo "== gba_gui smoke: skipped (build-gui/gba_gui missing; configure with"
  echo "   -DGBA_BUILD_GUI=ON -DSDL2_DIR=<sdl2-build> to enable) =="
fi
shopt -s nullglob
for rom in "$ROOT"/tests/roms/*.gba; do
  name="$(basename "$rom" .gba)"
  case "$name" in cart_*) continue;; esac  # stateful; see cart-save section above
  echo "== $name =="
  if "$CLI" --rom "$rom" --frames "$FRAMES" --dump-ewram \
       --trace "$TMP/$name.trace.log" --png "$TMP/$name.png" --wav "$TMP/$name.wav"; then
    for ext in trace.log png wav; do
      g="$GOLDEN/$name.$ext"
      if [ "${RECORD:-0}" = "1" ]; then
        cp "$TMP/$name.$ext" "$g"
        echo "   recorded $name.$ext"
      elif [ -f "$g" ]; then
        if cmp -s "$TMP/$name.$ext" "$g"; then
          echo "   golden $name.$ext OK"
        else
          echo "   golden $name.$ext MISMATCH"; fail=1
        fi
      else
        echo "   no golden for $name.$ext (run RECORD=1 scripts/run-tests.sh)"; fail=1
      fi
    done
  else
    echo "   RUN FAIL"; fail=1
  fi
done
if [ "$fail" -ne 0 ]; then echo "run-tests: FAILURES"; exit 1; fi
echo "run-tests: all ROMs OK (golden-verified)"
