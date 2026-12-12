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
shopt -s nullglob
for rom in "$ROOT"/tests/roms/*.gba; do
  name="$(basename "$rom" .gba)"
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
