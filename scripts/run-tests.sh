#!/usr/bin/env bash
# Runs gba_cli over every ROM in tests/roms/. Non-zero exit on failure.
set -u
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
CLI="${CLI:-$ROOT/build/gba_cli}"
FRAMES="${FRAMES:-10}"
fail=0
if [ ! -x "$CLI" ]; then echo "run-tests: gba_cli not found at $CLI (build first)"; exit 2; fi
shopt -s nullglob
for rom in "$ROOT"/tests/roms/*.gba; do
  name=$(basename "$rom")
  echo "== $name =="
  if "$CLI" --rom "$rom" --frames "$FRAMES"; then
    echo "   PASS"
  else
    echo "   FAIL"
    fail=1
  fi
done
if [ "$fail" -ne 0 ]; then echo "run-tests: FAILURES"; exit 1; fi
echo "run-tests: all ROMs OK"
