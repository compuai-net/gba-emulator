# Work state

## Goal
Implement the GBA emulator from /workspace/gba-emulator-plan/ (14 steps), test ROM = SpongeBob (U) [hI].
User writes German; replies in German. Standing instruction: keep WORKSTATE / PROJECT_KNOWLEDGE updated
and committed ("Continue and make checkpoints"). Finish a step before stopping.

## Current status
Step 06 IN PROGRESS — acceptances (a) and (b) DONE and golden-verified; (c) SpongeBob title still BLOCKED.
Full suite green: unit 85/85 (64 + 21 new timer checks), ARM 56/56 (45 + 11 halfword/signed-family
cases), Thumb 43/43, PPU 44/44, DMA 20/20; dummy/mode3/scroll goldens byte-identical across separate
process runs (`bash scripts/run-tests.sh` → EXIT=0, "all ROMs OK (golden-verified)").
Timer block corrected in this commit (3 real bugs, see "Timer fix" below) — a prerequisite for the
SpongeBob audio-gate work and for any APU pull-forward.

ACCEPTANCE (a) DONE: Mode-3 homebrew golden — tests/roms/mode3.gba (gen_mode3_test.py, keystone 0.9.2)
fills the 240x160 Mode-3 framebuffer with four colour bands, switches DISPCNT; header valid
(GBAMODE3/AGB3/fixed=0x96/checksum OK). Proves the PPU bitmap path end-to-end, no BIOS.

ACCEPTANCE (b) DONE: smooth scrolling text-BG homebrew — tests/roms/scroll.gba (gen_scroll_test.py).
Mode-0 256-colour text BG0 (charBase 0, screenBase 2 → tilemap at VRAM 0x1000), filled with a
"COMPUAI " marquee of 8x8 glyph tiles; scrolled +4 px every VBlank via BG0HOFS, polled through
DISPSTAT so every offset write lands inside VBlank → smooth, no tearing. Golden-protected:
tests/golden/scroll.{png,trace.log,wav}, byte-identical across separate process runs; 10 frames =
2 808 961 cycles (deterministic). Header GBASCROLL/AGBS/checksum OK.

CPU fix that unblocked (b) (src/core/cpu.cpp): halfword/signed single transfers (LDRH/STRH/LDRSB/LDRSH)
with post-indexed (P=0) or register-offset addressing were mis-dispatched — the post-indexed immediate
form fell outside the b27_24==1 gate and silently no-oped (scroll.gba tilemap fill never stored).
Now: immediate-offset halfword class gated on bits[27:25]=000 + bit22=1 + bits[7:4]∈{B,D,F} (handles
P=0/P=1, pre/post writeback); register-offset halfword branch gated on bit22=0 (no dp fall-through
collision; ARMv4T has no shifted register offset for halfword forms — keystone-verified). 11 new ARM
cases cover post-indexed + register-offset LDRH/STRH/LDRSB/LDRSH; golden tests/golden/cpu_arm.txt
re-recorded (56 cases, checksum 6f9a221054d99193). dummy/mode3 goldens reproduced byte-identical
(re-record produced no diff — the earlier "DIFFERS" alarm was a harness-invocation artifact: the
deadbeef trace lines come from --dump-ewram, which run-tests.sh passes and my manual run did not).

SpongeBob (acceptance (c)) still BLOCKED: the timer fix (d7846b1) got it out of the old HALT loop — it
now boots far (VRAM clear, palette, DISPCNT Mode 4, ~196 KB EWRAM decompress, audio-FIFO DMA feed) —
but the title does NOT render after 30 000 frames (~500 s): the ROM is parked in a loading/audio state
machine (see "SpongeBob boot state"). Rendering it needs the APU (Step 10) or deep RE.

## Done (verified)
- Step 01 (1918407): skeleton, CMake/Ninja, targets, Bus routing, dummy ROM, run-tests.sh.
- Step 02 (978b68e): tracer, PNG/WAV, goldens byte-identical re-runs.
- Step 03 (1c881e0): table-driven MMIO registry (97 GBATEK registers); 64/64 unit checks.
- Step 04 (dcf7914): ARM7TDMI ARM-mode interpreter; 45/45 cases, golden cpu_arm.txt.
- Step 05 (b54b0c3): Thumb mode + exceptions — 43/43, golden cpu_thumb.txt.
- Step 06 (WIP; commits 1c9b809, 660b160, 469932f, d7846b1, b5bc163):
  - Post-BIOS boot state + cart-header parse (cart.hpp) + BIOS shim (bios_shim.inc via gen-bios-shim.py);
    shim IRQ dispatch fixed to read the user handler ptr from 0x03007FFC (660b160).
  - PPU (ppu.cpp): Mode 3/4/5 bitmaps + Mode 0/1 text BGs + 2D OBJ. DMA engine (dma.cpp). CPU STM/LDM
    register<->address slot-symmetry fix (unblocks the IWRAM boot stub).
  - CPU Halt mode + BIOS-less hand-off + audio-ring stall fix (469932f); halt wakes on IE&IF.
  - Timer block TM0–TM3 (preset/control/counter/IRQ, 16-bit + prescaler + cascade) pulled forward from
    Step 08 (d7846b1) — the key to getting SpongeBob out of its HALT wait loop.
  - Step 06(b): scroll.gba homebrew + CPU halfword/signed dispatch fix (f4d1a4e); ARM 45→56.
  - Timer fix (this commit): src/core/timers.cpp + timers.hpp + tests/mmio_test.cpp (test_timers, +21
    checks). Three GBATEK violations fixed, each proven by a failing-then-passing unit check:
    (1) prescaler read from TMxH bits 3-5 (8-entry table) instead of bits 0-1 {F/1,F/64,F/256,F/1024}
        → SpongeBob TM0/TM1 ran at F/1 (8.39 MHz) instead of F/256 → 512-cycle overflow = 32.768 kHz
        sound sample rate; (2) timer IRQ enable tested bit 2 (the cascade flag!) instead of bit 6;
        (3) cascade ("count-up timing") tested bit 1 (prescaler LSB, mask 0x02) instead of bit 2
        (mask 0x04) → prescaler codes 2/3 looked "cascaded" and TM2's real cascade bit was ignored
        → TM2 ran F/1 (1024-cycle IRQ ≈ 274/frame) instead of cascaded from TM1 (1024×512 cycles
        ≈ 1.9/frame ≈ 32 Hz). IF mapping Timer0..3 = bits 3..6 (GBATEK: bit 2 = V-Counter match)
        was already correct and is now unit-pinned. Evidence: debug harness — TM1 IRQ exactly at
        cycle 512; TM2 IRQ exactly at chunk 1024 (524288 cycles), counter walking 1 tick per chunk.
  - Harnesses green: unit 85/85, ARM 56/56, Thumb 43/43, PPU 44/44, DMA 20/20; all goldens byte-identical.

## SpongeBob boot state (current diagnosis)
NB 2026-12-12: this diagnosis was recorded with the BUGGY timer block. The "~106k CNT_H writes /
200 frames" audio re-arm loop rate was TM2 running F/1 (274 IRQ/frame). With the fixed cascade the
TM2 IRQ rate is ≈ 1.9/frame (32 Hz) — the loop dynamics (and possibly the gate itself) must be
re-measured before concluding the APU is required. Re-run pending.
- Boots + loads: post-BIOS init, IWRAM stub, then real game code. Programs timers + audio DMA channels,
  enables IME, sets DISPCNT (Mode 4), clears VRAM, loads a palette, decompresses ~196 KB into EWRAM.
- Steady-state loop (200-frame MMIO histogram): re-arm DMA ch1/ch2 CNT_H (0x400000C6 / 0x400000D2,
  ~106k writes) + read IE|IF (0x40000200) + clear IF (0x40000202). A pure audio-feed loop on the
  Timer2 IRQ. It polls NO key input, NO FIFO level, NO timer counter inside the loop.
- Graphics go ONLY into a VRAM working buffer (0x06014000+, ~2305 non-zero halfwords in 200 frames),
  NEVER into the Mode-4 framebuffer (0x06000000 / 0x0600A000). Nothing is ever blitted to the screen.
- After 30 000 frames (~500 s) the screen is still blank. Hypothesis: the ROM waits for audio playback
  to finish (or drives a loading counter from VBlank) before blitting => needs the APU (Step 10) or deep RE.
- Title screen NOT rendered => Step 06 acceptance (commercial title renders sane) NOT met.

## Facts
- Correct GBA map: EWRAM 0x02000000 (256K), IWRAM 0x03000000 (32K), IO 0x04000000, Palette 0x05000000,
  VRAM 0x06000000, OAM 0x07000000, ROM 0x08000000.
- Semantics derived from keystone/capstone + GBATEK; NOT verified against real ARM hardware (Step 13).
- Toolchain: cmake 3.31.7, ninja, g++ 14.2, python3 + keystone/capstone. Debug = -Wall -Wextra -Werror.
  /tmp may be noexec; build/run from /workspace. nasm NOT installed; tests/asm/ has gen_*.py ROM builders.
- run-tests.sh invokes gba_cli with --dump-ewram; manual trace comparisons MUST include that flag or
  they mismatch the deadbeef EWRAM-selftest trace lines (false "stale golden" alarm, 2026-12-12).

## Next (Step 06)
- Acceptance (steps/step-06-*): (a) Mode-3 homebrew golden PNG — DONE. (b) smooth scrolling text BG
  homebrew — DONE. (c) SpongeBob Mode-4 title renders sane — BLOCKED (audio gate; needs Step 10 APU or RE).
- Options: A) pull the APU (Step 10) forward to satisfy the SpongeBob audio gate; B) accept the partial
  Step 06 ((a)+(b) done, (c) documented as blocked) and move to Step 07.
