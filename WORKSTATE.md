# Work state

## Goal
Implement the GBA emulator from /workspace/gba-emulator-plan/ (14 steps), test ROM = SpongeBob (U) [hI].
User writes German; replies in German. Standing instruction: keep WORKSTATE / PROJECT_KNOWLEDGE updated
and committed ("Continue and make checkpoints"). Finish a step before stopping.

## Current status
Step 06 IN PROGRESS. Boot + PPU + DMA + timer + halt are implemented, committed, and the full suite is
green. The timer fix (d7846b1) got SpongeBob OUT of its old HALT wait loop: it now boots far — clears
VRAM, loads a palette, sets DISPCNT to Mode 4, decompresses ~196 KB into EWRAM, and feeds audio FIFOs
via DMA. BUT the title screen is still NOT rendered: after 30 000 frames (~500 s of game time) the screen
stays blank — the ROM is parked in a loading/audio state machine (see "SpongeBob boot state"). => Step 06
acceptance NOT met; a scope decision is needed (homebrew goldens vs. pull APU forward vs. Step 07).

## Done (verified)
- Step 01 (1918407): skeleton, CMake/Ninja, targets, Bus routing, dummy ROM, run-tests.sh.
- Step 02 (978b68e): tracer, PNG/WAV, goldens byte-identical re-runs.
- Step 03 (1c881e0): table-driven MMIO registry (97 GBATEK registers); 64/64 unit checks.
- Step 04 (dcf7914): ARM7TDMI ARM-mode interpreter; 45/45 cases, golden cpu_arm.txt.
- Step 05 (b54b0c3): Thumb mode + exceptions — 43/43, golden cpu_thumb.txt.
- Step 06 (WIP; commits 1c9b809, 660b160, 469932f, d7846b1):
  - Post-BIOS boot state + cart-header parse (cart.hpp) + BIOS shim (bios_shim.inc via gen-bios-shim.py);
    shim IRQ dispatch fixed to read the user handler ptr from 0x03007FFC (660b160).
  - PPU (ppu.cpp): Mode 3/4/5 bitmaps + Mode 0/1 text BGs + 2D OBJ. DMA engine (dma.cpp). CPU STM/LDM
    register<->address slot-symmetry fix (unblocks the IWRAM boot stub).
  - CPU Halt mode + BIOS-less hand-off + audio-ring stall fix (469932f); halt wakes on IE&IF.
  - **Timer block TM0–TM3** (preset/control/counter/IRQ, 16-bit + prescaler + cascade) pulled forward from
    Step 08 (d7846b1). This was the key to getting SpongeBob out of its HALT wait loop.
  - Harnesses green: unit 64/64, ARM 45/45, Thumb 43/43, PPU 44/44, DMA 20/20; dummy goldens byte-identical.

## SpongeBob boot state (current diagnosis)
- Boots + loads: post-BIOS init, IWRAM stub, then real game code. Programs timers + audio DMA channels,
  enables IME, sets DISPCNT (Mode 4), clears VRAM, loads a palette, decompresses ~196 KB into EWRAM.
- Steady-state loop (200-frame MMIO histogram): re-arm DMA ch1/ch2 CNT_H (0x400000C6 / 0x400000D2, ~106k
  writes) + read IE|IF (0x40000200) + clear IF (0x40000202). A pure audio-feed loop on the Timer2 IRQ. It
  polls NO key input, NO FIFO level, NO timer counter inside the loop.
- Graphics go ONLY into a VRAM working buffer (0x06014000+, ~2305 non-zero halfwords in 200 frames), NEVER
  into the Mode-4 framebuffer (0x06000000 / 0x0600A000). Nothing is ever blitted to the screen.
- After 30 000 frames (~500 s) the screen is still blank. Hypothesis: the ROM waits for audio playback to
  finish (or drives a loading counter from VBlank) before blitting => needs the APU (Step 10) or deep RE.
- Title screen NOT rendered => Step 06 acceptance (commercial title renders sane) NOT met.

## Facts
- Correct GBA map: EWRAM 0x02000000 (256K), IWRAM 0x03000000 (32K), IO 0x04000000, Palette 0x05000000,
  VRAM 0x06000000, OAM 0x07000000, ROM 0x08000000.
- Semantics derived from keystone/capstone + GBATEK; NOT verified against real ARM hardware (Step 13).
- Toolchain: cmake 3.31.7, ninja, g++ 14.2, python3 + keystone/capstone. Debug = -Wall -Wextra -Werror.
  /tmp may be noexec; build/run from /workspace. nasm NOT installed; tests/asm/ empty (ROMs by script/hand).

## Next (Step 06 — scope decision needed)
- Acceptance (steps/step-06-*): (a) Mode-3 homebrew golden PNG; (b) smooth scrolling text BG; (c) SpongeBob
  Mode-4 title renders sane. Mark DONE only when those pass.
- (c) is blocked pending APU / Step 10 or deep RE. Options:
  A) Build homebrew Mode-3 + scrolling-text goldens (in-scope; proves the PPU end-to-end; needs a GBA asm ROM).
  B) Pull the APU (Step 10) forward to satisfy the audio gate and blit the SpongeBob title.
  C) Accept the partial Step 06 and move to Step 07 (affine).
