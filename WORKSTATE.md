# Work state

## Goal
Implement the GBA emulator from /workspace/gba-emulator-plan/ (14 steps), test ROM = SpongeBob (U) [hI].

## Current status
Step 02 COMPLETE and verified (this commit). Next: Step 03 — Bus & full MMIO register dispatch.

## Done (verified this session)
- Step 01 (commits 1918407, 4a2c84f): skeleton, CMake/Ninja, gba_core/gba_cli/gba_gui, Bus memory-map routing, dummy.gba, run-tests.sh. EWRAM region-macro bug fixed.
- Step 02 (this commit): trace.hpp TraceSink (MEM/MMIO + instruction format), Bus isWrite trace flag,
  AudioRing + silence-through-ring, Result.fb (240x160 BGR555 placeholder gradient) + Result.audio,
  CLI --trace/--png/--wav, vendored tools/stb_image_write.h, golden system in run-tests.sh
  (RECORD=1 to re-record; cmp byte-compare; exit 1 on mismatch).
  Acceptance run: RECORD=1 recorded dummy goldens; second run → all 3 goldens OK (byte-identical);
  PNG visually verified; WAV valid; SpongeBob 5-frame run with all outputs OK.
- IMPORTANT correction: an earlier commit (amended to 0218484) had claimed "Step 02 done" in WORKSTATE.md
  BEFORE the code existed. Lesson recorded: verify files+tests exist before checkpoint commits.

## Facts
- No CPU execution yet: gba_run is a frame counter (4,676,560 cycles/frame). Cpu::step/traceInstr unused until Step 04.
- Trace lines today come only from the --dump-ewram scripted self-test (4 MEM lines).
- nasm not installed; tests/asm/ empty (plan wanted a scratch-write test ROM — the self-test covers the plumbing instead).
- Toolchain: cmake 3.31.7, ninja, g++ 14.2, python3. No perl. Debug = -Wall -Wextra -Werror.

## Next: Step 03 (Bus & full MMIO)
- Add register-level dispatch for IO region 0x04000000..0x040003FF per PLAN.md §1.3 / step-03:
  DISPCNT 0x0, STAT 0x4, DISPSTAT, VCOUNT 0x6, BLD* 0x5000000-range is palette-space (0x05000000),
  actually: BGC/BLDC alpha at 0x04000050-0x0400005C? — re-read step-03 + PLAN.md before implementing.
- MMIO reads must return sane defaults (DISPCNT=0, STAT=0, VCOUNT=0...), writes traced via existing MemTraceFn.
- Acceptance: golden trace of a register write/read sequence + MMIO self-test ROM or scripted check.

## Checkpoint discipline (after EVERY step)
1. Run acceptance tests for real (build exit code unfiltered, run-tests.sh, view PNGs).
2. Update PROJECT_KNOWLEDGE.md (durable) + WORKSTATE.md (current state).
3. git commit; publish both checkpoint files.
