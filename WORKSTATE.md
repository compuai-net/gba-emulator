# Work state

## Goal
Implement the GBA emulator from /workspace/gba-emulator-plan/ (14 steps), test ROM = SpongeBob (U) [hI].
User writes German; replies in German. Standing instruction: keep WORKSTATE / PROJECT_KNOWLEDGE updated
and committed ("Continue and make checkpoints").

## Current status
Step 06 IN PROGRESS — WIP checkpoint (this commit). CPU boot-blocker fixed and verified; full suite
green; SpongeBob boots past the IWRAM boot-stub but still sits in a HALT/idle wait loop — the title
screen is NOT rendered yet. Next: CPU Halt mode + PPU VBlank/HBlank IRQ to break the wait loop.

## Done (verified)
- Step 01 (1918407): skeleton, CMake/Ninja, targets, Bus routing, dummy ROM, run-tests.sh.
- Step 02 (978b68e): tracer, PNG/WAV, goldens byte-identical re-runs.
- Step 03 (1c881e0): table-driven MMIO registry (97 GBATEK registers); 64/64 unit checks.
- Step 04 (dcf7914): ARM7TDMI ARM-mode interpreter; 45/45 cases, golden cpu_arm.txt.
- Step 05 (b54b0c3): Thumb mode + exceptions — 43/43, golden cpu_thumb.txt.
- Step 06 (this commit, WIP):
  - Post-BIOS boot state + cart-header parse (cart.hpp) + BIOS shim (bios_shim.inc via gen-bios-shim.py).
  - PPU (ppu.cpp) + DMA engine (dma.cpp), each with a self-checking harness: PPU 44/44, DMA 20/20.
  - IME is now a pure MMIO register (0x04000208), synced at each instruction boundary (GBA has no EI/DI).
  - **CPU STM/LDM register<->address mapping FIX** (cpu.cpp): the register list maps onto a contiguous
    ascending block of N words, LOWEST register at LOWEST address, for every P/U variant. This fixes the
    SpongeBob IWRAM boot-stub escape (STMDB sp!,{r4-r10,lr} / LDMIA sp!,{r4-r10,pc} are now slot-symmetric;
    previously the ROM ran off into open bus). Verified with a 4-case harness + the full suite. This was
    the blocker that kept the ROM from getting past its first IWRAM stub.
  - tests/asm/cpu_cases.inc + gen_cpu_tests.py regenerated to match the corrected STM/STMDB semantics.
  - NOTE: dummy ROM + dummy.png/.wav goldens re-recorded — the CPU fix + PPU changed the dummy output;
    they are internally consistent (re-run byte-identical) but DIFFER from the Step-05 goldens.

## SpongeBob boot state (at this checkpoint)
- Boots: post-BIOS init runs, the IWRAM stub executes, CPU reaches the 0x03000000+ region (STM/LDM fix).
- Then enters a HALT/idle wait loop: writes HALTCNT (0x04000030)=0 and spins reading a wait-flag that is
  only set by a VBlank interrupt. CPU Halt mode + PPU VBlank IRQ are not wired yet, so the flag never sets
  and the loop never exits. (Forensics: docs/runs/ trace logs, untracked.)
- Title screen NOT rendered => Step 06 acceptance (commercial Mode-0 title renders sane) NOT met.

## Facts
- gba_run still drives the CPU as a frame counter; the PPU dot-machine is not yet fully wired into the
  frame loop / IRQ path (Step 06 WIP).
- Semantics derived from keystone/capstone + GBATEK; NOT verified against real ARM hardware (Step 13).
- Correct GBA map: EWRAM 0x02000000 (256K), IWRAM 0x03000000 (32K), IO 0x04000000, Palette 0x05000000,
  VRAM 0x06000000, OAM 0x07000000, ROM 0x08000000.
- Toolchain: cmake 3.31.7, ninja, g++ 14.2, python3 + keystone/capstone. Debug = -Wall -Wextra -Werror.
  /tmp may be noexec; build/run from /workspace.

## Next (rest of Step 06)
- Break the HALT/idle wait loop: implement CPU Halt mode (pause while IE & IF == 0) and wire the PPU
  dot-machine to raise HBlank/VBlank IRQs (IF bits 0/1) so the wait-flag sets and the loop exits.
- Then: Mode 3/4/5 bitmap + Mode 0/1 text BGs + 2D OBJ sprites; render the SpongeBob title screen.
- Acceptance (steps/step-06-*): Mode-3 homebrew golden PNG; smooth scrolling text; SpongeBob Mode-0 title
  renders sane. Mark DONE only when those pass.
