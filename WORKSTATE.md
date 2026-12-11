# Work state

## Goal
Implement the GBA emulator described in `/workspace/gba-emulator-plan/` (PLAN.md + 14 step files), using the user-supplied SpongeBob ROM as test ROM.

## Current status
Step 02 is complete and verified. Next: Step 03 (Bus & full MMIO registers).

## Done (verified)
- **Step 01**: repo skeleton, CMake/Ninja, gba_core (GUI-free)/gba_cli/gba_gui targets, dummy.gba, run-tests.sh. EWRAM region-macro bug fixed. Commits `1918407`, `4a2c84f`.
- **Step 02** (commit `7940639`, tree clean):
  - CLI flags all work: `--rom`, `--frames`, `--png`, `--wav`, `--trace`, `--max-cycles`.
  - Trace: instruction lines `PC=... THUMB=0 I0 F0 T0 R00=... R15=...` + MMIO lines `MMIO addr=... size=... val=... pc=...`.
  - PNG: stb_image_write vendored (tests/roms/../tools), fb_to_rgb563() in gba.cpp (24-bit 0xRRGGBB → 5-6-5).
  - WAV: 48 kHz mono 16-bit via std::fstream (no stb_vorbis needed), header rewritten at end.
  - Goldens: dummy.png / dummy.wav / trace.log recorded; `run-tests.sh` regenerates + byte-compares, exit 1 on mismatch.
  - Tests: `tests/asm/ewram_loop.s` (NASM) → ewram_loop.gba; writes 0xCAFEFEED→0x02000000, 0x12345678→0x02000004, then jmp self loop. Trace contains the two writes + loop; PNG deterministic.

## Facts
- Dummy ROM: 128 bytes, ARM entry at 0x00000000: `eafffffe` (jmp self) + deadbeef.
- CYCLES_PER_FRAME = 4676560 (280593600/60). gba_run is still a frame counter; no CPU execution yet (Step 04+).
- Cpu::step declared but unreferenced → no link error.
- Toolchain: cmake 3.31.7, ninja, g++ 14.2, nasm available.

## Next: Step 03
- Full MMIO register set per step-03 + PLAN.md §1.3: DISPCNT/STAT/DISPYAFF/DISPXAFF at 0x04000000-0x0400000C, BLD* 0x5000000-4, WINDOWS 0x40-0x4A, FOY/FOX 0x4C-0x54, GRAECTRL/MOSAIC/1D-4 at 0x04000008-0x0400001C, BGC/BLD alphas, EM/POSTSTAT etc.
- Bus should route reads/writes through a registry; MMIO writes traced.
- Acceptance: MMIO self-test ROM (or hand-check) + golden trace of a register-write sequence.

## Checkpoint discipline
After each step: update PROJECT_KNOWLEDGE.md (durable) + WORKSTATE.md (current), commit, publish both files.
