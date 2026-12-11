# Work state

## Goal
Implement the GBA emulator from /workspace/gba-emulator-plan/ (14 steps), test ROM = SpongeBob (U) [hI].
User writes German; replies in German. Standing instruction: keep WORKSTATE / PROJECT_KNOWLEDGE updated
and committed ("Continue and make checkpoints").

## Current status
Step 04 COMPLETE and verified (this commit). Next: Step 05 — CPU: Thumb Mode + exceptions.

## Done (verified)
- Step 01 (1918407): skeleton, CMake/Ninja, targets, Bus routing, dummy ROM, run-tests.sh.
- Step 02 (978b68e): tracer, PNG/WAV, goldens byte-identical re-runs.
- Step 03 (1c881e0): table-driven MMIO registry (97 GBATEK registers) wired into Bus; 64/64 unit checks;
  loop-trace acceptance harness; Step 02 goldens unchanged.
- Step 04 (this commit): ARM7TDMI ARM-mode interpreter (src/core/cpu.cpp); 45/45 AntonioND-style cases via
  tests/asm/gen_cpu_tests.py -> cpu_cases.inc -> build/gba_cpu_tests, golden tests/golden/cpu_arm.txt.
  Bus: read32 trace param + ROM word-read (4-byte LE). FIXED an EWRAM/IWRAM routing-swap regression: restored
  the correct GBA map (EWRAM=0x02000000 256K, IWRAM=0x03000000 32K) and moved the CPU test base to the real
  EWRAM 0x02000000 (regenerated cpu_cases.inc, re-recorded cpu_arm golden; dummy goldens still byte-identical).
  Clean build from scratch OK; run-tests.sh all green (unit 64/64 + cpu_arm 45/45 + dummy goldens).

## Facts
- gba_run is STILL a frame-counter placeholder tick — the ARM interpreter is unit-exercised by gba_cpu_tests
  but NOT yet called from the frame loop. Wiring the CPU into gba_run + booting a real ROM = Step 06.
- ARM encodings derived via keystone-engine 0.9.2 + capstone 5.0.7 (host `as` is x86-only); NOT verified
  against real ARM hardware. Multiply field mapping + MRS/MSR/SWP misc discriminators flagged for Step 13.
- Not implemented: BLX (immediate) (keystone encoding collides with conditional B/BL; documented in cpu.cpp);
  RRX has no test case yet. Thumb = Step 05 (stepThumb is a stub; BX sets the thumb flag).
- Bus routing (correct GBA map): EWRAM 0x02000000 (256K), IWRAM 0x03000000 (32K), IO 0x04000000, Palette
  0x05000000, VRAM 0x06000000, OAM 0x07000000, ROM 0x08000000 (mirrored by romSize). BIOS 0x00000000 = open
  bus (not emulated; Step 06).
- Toolchain: cmake 3.31.7, ninja, g++ 14.2, python3 + keystone/capstone under /workspace/.local. Debug =
  -Wall -Wextra -Werror. /tmp may be noexec; build/run test binaries from /workspace.

## Next: Step 05 (CPU: Thumb Mode + exceptions)
- Read /workspace/gba-emulator-plan/steps/step-05-cpu-thumb-exceptions.md acceptance criteria BEFORE claiming
  done. Implement Cpu::stepThumb (16-bit Thumb instruction set) in src/core/cpu.cpp; extend the acceptance
  harness (gen_cpu_tests.py) with Thumb cases + a Thumb golden.
- Exceptions/IRQ per the step-05 plan; wire trace.instr() I-lines (format already in trace.hpp) once a real
  loop executes. Consider wiring Cpu into gba_run only if the plan allows (boot is Step 06).
- Re-verify: clean build + run-tests.sh green + record the new golden.
