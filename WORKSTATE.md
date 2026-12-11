# Work state

## Goal
Implement the GBA emulator from /workspace/gba-emulator-plan/ (14 steps), test ROM = SpongeBob (U) [hI].

## Current status
Step 03 COMPLETE and verified (this commit). Next: Step 04 — CPU: ARM Mode.

## Done (verified)
- Step 01 (1918407): skeleton, CMake/Ninja, targets, Bus routing, dummy ROM, run-tests.sh.
- Step 02 (978b68e): tracer, PNG/WAV, goldens byte-identical re-runs.
- Step 03 (this commit): table-driven MMIO registry (97 GBATEK registers) wired into Bus;
  unit tests 64/64 (build/gba_tests, run via run-tests.sh); loop-trace acceptance harness
  (192+192 MMIO lines, all with PC context); Step 02 goldens still byte-identical;
  clean-build from scratch OK; SpongeBob 5-frame run OK. Docs: docs/mmio-registers.md.

## Facts
- No CPU execution yet: gba_run is a frame counter. Cpu::step declared but unused until Step 04.
- IO dispatch: Bus IS_IO branches -> Mmio::read/write(size). Unknown IO = 0xFF reads / dropped writes.
- IF flags: Mmio::raiseIrq() hook ready for PPU (Step 06); write-1-to-clear implemented+tested.
- Toolchain: cmake 3.31.7, ninja, g++ 14.2, python3. No perl, no nasm. Debug = -Wall -Wextra -Werror.
- /tmp may be noexec for fresh binaries; build/run test binaries from /workspace.

## Next: Step 04 (CPU: ARM Mode)
- Implement Cpu::stepArm in src/core/cpu.cpp (file does not exist yet — cpu.hpp only declares it):
  decode+execute ARM-mode instructions, r13/r14/r15, CPSR, PC=addr+8 pipeline model;
  hook trace.instr() via Cpu::traceInstr; cycle counting.
- Re-verify Step 03 loop-trace criterion with a real loop ROM once instructions execute.
- Read steps/step-04-cpu-arm.md acceptance criteria before committing "done".
