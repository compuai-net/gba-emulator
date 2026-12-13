# Work state

## Goal
Implement the GBA emulator from /workspace/gba-emulator-plan/ (14 steps), test ROM = SpongeBob (U) [hI].
User writes German; replies in German. Standing instruction: keep WORKSTATE / PROJECT_KNOWLEDGE updated
and committed ("Continue and make checkpoints"). Finish a step before stopping.

**Session 2026-12-13 (b): SpongeBob ROM = broken dump — RESOLVED.** User verified
the commercial test-ROM copy (`/workspace/sb.gba`, "SpongeBob BfBB (U) [hI]") is
broken. Emulator-side corroboration: cart header `checksum=BAD` since the first
run. Consequences: (1) the Step-15 loading hang (e1802d3) and the Rust-port
"crash after a few seconds" / "wrong colours" reports trace back to the
corrupted dump, NOT the emulator — C++ and Rust cores run this file
faithfully and identically (600-frame PNG pixel-identical C++ CLI vs Rust
CLI; Rust GUI headless == CLI; exact cycle totals; Rust 16–23 % faster).
(2) Rust-port Phase 7 is unaffected: its 11/11 golden sweep never used this
ROM (commercial ROMs live outside git by policy). (3) Compatibility
conclusions from this file are void until re-tested with a verified clean
dump. No emulator code changes this session.

**Step 07 affine BG2/BG3 DONE and golden-verified this commit.** Mode 1 (BG0/BG1 text + BG2 affine) and
Mode 2 (BG2+BG3 affine) now render rotated/scaled backgrounds: A-D matrices (BG2PA..BG3PD, s16 Q8.8 @
0x4000020-0x36), reference points (BG2X/Y, BG3X/Y, s32 bits 0-27 @ 0x28-0x3E), per-scanline internal-register
model (line origin = ref + line*(dmx,dmy)), 1-byte map entries (tile 0-255, no flips), 8bpp tiles (256 colours /
1 palette per GBATEK), overflow wraparound (BGCNT bit 13) or transparency, priority + window masks + brightness
effects shared with the text-BG path. 22 new PPU unit checks (66 -> 88) validated against an independent
GBATEK-formula reference model. Homebrew animated ROM `tests/roms/affine.gba` (`tests/asm/gen_affine_test.py`):
Mode 2, BG2 = 45-degree rotated red stripes (PA/PD=181, PB=-181, PC=181) sliding +1 source px per VBlank
(BG2X += 256), BG3 = 2x-magnified green stripes (PA/PD=128), black backdrop; golden recorded. All previous
goldens byte-identical (suite SUITE_EXIT=0).
Earlier this line: Step 07 windows + colour effects + CLI PNG R/B-swap fix (commit 45d544f); Step-10 APU
sound-window fix (3a164a1); Step-06 SWI/LR-clobber fix (943b4d4).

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

## SpongeBob boot state (post-timer-fix re-measurement, 2026-12-12)
Supersedes the buggy-timer diagnosis. Re-ran the 200-frame trace after the timer
correctness fix (4b7b9ff) — the "Re-run pending" item below is now DONE. The steady
state is NOT the old "audio-feed loop on Timer2 IRQ" and NOT a clean audio gate.
Findings (sb_trace_fixed.log, frames=200):
- IRQ STORM: ~1,051,837 IRQ-handler invocations (handler writes 0xbb) / 200 frames
  ~= 5,259 IRQ/frame (~315 kHz) vs VBlank 60 Hz. It matches the game-loop iteration
  rate (~5,277/frame): EVERY loop iteration takes an IRQ. Trampoline dispatches
  (shim reads 0x160) = 1,047,259 — consistent.
- Mechanism: pollIrq (cpu.cpp:160) fires on (IE & IF) != 0; entry sets CPSR.I, the
  return restores it. The game writes IF (0x4000202) ONCE at boot (IF=0x1, VBlank
  bit) and NEVER again in steady state; its handler (0x3003d30 via shim ptr
  0x3007ffc) writes 0x0->0x90000 / 0xbb->0x92239, NOT IF. The VBlank IF bit stays
  set => the IRQ re-fires at every boundary => storm. Real HW would behave the same
  unless the game clears IF elsewhere; suspect the BIOS-less shim / hand-off or an
  IF set-vs-clear mismatch in our PPU/Bus. NOT yet root-caused.
- Corrupt state: the IRQ trampoline (shim 0x140) PUSHes to a CART-space "stack"
  (SP~0x8659851b); LR_irq=0xfff70003 (garbage). The game writes 0xa5 bytes to a
  decrementing address (0x86598657 -> 0x9ff13cf over the run) and fills a job struct
  {0,0,src=0x300a5c8,dst=0x2007895,len=0x150} at 0x3007fe8 each iteration.
- Memory activity IS present: VRAM writes 551,670; EWRAM writes 563,293 (boot-time
  clear/palette/decompress + some steady-state). The Mode-4 framebuffer is still not
  blitted => title not rendered.
- Sound IS configured at boot: DMA1 IWRAM 0x03000000->FIFO_A 0x40000A0, DMA2 IWRAM
  0x03000400->FIFO_B 0x40000A4 (CNT_H 0xB640), SOUNDCNT_H=0xDA06, SOUNDCNT_X=0x80.
  But steady state never re-arms the sound DMA and the IRQ storm dominates, so an APU
  alone will NOT unblock (c).
CONCLUSION: (c) is blocked by the IRQ storm / interrupt delivery (and the corrupt
SP/pointers), NOT by the missing APU. The APU pull-forward (option A) is not
supported by this evidence. Next lever: root-cause the IRQ storm (which IF bit, who
sets/clears it; shim vs PPU vs Bus), then re-assess. Deep RE / Step 10 APU remain
fallbacks.

## IRQ storm ROOT-CAUSED (2026-12-12)
Supersedes the "NOT yet root-caused" IRQ-storm analysis above. Root cause found by
disassembly + step-level tracing of the SpongeBob IWRAM code (12 diagnostic harnesses
/workspace/irqdiag*.cpp; pre-overwrite originals saved to /workspace/dump_*.bin).

The storm = the game's SOFTWARE AUDIO MIXER running away and overwriting the VBlank
IRQ handler in IWRAM:
1. Audio engine (IWRAM `mix_channel` @ 0x3004aa8, called from @ 0x3004c64) calls the
   software stereo resampler @ 0x30049d0. It reads samples from EWRAM 0x2007895 and
   mixes into dst=0x3000800 (IWRAM) with volume coeffs r8=12 / r7=4 (this is the same
   job struct {..,dst=0x2007895,..} seen in the earlier trace).
2. The resampler's loop-exit counter `lr` (the "sample count" arg, sourced from the
   caller's [fp,#-0x30]) is **0**. The loop's only real exit is `subs lr,#1 / bne`;
   lr=0 wraps to 0xFFFFFFFF => ~4e9 iterations instead of a few hundred. (cmp/bge and
   subs/bne verified CORRECT by step-trace — the runaway is DATA-driven, not a CPU
   mis-execution.)
3. Every iteration writes a stereo pair (`strh [r4]` + `strh [r4,#2]`) then `r4 += 4`.
   The dst pointer ploughs up through IWRAM.
4. At frame ~6 (~cycle 1.71M) r4 reaches 0x3003d00 — the IRQ-handler region — and
   overwrites the VBlank dispatcher at 0x3003d30 (handler ptr 0x3007ffc -> 0x3003d30)
   with audio sample bytes ("garbage" instructions e3632f49 / e21b7f4a / ...).
5. VBlank IRQ -> jump to 0x3003d30 -> the garbage handler never clears the VBlank IF
   => ~315 kHz storm, >1M handler invocations / 200 frames. (Explains the earlier
   "handler writes 0xbb / never writes IF" and the corrupt-SP observations.)

Count=0 origin: `count = min([audio_struct+0x12c], max_samples)`; the guard
`cmp r6,#0 / ble skip` (0x3004c50-60) only checks max (r6), NOT availability. The
"available samples" field [arg0+0x12c] reads **0** in our emulator => mix_channel(0) is
still called => runaway.

VERDICT: **EMULATOR BUG, not a game bug.** SpongeBob BfBB is a released, playable
title; on real hardware / accurate emulators the available-samples field is non-zero,
the mix terminates after a few hundred samples, and dst never nears 0x3003d00. Our
emulator's audio-engine state (the +0x12c field) is wrong/zero.

NEXT LEVER: find WHY [audio+0x12c] is 0 — i.e. how the game's audio engine tracks
"samples available" (audio-DMA/FIFO feed vs. a software counter) and why our emulation
leaves it at 0. Candidate: incomplete audio-DMA/FIFO feeding (ties to the Step 10 APU
work) or a state field we never update. Diagnostic instrumentation (Timers::ovfTotal)
added for this investigation; full suite still green (unit 85/85, ARM 56/56, Thumb 43/43,
PPU 44/44, DMA 20/20, goldens byte-identical).

### Step 06 SWI/Div fix (RESOLVED, 2026-12-12)
The IRQ storm is FIXED by a CPU-side bug — NOT the audio-DMA/FIFO feed the earlier analysis
suspected. Root cause of count=0: the ARM SWI dispatch gate was `b27_24==0xE` (the
*data-processing* region) instead of `0xF`, so EVERY SWI fell through and was silently
ignored as a data-processing op. SpongeBob's IWRAM audio driver computes its sample-ring
chunk size with `swi #0x60000` (SWI #6 = Div); the ignored SWI left the chunk size at 0
=> resampler `lr`=0 => `subs lr,#1 / bne` wraps to 0xFFFFFFFF => ~4e9-iteration runaway =>
the VBlank-handler overwrite => storm. (The earlier "[audio+0x12c]=0 via incomplete
audio-DMA/FIFO" hypothesis was a mis-attribution; the Div result feeds that field.)

Fix (src/core/cpu.{cpp,hpp}, src/core/bios_shim.inc, scripts/gen-bios-shim.py,
tests/cpu_thumb_test.cpp, tests/golden/cpu_thumb.txt):
- ARM SWI gate `0xE`->`0xF`; on SWI, if the number byte `((w>>16)&0xFF)==6` call native
  `svcDiv()` (r0=Number, r1=Divisor -> r0=q trunc-toward-0, r1=rem sign-of-dividend,
  r3=|q|; div-by-zero leaves regs unchanged; INT32_MIN/-1 wraps to 0x80000000).
- Thumb SWI (`cond==0xF`, `imm8==6`) -> same `svcDiv()`.
- BIOS-shim vector 0x008 (SWI) changed from `b .` (hang) to `movs pc, lr` (no-op return);
  vector table corrected to the real GBA layout (0x000 Reset, 0x004 UND, 0x008 SWI,
  0x00C PAbort, 0x010 DAbort, 0x014 resv, 0x018 IRQ, 0x01C FIQ). The native Div result
  survives because svcDiv() runs in the CPU *before* the 0x08 vector is fetched and r0-r3
  are unbanked across the USR<->SVC switch.
- +2 golden hand cases (hand_svc_div_arm: 65536/126 -> q=520, rem=16, |q|=520;
  hand_svc_div_thumb: -7/2 -> q=-3, rem=-1, |q|=3).

A/B PROOF (gba_cli, SpongeBob, trace pc/addr write counts):
- pre-fix HEAD, 8 frames: 20,196 MEM-W in the runaway resampler range 0x3004a14-0x3004a54
  PLUS 192 MEM-W overwriting the IRQ-handler region 0x3003d00-0x3003dff (the VBlank-handler
  overwrite) = storm present.
- post-fix, 30 frames: 0 MEM-W in the runaway range; audio-init range 0x30049d0-0x3004e60
  = 360 (bounded). 300 frames = exactly 84,268,800 cycles (300 x 280,896), no hang/runaway.
Full suite green (run-tests.sh EXIT=0): unit 85/85, ARM golden OK, Thumb golden OK (+2 cases),
PPU 44/44, DMA 20/20, dummy/mode3/scroll goldens byte-identical.

TITLE (acceptance c) STILL BLOCKED: with the storm fixed the game boots cleanly (no IWRAM
corruption) but the commercial title still does NOT render — 100% white framebuffer at
1200 frames (~20 s). It remains parked in the loading/audio state machine; unblocking (c)
needs the APU (Step 10) audio-sample feed. The storm fix was necessary (clean boot) but not
sufficient for (c).

### Step 06 SWI/LR-clobber fix + non-SVC boot mode (DONE, verified 2026-12-12)
**ROOT CAUSE (SpongeBob title freeze #2):** the retail BIOS-call wrapper
`bl 0x3004d40; ...(0x3004d40): swi #6; mov pc, lr` loops forever when the game boots in
SVC mode. `bl` sets LR_svc = return-addr; the SWI (also SVC) overwrites LR_svc with the
SWI's own return-addr -> `mov pc, lr` branches back into the wrapper -> infinite loop.
The Steps 04/05 CPU harnesses never hit this because they run main code in USER mode
(SWI crosses USER->SVC, so the link survives).

**FIX (src/core/cpu.cpp + cpu.hpp):**
1. Per-mode r14 (LR) bank `r14Bank[6]` + `switchMode()`: every mode change banks the
   outgoing LR and loads the incoming mode's LR. r13 (SP) deliberately NOT banked
   (enterException never writes it; a single SP is correct for this BIOS-less design;
   per-mode stacks are Step 13 real-BIOS scope). enterException / restoreCpsrOnReturn
   now route through switchMode / bank-restore.
2. Boot mode SVC (0x13) -> USER (0x10) (+ IRQ/FIQ masked), env-overridable via
   GBA_BOOT_MODE for A/B testing. Matches the CPU harnesses' USER-mode design and lets
   the SWI cross modes so the banked LR_usr survives.

**VERIFY:** full suite green (`scripts/run-tests.sh` EXIT=0): unit 85/85, cpu_arm +
cpu_thumb goldens byte-identical (those tests set cpsr manually -> banking is
transparent), PPU 44/44, DMA 20/20, APU 27/27, dummy/mode3/scroll goldens byte-identical
(the trace captures only MEM events, no cpsr -> the boot-mode change is golden-safe).

**SPONGEBOB EFFECT:** the SWI-wrapper loop is GONE (0x3004d40 refs: thousands -> 3). The
game now runs real IWRAM code: VRAM clear (0x5000000=0xffffffff), DMA2/DMA3 setup, and its
audio driver (DMA2CNT_H 0xb640/0x0 re-arm loop over an IWRAM ring buffer at
0x3007f5c-0x3007f78; sound FIFO 0x40000a0 still untouched -> DMA2 not delivering yet).
Render changes from 100%-white to a mauve backdrop with partial white shapes
(/workspace/sponge_user.png) — the game paints further but is STILL parked in the
loading/audio state machine; the full title is NOT yet reached. Env-gated diagnostic
scaffolding kept (off by default, golden-safe): GBA_TRACE_INSTR (full instruction trace)
+ GBA_HEARTBEAT (periodic PC/sp print) in gba.cpp.

### Step 10 APU sound-window fix (DONE, verified 2026-12-12)
**ROOT CAUSE:** the Step-10 APU (pulled forward) was implemented at a WRONG MMIO
window. apu.cpp used `kSndBase=0x4000600 .. kSndEnd=0x4000640` with Game-Boy-style
register names (NR10/NR50/NR52), and bus.cpp routed only `0x4000600-0x400063F` to the
APU. The REAL GBA sound block (per the GBATEK-derived MMIO registry, and confirmed by
the cart's own writes) is **0x4000060-0x40000AF**: SOUND1-4CNT 0x60-0x7C, SOUNDCNT_L/H/X
0x80/0x82/0x84, FIFO_A/B 0xA0/0xA4. SpongeBob writes SOUNDCNT_X=0x80 (master enable) at
0x4000084 and DMA2-targets FIFO_B at 0x40000A4 -- both fell through to the passive MMIO
registry and NEVER reached the APU. Result: master stayed off -> `fifoLow()` returned
false -> `triggerSpecial()` never ran the sound DMA -> the FIFO was fed 0 samples.

**FIX:** re-pointed the APU to the real window -- apu.cpp constants (kSndBase 0x60,
kSndEnd 0xB0, kSndCntL/H/X 0x80/0x82/0x84, kSndBias 0x86, kFifoA/B 0xA0/0xA4), bus.cpp
read+write routing (6 sites: 0x4000600-0x400063F -> 0x4000060-0x40000AF), and the APU
unit-test addresses. The vestigial IS_IO upper bound (0x4000640) is left in place
(harmless unused region).

**VERIFY:** run-tests.sh EXIT=0 -- APU tests 27/27 (re-addressed), all other suites +
dummy/mode3/scroll goldens byte-identical (those ROMs never touch the sound window).
**SpongeBob:** sound-FIFO feed 0 -> 71,971 writes/300 frames; WAV audible (maxabs 32768,
32053/48000 non-zero). The game now runs its audio driver for real -- but the DISPLAY is
unchanged (still the mauve loading backdrop + partial shapes at 300 AND 1500 frames; the
ROM keeps painting ~407K VRAM writes + audio but never transitions to the title). The
remaining blocker is the loader state machine, not audio.

### Step 07 windows + colour special effects (DONE, verified 2026-12-12)
- `src/core/ppu.hpp` / `ppu.cpp`: per-scanline window-region classification. `computeWinMasks(line, dc, wm)`
  builds a `WinMask bg/obj/effect` array across the 240 px line: outside both windows -> WINOUT mask; inside
  WIN1 -> WIN1 mask; else inside WIN0 -> WIN0 mask (WIN1 has priority). Window enable = DISPCNT bits 13/14
  (WIN0/WIN1) and bit 15 (window master / OBJ-to_WIN1). WIN0H/WIN1H carry X1 (bits 8-15) and X2+1 (bits 0-7);
  WIN0V/WIN1V carry Y1 (bits 8-15) and Y2+1 (bits 0-7); a window is active when Y1 <= line < Y2 and X1 <= x < X2.
- Colour special effects: BLDCNT (0x50) selects target(s) (BG0..BG3 / OBJ / WIN / BACKDROP) and effect (0 none,
  1 brighten, 2 darken); BLDALPHA (0x52) EVA/EVB 5-bit blend coefficients for mode 3 (alpha); BLDY (0x54) EVY
  for mode 0 (fade to black/white). `Ppu::applyFade(col, mode, evy)` implements the GBATEK brightness formula;
  applied per-pixel only where the window mask's `effect` bit is set (so effects can be window-gated).
- `tests/ppu_test.cpp`: +22 checks (66 total) — window inside/outside masking, WIN1-over-WIN0 priority,
  window-off allow-all, brighten/darken/alpha/evy effect math, effect window-gating.
- `tests/roms/winfx.gba` + `tests/asm/gen_winfx_test.py`: homebrew ROM, Mode-0 BG0 solid red (palette 0x001F),
  blue backdrop (0x7C00), WIN0 rectangle (X 64..176, Y 48..112) with brighten enabled inside -> white rect over
  blue backdrop. Header GBAWINFX/AGBW/checksum OK. Golden recorded (png/trace.log/wav).
- **Converter fix** (`src/cli/main.cpp`): `bgr555_to_rgb888` -> `rgb555_to_rgb888`; bits 0-4 now map to RED
  (was blue), matching GBA hardware + `Ppu::applyFade`. Pure R<->B swap; only mode3.png golden changed and was
  re-recorded (verified pixel-exact swap, 0 non-swap diffs). dummy/scroll PNGs unchanged (grayscale/empty fb).

### Step 07 affine BG2/BG3 (DONE, verified 2026-12-12)
- **Register map (GBATEK-verified, problemkaputt.de/gbatek.htm "GBA I/O Map" + "LCD I/O BG Rotation/Scaling"):**
  BG2 PA/PB/PC/PD = 0x4000020/22/24/26 (s16, bits 0-7 fractional, 8-14 integer, 15 sign); BG2X/Y = 0x28/0x2C
  (s32, bits 0-27 used: 8 fractional + 19 integer + sign); BG3 mirrors at 0x30-0x3E. NOTE: an early working
  note claimed "0x1000-0x101F" — that is WRONG (NDS-style); the GBA window is 0x20-0x3E. The MMIO registry
  (scripts/io_regs.json -> mmio_table.inc, Step 03) already covered all 12 entries (2-byte W for PA-PD, 4-byte
  W for X/Y; byte-wise writes land in the raw storage the PPU reads via io16/io32 halves).
- **Math (GBATEK):** screen pixel (x, line y): source = ((BGx + x*PA + y*PB) >> 8, (BGy + x*PC + y*PD) >> 8),
  Q8.8 fixed point, arithmetic shift = floor. Internal-register model per GBATEK: reference latched at VBlank,
  incremented by (dmx,dmy) per scanline -> line origin = ref + line*(PB,PD). Deviation: mid-frame reference
  writes are not latched per-scanline (plan Step-07 note wants the PPU a pure function of regs+line).
- **Map/tiles (GBATEK):** rot/scal map = 1 byte per 8x8 tile (0-255, no flip attributes), size from BGCNT
  bits 14-15: 16x16..128x128 tiles (128x128..1024x1024 px, map 0x100..0x4000 B). Color depth: GBATEK states
  rot/scal is ALWAYS 256 colours / 1 palette -> 8bpp tiles (64 B), palette = whole 512-byte BG palette RAM
  (pal16(idx*2)); BGCNT bit 7 ignored for affine (deviation documented). Overflow: BGCNT bit 13 = 1 -> source
  coords wrap modulo map size (power-of-two AND); = 0 -> out-of-range pixels transparent (backdrop).
- **Routing (ppu.cpp renderLine):** mode 0 = BG0-3 text (DISPCNT bits 8-11); mode 1 = BG0/BG1 text + BG2 affine;
  mode 2 = BG2+BG3 affine. renderAffineBg self-gates on its DISPCNT bit, merges by BGCNT priority (equal ->
  lower BG wins, scanned first), honours window masks + BLDCNT/BLDY brightness like renderTextBg.
- **Tests:** tests/ppu_test.cpp test_affine() +22 checks (88 total): 2x scale pixel-exact, 45-degree rotation,
  wrap-on vs wrap-off transparency, mode-1 BG2 enable, per-scanline reference increment. Expected values derived
  from an independent Python reference model of the GBATEK formula (no tautology).
- **ROM:** tests/roms/affine.gba + tests/asm/gen_affine_test.py (keystone; immediates validated against the
  ARM 8-bit-rotated-even rule with the winfx validator's precedence bug fixed). Animation verified: frame 10 vs
  11 differ in 38400/38400 px (odd shift inverts the 2-px stripe phase); PNG shows rotated red stripes over
  2x green stripes over black. Golden tests/golden/affine.{png,trace.log,wav} recorded; suite green,
  previous goldens byte-identical.

## Facts
- Correct GBA map: EWRAM 0x02000000 (256K), IWRAM 0x03000000 (32K), IO 0x04000000, Palette 0x05000000,
  VRAM 0x06000000, OAM 0x07000000, ROM 0x08000000.
- Semantics derived from keystone/capstone + GBATEK; NOT verified against real ARM hardware (Step 13).
- Toolchain: cmake 3.31.7, ninja, g++ 14.2, python3 + keystone/capstone. Debug = -Wall -Wextra -Werror.
  /tmp may be noexec; build/run from /workspace. nasm NOT installed; tests/asm/ has gen_*.py ROM builders.
- run-tests.sh invokes gba_cli with --dump-ewram; manual trace comparisons MUST include that flag or
  they mismatch the deadbeef EWRAM-selftest trace lines (false "stale golden" alarm, 2026-12-12).

### Step 08 — Timers: write-while-running + timer-driven scroll ROM (DONE, verified 2026-12-12)
- **Write-while-running semantics (timers.cpp, GBATEK):** a TMxL write now reloads the counter
  IMMEDIATELY even while the timer runs (before: only mirrored while stopped). 32-bit and
  byte-wise write paths both updated. Pinned by 4 new mmio_test checks (89 total): live-counter
  read, write-while-running reload, resume-from-written-reload, stopped-mirrors-reload.
- **ROM tests/roms/timerscroll.gba** (tests/asm/gen_timer_scroll_test.py, keystone): Mode-0 COMPUAI
  marquee (same blob/proven BGCNT 0x280 config as scroll.gba) scrolled by a TIMER0 IRQ instead of
  VBlank polling. TM0 prescaler F/64 (TM0H=0xC1), reload 0xEEDB -> 4389 ticks x 64 = 280896 cycles
  = EXACTLY one video frame in this emulator -> frame-locked IRQ cadence, +4 px BG0HOFS per IRQ.
  IE bit 3 + IME (0x04000208)=1; main spins (`b spin`).
- **BIOS-shim IRQ contract (the key discovery):** the emulator's fake BIOS (bios_shim.inc, Step 06)
  maps 0x00000000-0x3FF: vector 0x18 (IRQ) -> `b 0x140`; the 0x140 dispatcher pushes {r0-r3,r12,lr},
  reads the USER handler pointer from IWRAM **0x03007FFC** (gbadoc contract), sets LR_irq=0x150 and
  tail-calls it; the handler must return with **`BX lr`** (NOT `subs pc, lr, #4` -- that would re-hit
  the dispatcher's `ldr r15,[r0]`); the shim then pops and `subs r15, r14, #4` restores CPSR and
  re-executes the interrupted instruction. First ROM attempt without installing the pointer jumped
  to 0x00000000 -> 14k-entry IRQ storm of garbage (traced via GBA_TRACE_INSTR; the per-boundary
  IME-sync reads are NOT traced, so spin loops stay quiet -- 10-frame golden trace is only 123 KB).
- **ROM init installs the pointer:** `mov r1,#0x03000000; mov r2,#0x7F00; add r1,r1,r2; add r1,r1,#0xFC`
  -> 0x03007FFC, then `adr r2, irq; str r2, [r1]` (0x03007FFC is not an ARM MOV immediate).
- **Verification:** 60-frame trace shows BG0HOFS = 0x4,0x8,0xC,... exactly +4/IRQ; 59 IRQs in 60
  frames (frames 1..59 -- deterministic); 300 frames run twice -> PNG+trace byte-identical (no drift),
  299 IF-clears, final HOFS 0xAC = (299*4) mod 256. Golden tests/golden/timerscroll.{png,trace.log,wav}
  recorded at FRAMES=10 (2808960 cycles); full suite SUITE_EXIT=0, all other goldens byte-identical.
- **Keystone 0.9.2 gotcha:** LDRH/STRH with immediate offsets >= 0x100 are rejected ("Missing CPU
  feature") -- compute the address with a valid `add` immediate, then `[r2]`. Word accesses and
  post-indexed halfwords are fine. `.fill` is unsupported; pad via the zero-initialised image.
- **/tmp hazard:** /tmp is a 256 MB tmpfs. A buggy first ROM run flooded it with a 205 MB trace
  (100% full) -> mkstemp-created trace files wrote 0 bytes -> 13 spurious mmio_test failures. Cleaned;
  keep large trace artefacts in /workspace/.tmp.

### Step 09 — DMA + interrupt integration (DONE, verified 2026-12-12)
All three plan acceptance items are closed:
- **(a) DMA-driven Mode-3 streaming homebrew:** tests/roms/dma3stream.gba
  (tests/asm/gen_dma3stream_test.py, keystone): 240x160 Mode-3 bitmap streamed line by
  line with HBlank-timed DMA — boot arms row 0 with an IMMEDIATE 32-bit DMA (120 words),
  then every visible-line HBlank IRQ re-arms DMA0 (HBlank timing, dest-increment) for the
  next row; the VBlank IRQ resets the row counter. Image = rainbow checker
  r=(x>>3), g=(y>>3), b=((x>>4)^(y>>4)) so every DMA'd 32-bit word (2 px) is visible.
  PPU runs HBlank-timed DMA in beginHBlank BEFORE renderLine -> one line of latency,
  exactly like real games. PNG verified visually: complete image, no corruption/tears.
- **(b) HBlank/VBlank IRQ cadence:** 10-frame MMIO trace pins the contract —
  1600 HBlank + 10 VBlank handler entries (160+1 per frame), IF clears 1:1 with entries
  (1600x val=0x2 @pc=0x801311c, 10x val=0x1 @pc=0x8013144), CNT_H0 = 1x 0x8400 (boot)
  + 1590x 0xa400 (159 re-arms/frame; the last visible line 159 is intentionally not
  re-armed). No storms, no lost/double IRQs. GOTCHA: counting "IF clears" must anchor on
  `MMIO W` — a bare `val=0x2 ` grep also matches MMIO R lines (reads+writes double-count).
- **(c) APU-FIFO-style repeated DMA (sound-FIFO special timing):** dma_tests 20 -> 31:
  special timing (bits 12-13 = 11) queues on arm, is NOT run by signalVBlank/signalHBlank,
  runs via triggerSpecial(), de-queues unless repeat; SpongeBob's EXACT control word
  0xB640 (enable+special+repeat+32-bit+dest-FIXED -> FIFO port) verified: dest-fixed port
  receives the last unit, repeat re-arms and re-runs with fresh source data.
- **APU Step-09 glue fixes (apu.cpp/apu.hpp + apu_tests 37 checks):**
  (1) fifoLow() now only considers FIFOs whose SOUNDCNT_H DMA-enable bit is set
  (A: bits 8/9, B: bits 12/13) — a game streaming only FIFO A no longer has triggerSpecial()
  re-fired every run-loop iteration because the never-fed FIFO B reads level 0 forever.
  (2) SOUNDCNT_H bits 11/15 (FIFO A/B reset) modelled as RISING-EDGE pulses — SpongeBob
  holds the bits high (0xda06); a level-model would block the FIFO forever.
- **Suite:** run-tests.sh EXIT=0 — unit 89/89, PPU 88/88, DMA 31/31, APU 37/37, ARM+Thumb
  goldens OK; RECORD=1 re-record produced ONLY the new dma3stream.{png,trace.log,wav}
  goldens (all pre-existing goldens byte-identical -> the APU/DMA changes altered no ROM
  output). dma3stream WAV is silent BY DESIGN (pure video DMA test; audio covered by the
  unit tests per the plan note "stub target OK until Step 10").
- .gitignore: added __pycache__/ (tests/asm bytecode).

### Step 10a — APU FIFO rework to GBATEK + timer-driven replay (DONE, verified 2026-12-12)
The first Step-10 pull-forward had modelled the sound FIFO as 16x s16 samples
consumed by the 48 kHz sampleTick().  A live GBATEK fetch (problemkaputt.de,
2026-12-12) + a SpongeBob MMIO trace proved three things wrong:
1. **FIFO samples are SIGNED 8-BIT** ("signed 8bit data, ie. -128..+127"),
   capacity 32 bytes ("8 x 32bit"), writes push bytes low-to-high.  PROOF:
   SpongeBob's software mixer streams packed 8-bit samples via 32-bit sound
   DMA words -- 13,021/13,181 FIFO_B writes over 50 frames are non-zero with
   repeating-byte patterns (0xfcfcfcfc = 4x -4, 0xfbfbfbfb = 4x -5,
   0xecec2c2c = +44,+44,-20,-20).  The old s16 reading misinterpreted every
   sample.
2. **Replay is TIMER-overflow-driven**, not sampleTick-driven: each overflow
   of the FIFO's selected sound timer (SOUNDCNT_H bit 10 = A, bit 14 = B;
   0=TM0/1=TM1) moves ONE 8-bit sample, independent of the Timer IRQ-enable
   bit.  SpongeBob: SOUNDCNT_H=0xda06 -> B on TM1 (bit 14), TM1 = reload
   0xfffe @ F/256 = 512-cycle overflow = 32.768 kHz.  Wiring: Timers::step
   overflow -> Bus::soundTimerOverflow(i) -> Apu::onTimerOverflow (pops +
   latches fifoCurA_/B_, zero-order hold into the 48 kHz mix).
3. **SOUNDBIAS is 0x4000088**, not 0x86 (echoed only; the signed 16-bit WAV
   needs no DC bias).
Also in this increment: master-off now zeroes the PSG CNT slots (GBATEK
"all PSG registers at 4000060h..4000081h are reset to zero"); fifoLow()
threshold = the GBATEK half-empty point (<= 16 bytes = "4 x 32bit"), keeping
the Step-09 DMA-enable gating.
**Mixer (FIFO-only, Step 10a):** GBATEK "Max Output Levels" -- each FIFO
spans the FULL range (+/-200h = +/-512: 8-bit sample x4, x2 at 50% volume
bit), each PSG a QUARTER (+/-128, lands in Step 10b); six channels sum to
+/-600h (+/-1536) mapped onto 16-bit (x32768/1536).  Mono WAV = sum over the
enabled pan sides (A:8/9, B:12/13).
**VERIFY:** suite green (unit 89/89, PPU 88/88, DMA 31/31, APU 56/56 [37 ->
56: byte order, timer consumption, Bus<->Timers<->APU integration, mix
levels, PSG master-off reset]); all 21 pre-existing ROM goldens BYTE-IDENTICAL
(silent ROMs unaffected).  **SpongeBob A/B (300 frames):** cycles IDENTICAL
(84,268,800 -- no stall/hang); WAV now 95.1% non-zero (was 74.6%), peak 13824
(was railed +/-32768 = clipped garbage), FFT shows structured low tones
(~40 Hz fundamental + harmonics 45-50/80-85/135-145 Hz) = real audio, not
noise; display unchanged (mauve backdrop + partial shapes -- still parked in
the loading state machine, the known Step 10b/13 blocker).

## Next (Step 10b PSG channels -> 11-14)
- Step 09 — DONE (6359321).  Step 10a — DONE (this commit).
- **Step 10b (next):** PSG channel synthesis per the live GBATEK fetch:
  CH1 tone+sweep (0x60 sweep: shift 0-2 / dir 3 / time 4-6; 0x62 len 0-5 +
  duty 6-7 + envelope 8-15; 0x64 freq 0-10 = 131072/(2048-n) Hz + len-flag
  14 + restart 15), CH2 tone (0x68 = CH1's 0x62 layout, 0x6C freq/ctrl),
  CH3 wave (0x70 bank/dim/off, 0x72 len+volume 13-15/force 15, 0x74 sample
  rate 2097152/(2048-n); WAVE RAM 0x90-0x9F x2 banks, 128-bit shift register,
  nibble order per-reg [7:4],[3:0],[15:12],[11:8]), CH4 noise (0x78 len+env,
  0x7C r 0-2 / width 3 / s 4-7; freq = 524288/r/2^(s+1); LFSR out=old-bit0,
  X>>=1, XOR 0x60/0x6000 on old-bit0, init 0x40/0x4000, period 127/32767).
  Mixer: add the four PSG channels (+/-128 domain) with SOUNDCNT_L volume
  (0-7 L/R) + enable (8-15) and SOUNDCNT_H PSG volume (25/50/100%);
  SOUNDCNT_X ON flags (bits 0-3).  Acceptance: sound test ROM -> golden WAV,
  no FIFO deadlock stress.
- Step 10c/d: FIFO stress ROM (repeated-DMA music loop, no deadlock),
  SpongeBob music recognisability.
- Step 11 (cart saves), 12 (savestates), 13 (compat/perf incl. SpongeBob
  title), 14 (GUI/SDL2).
- Step-07 remainder still open per plan: affine OBJs (rot/scal), mid-frame
  DISPCNT switching, window IRQ, mosaic. Follow-up commits.
- SpongeBob commercial title — STILL BLOCKED (loading/audio state machine);
  needs the Step 10b PSG synthesis + audio feed to progress.

## Step 10b — PSG channel synthesis (DONE, verified 2026-12-12)
- Implemented per the live GBATEK fetch: CH1 tone+sweep+duty+envelope+length,
  CH2 tone, CH3 wave (2-bank 128-bit shift register, MMIO = other bank),
  CH4 noise LFSR (15/7-bit), SOUNDCNT_L/H application, SOUNDCNT_X ON flags
  (read-only bits 0-3), master-off resets channel state. Tick-based 16.16
  accumulators at the 48 kHz output tick; deviations documented in apu.hpp.
- **Bugs found & fixed:** (1) wave-RAM digit packing nibble bug (d(2i) in
  nibble i, not 2i) — caught by the PSG ROM DFT, unit test only checked the
  high fraction; fixed + frequency-pinned. (2) gen_psg_test.py 11-byte title
  slice shrank the ROM bytearray 2048->2047 (code shifted -1 B); fixed to
  12 B + length assert. (3) stale gba_cli after partial ninja — full rebuild
  before WAV verification (Grimmhold lesson).
- **New acceptance artefact:** tests/roms/psg.gba (gen_psg_test.py, keystone
  ARM; all 4 channels at once: CH1 128 Hz, CH2 85.3 Hz, CH3 512 Hz F0 wave,
  CH4 524288 Hz noise; master on, PSG 100%, all pan R+L vol 7) +
  goldens tests/golden/psg.{trace.log,png,wav} (md5 07274009…/fe7f285e…/
  ac0877a0…). Spectrum check: 512 Hz CH3 component 884 (strongest), 128 Hz
  837, 85.3 Hz 808; the buggy 32 Hz artefact gone (191 -> 94 leakage).
- **Suite:** APU 15,155/15,155 checks; run-tests.sh ALL 7 ROMs golden OK +
  cpu_arm/cpu_thumb goldens OK. SpongeBob A/B 300 frames (final binary):
  cycles identical 84,268,800; WAV bit-identical to Step-10a baseline
  (0/96000 diff, 95.1% non-zero, peak 13824) — game writes no PSG regs in
  that window; Step 10b fully backward-compatible.
- **Next:** Step 10c FIFO-deadlock stress ROM (plan: "no FIFO deadlock in
  repeated-DMA music loops"), then Step 11 (cart saves). SpongeBob title
  still blocked by the loading-state machine (Step 13 lever).

## Step 10c — FIFO-deadlock stress ROM + DMA busy-bit fix (DONE, verified 2026-12-12)
- **POTENTIAL BUG found & fixed (plan note: "FIFO trigger/half-empty precision
  is a known hang cause"):** the Bus routed DMA-window READS (0x40000B0-0x40000DF)
  to the Step-03 MMIO registry while WRITES went to the live Dma struct.
  runChannel clears the busy bit (CNT_H bit 15) only in the live struct, so a
  poll-for-DMA-done loop read the STALE registry value forever -> endless spin.
  GBATEK requires CNT_H reads to return the live state. Fix: new Dma::onRead
  (live sad/dad/cntL/cntH, byte-wise incl. channel straddles) + Bus read32/16/8
  routing. Regression test test_mmio_readback_live (13 checks): PRE-FIX 3
  failures (busy-clear read-backs), post-fix 0 — proven by stash/rebuild.
- **New acceptance artefact:** tests/roms/fifo_stress.gba (gen_fifo_stress_test.py,
  keystone ARM; 200-iteration DMA music loop): TM0 F/1 reload 0xFF00 -> one FIFO_B
  sample per 256 cycles; per iteration 8 direct byte pushes + special-timing DMA1
  refill (4x32-bit, dest FIXED at 0x40000A4) + BOUNDED busy-bit poll (4096);
  FIFO_B reset pulse every 16th iter, master toggle every 32nd; VICTORY = CH3
  512 Hz tail (only if the loop completed); FAIL = 16x0xFA burst + spin.
  Keystone quirk: STRH immediates >= 0x100 hit "Missing CPU feature" -> TM0
  reload+ctrl written as ONE 32-bit word (low half reload, high half ctrl).
- **Verification (post-fix):** trace shows 200 arm writes, 81,493 live poll reads,
  12 reset pulses, 6+1 master toggles, 2,400 FIFO pushes (1,600 direct + 800 DMA
  units), counter word 0->200; WAV 63% non-zero, peak 10837, tail DFT 512 Hz
  = 1.71M (10x next component), AC zero-crossings ~516 Hz. PRE-FIX demo: FAIL
  burst 16x0xFA, 0 victory markers, counter stuck at 0, exactly 4096 poll reads
  (timeout) — the ROM is a true end-to-end deadlock detector.
- **Suite:** DMA 45/45, APU 15,155/15,155, run-tests.sh ALL 8 ROMs golden OK
  (incl. new fifo_stress.{trace.log,png,wav}); all 7 pre-existing ROM goldens
  byte-identical after re-record (fix changes no existing behaviour).
- **Step 10 acceptance: COMPLETE** — (1) waveform ROMs w/ golden WAV+md5 (psg),
  (2) real-game FIFO stream analysed (SpongeBob: structured 95.1% non-zero WAV;
  title-music recognisability still gated by the loading-state blocker, Step 13),
  (3) no FIFO deadlock in repeated-DMA music loops (fifo_stress, proven both ways).
- **Next:** Step 11 (cart saves) — done below. SpongeBob title still blocked.

## Step 11 — Cart saves: SRAM/FRAM, CFI Flash, EEPROM 9853/9854 + .sav (DONE, verified 2026-12-12)
- **New `src/core/cart_save.{hpp,cpp}`** — one `CartSave` object backs all media, selected by
  `CartMedia { None, Sram, Flash, Eeprom4K, Eeprom8K }`:
  - **SRAM/FRAM:** `0x0E000000-0x0E00FFFF`, 8-bit bus, CPU-only (no DMA). GBATEK has **no hardware
    write-protect**, so the protect is an emulator-only CARTCNT register at **`0x040000F8`**
    (bit0 = SRAM write-enable, default 1 = enabled). Backing 0x0E-window writes sniff the media.
  - **Flash:** **CFI-style NOR** (AA@0x5555 / 55@0x2AAA / 90@0x5555 ID read -> [0]=mfr,[1]=device,
    F0 exits; chip-erase AA/55/80 + AA/55/10; sector-erase AA/55/80 + AA/55/30; byte-program
    AA/55/A0 + data, NOR 1->0 only; bank-switch AA/55/B0 + bank@0 for 128K). Erase/program are
    immediate (documented deviation: no erase/program timing simulation). 64K/128K.
  - **EEPROM 9853 (4Kbit/512B, 6-bit row) / 9854 (64Kbit/8KB, 10-bit row):** bitstream over
    **DMA3 to `0x0DFFFF00-0x0DFFFFFF`** — NOT the serial/cable port and NOT a SPIM block. Write =
    "10"+addr+64 data bits (MSB first)+"0"; read = "11"+addr+"0"; response = 4 ignore + 64 data
    bits (68 total), fed one bit per 16-bit DMA window access.
- **Bus routing (all six read/write paths):** `IS_CART_SRAM` (0x0E000000-0x0E00FFFF) and
  `IS_CART_EEP` (0x0DFFFF00-0x0DFFFFFF) + CARTCNT `0x040000F8`; writes also call `sniff()` for
  lazy media detection. EEPROM 32-bit window reads/writes split into two 16-bit halfwords.
- **`.sav` persistence:** format `"GBASAVv1"`(8B) | media u8 | size u32 LE | rsvd u32 | payload.
  Load order: existing `.sav` (authoritative) > `--save` force > lazy sniff. Auto-save on clean
  exit iff `dirty()`. CLI: `--sav`/`--sav-state`, `--save <media>`, `--sav-size <N>`; default path
  `<rom>.sav`. `Result.saveMedia`/`saveWritten` surfaced in the CLI summary.
- **Plan corrections (GBATEK over plan):** plan said AT45DB flash -> implemented **CFI NOR**; plan
  said EEPROM via SPIM/serial -> implemented **DMA3 bitstream**.
- **Tests:** `gba_cart_tests` (tests/cart_save_test.cpp) **96/96** — SRAM/Flash/EEPROM protocols,
  CFI command sequences, .sav round-trip. Three homebrew ROMs (`tests/asm/gen_cart_test.py`,
  keystone ARM): `cart_sram/flash/eeprom.gba` write a pattern, re-read, and draw a banner.
  `run-tests.sh` gained a **cart-save section**: unit tests + a persistence acceptance check
  (fresh run must WRITE -> GREEN banner; a second run loading that `.sav` must find it -> BLUE)
  for all three media. The stateful cart ROMs are excluded from the golden loop; `*.gba.sav`
  added to `.gitignore` (default `<rom>.sav` had littered `tests/roms/`).
- **Bug found & fixed (ROM, not emulator):** EEPROM persist branch drew GREEN — `r4` was set to the
  green code before the compare loop and the match branch fell through to `.Ldraw` still green.
  Fixed in the generator (`mov r4,#0x7C00` on the persist branch). Emulator was proven correct:
  the 2nd run loaded the `.sav`, read the pattern back exactly, and wrote nothing (`dirty=false`).
- **Verification:** suite exit 0 — unit 89+88+45+15155+**96** checks 0 failures; persistence
  green->blue for sram/flash/eeprom; all pre-existing goldens byte-identical (no behaviour change).
- **Step 11 acceptance: COMPLETE** — SRAM, Flash and EEPROM saves all persist across runs.
- **Step 11 acceptance: COMPLETE** — SRAM, Flash and EEPROM saves all persist across runs.

## Step 12 — Savestates (versioned machine state) — DONE, verified, committed
- **Goal (plan):** save/restore the ENTIRE machine state, versioned; round-trip byte-identical.
- **New `src/core/savestate.{hpp,cpp}`:** a tiny little-endian `Writer`/`Reader` (explicit
  field-by-field u8/u16/u32/u64/bytes — no struct memcpy, so no host padding/endianness surprises)
  plus a versioned format and the `savestate::save/load/saveFile/loadFile` orchestrator.
- **Format (v1):** `magic[8]="GBASTATE"` | `u32 version=1` | per module `u32 len + payload`
  (CPU, BUS, PPU, APU). Length-prefixed sections + the version field are the compatibility gate:
  a wrong magic, wrong version, truncated section or malformed field **fails loudly** (load returns
  false + a message), never silently corrupts state.
- **What is serialized:** CPU (r[16], cpsr, thumb, cycles, spsrBank[6], r14Bank[6], ime, eiPending,
  halted, vectorBase); Bus (ewram 256K, iwram 32K, reserved 15K, palette 1K, vram 96K, oam 1K,
  MMIO regs 1K, haltReq) + delegated Mmio/Dma/Timers/CartSave; PPU (framebuffer 240x160, line, cyc,
  total, flags, irqDone, flagDone); Apu (sndCnt L/H/X/Bias, onFlags, chCnt[16], FIFO A/B, latches,
  sampleCount, PSG ch1-4). **NOT** serialized: the cartridge ROM (reloaded from --rom; immutable) and
  runtime pointers/callbacks (bus backrefs, trace fn — re-wired at construction).
- **Per-module `saveState`/`loadState`:** declared in each module header (Writer/Reader fwd-declared),
  implemented in savestate.cpp (still class members, so they touch private state). Bus delegates to
  Mmio/Dma/Timers/CartSave. CartSave serializes media+size+flags+CFI/EEPROM machine state+backing
  vectors (length-prefixed, bounds-checked on load).
- **CLI / core:** `Config.saveStatePath`/`loadStatePath`; `gba_run` loads the state at boot (overriding
  the BIOS-less reset; `--frames` then runs that many MORE frames from the restored cycle count via
  `baseCycles`) and writes the state after the run. CLI `--save-state <p>` / `--load-state <p>`
  (distinct from the Step 11 `--sav-state`, which is the cart `.sav` alias).
- **Tests (`tests/savestate_test.cpp`, `gba_savestate_tests`): 11/11.** Round-trip on `scroll.gba`:
  run 100 frames -> save -> restore into a FRESH machine -> run 100 more -> framebuffer AND cycle count
  byte-identical to an uninterrupted 200-frame run; a dynamics guard (8360 px differ between frame 100
  and 200) proves the test is not vacuous; file round-trip via saveFile/loadFile; wrong-version /
  bad-magic / truncated files all rejected loudly. `run-tests.sh` gained a **savestate section**: the
  unit harness + a CLI-level acceptance check (save mid-run, restore into a fresh process, final PNG
  byte-identical to an uninterrupted run — verified at FRAMES=10/60/200).
- **State blob size:** ~553 KB (565,969 B) for a 256K-EWRAM machine + 96K VRAM + framebuffer.
- **Verification:** suite exit 0 — unit 89+88+45+15155+96+**11** checks 0 failures; savestate CLI
  round-trip PNG byte-identical; all pre-existing goldens byte-identical (gba_run change is
  default-inactive: baseCycles=0, no save/load unless the new flags are set).
- **Step 12 acceptance: COMPLETE** — round-trip byte-identical; versioned; wrong-version fails loudly.
- **Next:** Step 13 (compatibility/perf pass; SpongeBob title still blocked — loading-state).

## Step 13 — Compatibility & Performance Pass (done, verified, committed)
- **Perf instrumentation:** `Config.bench` / `Result.realSeconds` + CLI `--bench`
  (wall time, ms/frame, speedup vs. the 16.78 MHz real GBA, WARN over 16.6 ms).
  `scripts/compat-run.sh` sweeps every `tests/roms/*.gba` (+ optional commercial
  ROM via $1) for 3600 frames with bench+PNG+sav into `build/compat/`.
- **Baseline:** Debug 12.95 ms/frame (scroll) vs Release (-O2, `build-rel/`) 3.47.
  60 s sweep (Release): ALL 13 titles rc=0, 2.66–8.63 ms/frame — budget 16.6 ms
  met with ≥1.9× margin (SpongeBob 8 MiB: 8.63 ms, 1.94× real speed).
- **Profiling:** gprof unusable here (musl lacks gcrt1.o) → ablation variants
  (GBA_NO_PPU/GBA_NO_TIMERS/GBA_NO_AUDIO gates in a scratch copy): CPU 70–74 %,
  PPU 13–18 %, Timers 10–11 %, Audio 5–7 %. **Decision:** no decode-cache
  refactor — target met with margin, golden-regression risk not worth it
  (documented in docs/compatibility.md).
- **Compatibility:** 12/12 homebrew ROMs 60 s clean (video+audio spot-checked:
  scroll animates at frame 3600, psg WAV 93.8 % non-zero peak 10922,
  fifo_stress black = by design, matches golden). SpongeBob still loading-state
  (mauve + partial shapes, no title) — known Step 06-era blocker.
- **Honest limitation:** the plan's curated 10–20 commercial-title list is NOT
  verifiable in this VM (one commercial ROM available). Commercial long tail =
  unverified; homebrew list = the reproducible compatibility surface.
- **Regression:** `run-tests.sh` RC=0 — unit 89+88+45+15155+96+11 checks,
  0 failures, all goldens byte-identical (bench changes are additive).
- **Plan status:** Steps 01–13 complete. Step 14 (GUI/SDL2) is the last one —
  and explicitly needs a display/SDL2, which this headless VM cannot run.

## QEMU-Testlabor (Hilfsumgebung fuer Schritt 14)
Laeuft ausserhalb des Repos unter `/workspace/qemu-lab/`: Alpine-3.25-Minimalgaest
(eigenes Initramfs aus echten CDN-Paketen: musl+busybox+baselayout, ~0.9 MB) bootet
in ~2 s (TCG) mit Root-Shell auf der seriellen Konsole; Steuerung ueber `lab.sh`
(start/stop/status/sh/rebuild). Einschraenkung: kein Gast-Netzwerk (Treiber nur als
Module im virt-Kernel) -> Appliance-Pattern: auf dem Host bauen, in rootfs/ einbetten,
`lab.sh rebuild`. Verifiziert 2026-12-12 (Boot, Shell, Befehls-Injection, Restart).

## Step 14 — GUI (SDL2): DONE (2026-12-12)

**Public API hardening (`include/gba.h`):** interactive handle API next to the
one-shot `gba_run` — `gba_new/free`, `gba_load_rom`, `gba_run_frame`,
`gba_get_framebuffer`, `gba_get_audio` (CONSUMING `AudioRing::readSome`),
`gba_set_key` (GBA_KEY_* bits), `gba_get_title`, `gba_cycles`,
`gba_save_state/load_state`. Implemented in `src/core/gba_api.cpp` on a new
`Machine` (`src/core/machine.{hpp,cpp}`) that owns Bus/PPU/APU/CPU/ring and
holds the BIOS-less boot + the golden-verified cycle loop VERBATIM out of
`gba.cpp`. `gba_run` keeps every diagnostic (trace, heartbeat, ewram test,
savestate, cart flush) — all pre-existing goldens byte-identical.

**Two real bugs found & fixed on the way:**
1. `Cpu::traceInstr` (raw function pointer) was NEVER initialized — the old
   stack layout just happened to place zeros in its slot. The Machine refactor
   changed the layout and `gba_cli` segfaulted calling garbage (even at
   --frames 1). Fix: in-class `= nullptr` (UB gone, deterministic). This was
   latent UB since Step 04.
2. `keys.gba` generator: 1-byte value into a 2-byte header slice shrank the
   bytearray (the known slice-size trap — the len-assert caught it).

**Live KEYINPUT:** `Bus::setKey` → `Mmio::setKeysRaw` (raw pressed bits,
GBATEK-inverted readback; idle reproduces 0x03FF exactly). `keys.gba`
(homebrew, `tests/asm/gen_keys_test.py`) paints the backdrop per pressed key
(A=red, B=green, UP=blue, START=white, delay-throttled poll so the golden
trace stays ~69 KB); golden recorded (idle black).

**GUI (`src/gui/main.cpp`, ~460 lines, includes ONLY gba.h + SDL + system):**
software renderer, nearest-filtered integer-scaled blit (1x–5x, F fullscreen);
SDL audio callback draining the ring at 48 kHz + manual per-frame pump for
headless/dummy runs (underrun counting); keyboard map (arrows/Z/X/A/S/Enter/
Space); hotkeys F1 save / F3 load / F4 round-trip / P pause / Tab fast /
F8 screenshot (PPM) / -/= scale / Esc; title shows ROM + speed% + fps;
`--frames N --screenshot` headless verification mode; `--press A,B` holds keys.

**Boundary acceptance (plan):** `scripts/check-gui-boundary.sh` (whitelist +
malformed-include detection — the first draft shipped a bare `<cstdio>` line
without `#include`, which the hardened script now catches) + `tests/api_test.cpp`
(38/38: API==CLI framebuffer parity, cycles within per-frame granularity
bound, keys end-to-end via keys.gba, audio streaming, savestate round-trip,
loud bad-state failures). Both wired into `run-tests.sh`.

**Headless verification (SDL dummy drivers, this VM has no display):**
- GUI scroll render == CLI render of the same 120 frames: **0 differing pixels**.
- keys.gba with `--press A`: screenshot center = srgb(255,0,0) red (visually
  confirmed) — whole input path proven at window level.
- psg.gba: manual pump delivered 96,000 samples (ring capacity) through the
  GUI audio path.
- 60 fps: throttled 600-frame run = 10,050 ms (~59.7 fps), emu ~3 ms/frame.
- Full suite RC=0: all goldens byte-identical, api 38/38, boundary OK,
  savestate 11/11, GUI smoke 4/4.

**Build recipe (this VM):** SDL2 2.32.8 built static for musl in
`/workspace/sdl2-build` (dummy video/audio drivers, X11/wayland off);
include shim `/workspace/sdl2-shim/SDL2/` (source headers + generated
SDL_config.h — the source tree lacks the installed `<SDL2/...>` layout);
`cmake -DGBA_BUILD_GUI=ON "-DSDL2_INCLUDE=...;/workspace/sdl2-build/include-config-release"
"-DSDL2_LIB=/workspace/sdl2-build/libSDL2.a"` (find_package's build-tree
config is broken — sdlfind.cmake missing; manual imported-lib fallback in
CMakeLists). The earlier claim "Step 14 cannot run in this headless VM" is
SUPERSEDED: it runs and is verified headless via dummy drivers + PPM
comparison; a real X11/Wayland session would additionally need an SDL2 build
with those drivers (libX11-dev unavailable here — unverified).

**Plan status: Steps 01–14 COMPLETE.** Project done (v1 scope).

---

## Session 2026-12-12 (fortg.): SpongeBob-Bugs gefunden & behoben

**Bug A — Mode-4-Line-Stride (PPU):** `renderLine()` las Mode 4 mit
`line * 160` (Mode-5-Breite) statt GBATEKs `line * 240` (240x160, 8bpp).
Fix in `src/core/ppu.cpp`; `tests/ppu_test.cpp`-Stride mitgezogen (10*240+5).
Regressionsanker: neues ROM `tests/roms/mode4.gba` (Generator
`tests/asm/gen_mode4_test.py`) + Goldens `tests/golden/mode4.*` — rote
Fläche, grüner Streifen x=60..99, blauer x=200..219; falscher Stride
schert die Streifen diagonale. Golden verifiziert: Streifen vertikal
(y=10/80/150 identisch srgb(0,255,8) / srgb(0,0,247)).

**Bug B — SP nicht gebankt (CPU, ~30M-Corruption SpongeBob):** Das
BIOS-loese "single SP"-Design liess den IWRAM-IRQ-Handler (shim+handler
pushes) auf den Stack des unterbrochenen Mode schreiben; SpongeBobs
tile-copy-Frame [0x3007f5c..0x3007f78] wurde ueberschrieben, das
konditionelle `ldmdbge sp,{r4..pc}` popped IRQ-eigene Register
(r4=SPSR, pc=shim-LR) -> Open-Bus-Sprung bei ~30M Zyklen, kein Titel.
Fix: `spBank[6]` (Reset-Seed 0x03007FE0 gem. GBATEK), switchMode/MSR/
restoreCpsrOnReturn tauschen r13+r14; Savestate persistiert spBank.

**SpongeBob jetzt:** bootet, laeuft stabil 600 Frames (168,5M Zyklen),
progressive Bitmap-Art (weisse Kurven) + zweizeilige Blocktext-Zeile
ab ~450 Frames; der ~30M-Open-Bus-Tod ist weg. Titel-Art weiterhin
teilweise falsch (blockige Glyphen) — offener Punkt (tieferes
PPU/Tile-Thema fuer Commercial-ROM, kein Stride-Fehler mehr; Mode-5-
Stride 320 B/Linie geprueft: korrekt).

**Timer2-IRQ-Nesting-Analyse (Trace-Evidenz):** Handler-Zyklus ~117
Instr., IE&IF=0x4 (Timer2), ack per-byte write-1-to-clear ok, `mrs
spsr`=0x80000050 (USR+N) ok, LR-Banking beim MSR-Switch laedt Spiel-LR
0x3003934 ok. Nests landen im Copy-Loop (SP_sys=0x3007f74) -> Frames
stapeln sauber unterhalb; kein Clobber in 120.9M-122.3M. Transiente
Korruption ~122.9M (EWRAM-Daten-Exec 0x02026558, SP=0x150) tötet den
Run nicht mehr.

**Diagnose-Werkzeuge (env-gated, golden-safe, "temporaer"):**
`GBA_CORRUPT_WATCH=<pfad>` (gba.cpp: Ringpuffer 256 Instr. + Markierung
nicht-executebarer PC), `GBA_IRQ_DEBUG` (mmio.cpp raiseIrq-Trace),
Heartbeat-Extension cpsr/ie/if/im (machine.cpp).

**Suite:** RC=0 — 89/88/45/15155/96/11/38 Checks, alle Goldens inkl.
neuer mode4.* byte-identisch. Commits: cpu-SP-banking, ppu-mode4-stride
(+ROM/Goldens/Generator), diag.

## Step-15-Folgeschritt (vom User festgehalten): SpongeBob Lade->Titel-UEbergang
Stand 2026-12-12: ROM bootet und laeuft stabil 600 Frames (168.5M Zyklen),
rendert Ladebildschirm (lila Hintergrund + progressive Bitmap-Art +
Textzeile; Screenshot /workspace/spongebob_600.png publiziert). Titel-
Menue nach 10 s Spielzeit noch nicht erreicht.

Naechster Schritt (Step 15): Debuggen, warum das Spiel im Ladezustand
haengen bleibt bzw. der Uebergang zum Titel fehlt. Ansatz:
1. Laengere Laeufe (600->6000+ Frames) mit Heartbeat/CORRUPT_WATCH
   (env-gated, schon vorhanden) — Fortschritt ueber VRAM-Diffs messen.
2. VRAM-Dump (GBA_DUMP_MEM) der Ziel-Framebuffer-Seite dekodieren
   (Mode-4: 8bpp, Palette, 240B/Linie, Frame-Switch DISPCNT bit4) und
   gegen CLI-PNG validieren.
3. BIOS-Interaktionen pruefen (SWI-Liste/ROM-Header 0xA0, Checksumme
   BAD aber fixed=0x96 ok), Timer-IRQ-Timings, Display-Halten-Handling.
4. Kein Repo-Verdienst: SpongeBob-Test-ROM bleibt AUCH weiterhin
   ausschliesslich in /workspace/gba-testrom/ (User-Regel).

Prozess-Cleanup (gleicher Stand): keine LIVE-Prozesse mehr — alle
frueheren QEMU/gba_cli/postgres-Instanzen sind Zombie-Eintraege
(STAT=Z, PPID=1, 0 CPU/RAM), wie in Lesson dokumentiert nicht direkt
killbar; nur VM-Restart raeumt sie. Kein Handlungsbedarf.

## 2026-12-12: Farbumrechnung + OBJ-Tile-Mapping behoben (Commit d26f77c, gepusht)

**Bug 1 — RGB555-Kanalorder (cli + gui):** Rot = Bits 10-14, Blau = Bits 0-4
(GBATEK BGR555). Beide `rgb555_to_rgb888()` hatten Rot/Blau vertauscht ->
SpongeBob-Ladebildschirm lief violett statt rosa.

**Bug 2 — OBJ-Tile-Adressierung in Bitmap-Modi (ppu.cpp):** Der OBJ-Tile-Fetch
nutzt jetzt Wrap INNERHALB der OBJ-Area (Modi 0-2: 0x10000+32K, Modi 3-5:
0x14000+16K: `ta = base + (tn*32 % area)`). SpongeBob BfBB (Mode 4) benutzt
OBJ-Tile-Nummern 776-920; das alte linear `0x14000+num*32` lief ueber das
Ende des 96K-VRAM und wrappte in die BG-Bitmap (0x02580) -> streifenfoermiger
Schrott statt Schrift. Verifiziert per unwahrscheinlicher
Unabhaengig-Dekodierung von VRAM/OAM/Palette: Glyphen Rendern jetzt als
echte Buchstabenformen (weiss + schwarze Kontur + Hintergrund-Farbschatten).

**Verifikation:**
- Alle 11 Golden-PNGs vs. Alt: PURE R/B-SWAP (422400 Pixel, 0 Nicht-Swap)
  -> Emulator-Logik unveraendert.
- Suite gruen: `run-tests: all ROMs OK (golden-verified)`, alle Unit-Tests
  0 Failures; Cart-Persistenz gruen/blau OK, GUI-Keys rot OK.
- Test-ROM-Generatoren (keys/cart) auf hardwarekorrekte Woerter umgestellt
  (rot=0x7C00, blau=0x001F); api_test-Erwartungen nachgezogen.
- SpongeBob 600 Frames: Text lesbar (weisse Glyphen), Lade-Animation
  stabil ab ~Frame 440 (fb-diff=0 bis 760). Die lila Textkanten (0x5A9B)
  stammen aus dem vom Spiel pro VBlank neu geschriebenen Palette
  (EWRAM-Puffer enthaelt 0x5a9b) — stabiler, hardware-getreuer Output.

**Naechster Schritt (Step 15, unveraendert):** Lade->Titel-Uebergang von
SpongeBob debuggen (ROM bootet stabil, Ladebildschirm rendert jetzt korrekt;
Titelmenue nach 10 s Spielzeit noch nicht erreicht).

## 2026-12-12: Step 16 — Android-Port (aarch64/arm/x86_64), Commit folgt

**Was:** Manual-Pipeline-Android-Port (kein Gradle) unter `android/`:
JNI-Glue (`gba_jni.cpp`, nur `gba.h`+`jni.h`), Java-Frontend
(Emulator-Thread @60 fps, AudioTrack 32,768 kHz, EmuView ARGB-Bitmap
letterboxed, ControlsView-Multitouch mit Remove-bei-Hit-Miss-Contract),
Manifest net.compuai.gba (minSdk 24 / targetSdk 34), `scripts/build-apk.sh`
(clang-21 + Termux-NDK-Sysroot/Multilib; aarch64 nutzt den gemergten
`$AP/sysroot`, arm/x86_64 bauen Sysroots on-the-fly).

**API-Erweiterung (einziger Core-Eingriff):** `gba_flush_save(Gba*)` in
`include/gba.h`/`gba_api.cpp` — wirft einen dirty Cart-.sav sofort auf
`<rom>.sav`, No-Op (0) wenn nie geschrieben; wird von onPause/onDestroy
gerufen. Boundary-Regel unangetastet (Core nur über gba.h).

**Verifikation:**
- Alle 3 ABIs: BUILD_OK + `apksigner verify`; `libgba.so` im APK **Stored**
  (unkomprimiert, Pflicht ab API 23); 11/11 JNI-Symbole exportiert und
  deckungsgleich mit NativeLib.java.
- Desktop nach API-Zusatz gruen: Unit-Tests 0 Failures (89/88/45/15155/96),
  run-tests Goldens OK, api_test 38/38 (mit ROM-Args; 7/8 ohne Args ist
  vorbestehendes Test-Verhalten, per git-stash gegen Altstand bestätigt).
- `gba_flush_save` direkt getestet: null-Handle -> 1, unbeschriebenes Medium
  -> 0 (No-Op).
- **Unverifiziert:** kein Android-Geraet/Emulator in dieser VM — On-Device-
  Lauf (Boot/Video/Audio/Touch/Save-Flush) NICHT getestet.

**Nächster Schritt:** On-Device-Test (APK auf echten Arm64-Gerät oder
Android-Emulator extern installieren), danach SpongeBob-Titelmenü-Check
(Step-15-Altlast) auf dem Gerät.

## Session 2026-12-12 (Windows, Eric): GUI-Betrieb + Pull a5796fa + SpongeBob-A/B

**Windows-Demo-Rezept (neu dokumentiert):**
- `build/` und `build-wsl/` enthalten Linux/WSL-ELF-Binaries — unter Windows
  unbrauchbar (CreateProcess error 193). Windows-Binaries: `build-win\gba_cli.exe`
  und `build-gui\gba_gui.exe` (MSVC/Ninja, Release).
- GUI-Recipe: SDL2 2.32.8 VC/x64 nach `deps/` entpackt (`deps/SDL2-2.32.8/` +
  Header-Shim `deps/sdl2-shim/SDL2/` für das `<SDL2/...>`-Include-Layout, da das
  Source-Tree nur `include/SDL.h` bietet). Konfiguriert über den imported-lib-
  Fallback: `cmake -S . -B build-gui -G Ninja -DCMAKE_BUILD_TYPE=Release
  -DGBA_BUILD_GUI=ON -DSDL2_INCLUDE=<...>/deps/sdl2-shim
  -DSDL2_LIB=<...>/deps/SDL2-2.32.8/lib/x64/SDL2.lib`. `SDL2.dll` muss neben
  `gba_gui.exe` liegen; `SDL_MAIN_HANDLED` (WIN32-Zweig in CMakeLists) hält den
  plain-main-Einstieg.
- MSVC braucht einen `CMakeLists.txt`-Zweig `if(MSVC) /W4 /utf-8 else()
  -Wall -Wextra -Werror` (lokal, NICHT committet — Pull a5796fa überschrieb ihn
  einmal; per apply_patch wiederhergestellt). Ohne ihn: `cl: error D8021 /Wextra`.
- `tests/mmio_test.cpp` includet POSIX `unistd.h` → `gba_tests` ist unter MSVC
  nicht baubar (kein Windows-Target). Windows-Targets gezielt bauen, z. B.
  `cmake --build build-win --target gba_cli gba_api_tests`. Full-Suite-/
  Golden-Nachweise bleiben Linux-Workspace-Artefakte.

**Pull:** b50fa3b → a5796fa (Android-Port Step 16, mode4.gba + Goldens,
RGB555/OBJ-Tile-Fixes). Vor dem Pull „76 geänderte Dateien" = reine CRLF↔LF-Drift
(Beweis: `git diff --ignore-cr-at-eol` → nur CMakeLists.txt echt); lokale
Änderungen verworfen, MSVC-Fix danach neu angewendet.

**SpongeBob auf Windows — verifiziert, KEINE Regression:**
- 300 Frames: exakt 84,268,800 Zyklen, 11,7 ms/frame (1,43×); 1500 Frames
  stabil (12,3 ms/frame). Cart `SBSPBATTLEBB`, Checksumme BAD aber fixed=0x96 OK.
- Framebuffer schwarz + WAV still (300 und 600 Frames) — A/B gegen den
  vorbestehenden distribuierten Windows-Build (`Downloads\...\bin\gba_cli.exe`,
  identisches ROM): 600 Frames **0/38400 Pixel-Diff**, beide WAVs 0 % nonzero.
  ⇒ Der Pull brachte keine Regression; black+silence ist vorbestehend auf diesem
  Windows-Setup. Die Linux-Workspace-Umgebung renderte laut WORKSTATE anders
  (mauven Ladebildschirm, 95,1 % nonzero WAV) — Ursache der Umgebungs-Differenz
  ungeklärt; ROM-Identität über die Umgebungen hinweg ungeprüft.
- Kontroll-ROMs rendern korrekt (scroll.gba 120 Frames, mode4.gba 30 Frames).
  `gba_api_tests` **38/38** — Achtung Arg-Reihenfolge: `scroll.gba keys.gba
  psg.gba` (3. Arg ist psg, nicht keys; sonst 5 Schein-Fails).

**GUI-Verifikation (Clean-Rebuild + Renderpfad):**
- `gba_gui.exe tests/roms/scroll.gba --frames 120 --screenshot x.ppm`:
  `--screenshot` schreibt den ROHEN 240×160-Framebuffer als P6-PPM (nicht die
  skalierte Fensterfläche); Pixelvergleich gegen `build/scroll_new.png` (CLI):
  **0/38400 Diffs**. Manueller Audio-Pump: 96000 Samples (Headless-Pfad ok).
- Betriebs-Beobachtung: das GUI-Stats-Log (`frames=... cycles=...`) erscheint
  erst NACH dem Exit; laufende Prozesse zeigen leeren Log. Exit-Code 0 = Fenster
  zugemacht/Esc (SDL_QUIT). Interaktive Läufe: PID 46512 (5798 Frames),
  44064 (448 Frames), 19576 (254 Frames) — alle Exit 0 durch User-Schließen.

**Regeln comply:** `spongebob.gba` liegt außerhalb des Repos
(`C:\Users\Eric\Downloads\...`) und wurde nie committet/kopiert.

## Session 2026-12-12 (Windows, Fortsetzung): SpongeBob-Crash root-caught (pre-existing) + Audio-Pfad verifiziert

- **Neues Diagnose-Tool:** `scripts/debug-rig.py` (untracked; nutzt die
  env-gated `GBA_CORRUPT_WATCH`/`GBA_HEARTBEAT`-Diagnostik aus gba.cpp und
  klassifiziert Läufe als PASS/WARN/FAIL). Kontrolllauf `scroll.gba` 300
  Frames: PASS (Heartbeat gesund, ROM rendert).
- **SpongeBob-Crash (NEUER Befund, aber PRE-EXISTING):** `build-win` (neuer
  Build), 600 Frames: corrupt-watch meldet Bad-PC sehr früh in Boot —
  Konsolenzeile „after 657 instrs", Ring-Dump
  (`build/debug-rig-spongebob/corrupt.log`) endet bei Entry #291; die
  Zahlen-Diskrepanz ist ungeklärt (Rig-/Log-Detail), der Befund ist
  identisch. Danach parkt die CPU ab Frame 2 bei `pc=0xfffffff8`,
  `sp=0`, `r0=0x108021bc` — alle ~300 Heartbeats bitgleich.
- **A/B gegen den alten distribuierten Build**
  (`Downloads\...\bin\gba_cli.exe`): identisches Heartbeat-Muster
  (selbes geparktes pc/sp/r0), kein corrupt-watch (Feature jünger als
  dieser Build). ⇒ **Der Crash ist pre-existing auf Windows, KEINE
  Pull-Regression.** Das erklärt auch das vorher beobachtete
  black+silent (beide Builds, 0/38400 Pixel-Diff): SpongeBob bootet auf
  Windows in KEINEM der beiden Binaries sauber durch.
- **Ring-Dump-Lesespur (für deep-RE, noch NICHT analysiert):** Boot via
  0x8000000 (`ea00002e` → 0x80000c0), IWRAM-Kopier-Routine, dann
  Execution in ROM-Bereichen (0x80a3f.., 0x9f2f7.., teils
  cpsr=0x0 = User-Mode) bis Bad-PC 0xffffffdc. Capstone-Disassembly des
  Rings = nächster Schritt, falls Eric am kommerziellen Titel weiter
  arbeiten will.
- **Windows-Audio-Pfad UNABHÄNGIG verifiziert:** `psg.gba` 300 Frames →
  WAV 93,8 % non-zero, peak 10922; `psg.png` byte-identisch zu
  `tests/golden/psg.png`. ⇒ APU→Ring→WAV funktioniert auf Windows; das
  SpongeBob-Silence ist Folge des frühen Crashs, nicht des Audio-Pfads.
  (scroll.gba ist per Design stumm — sein Lauf beweist den Audio-Pfad
  nicht; psg.gba schon.)
- **GUI:** PID 39040 (`gba_gui` + spongebob.gba) läuft weiter; Stats-Log
  erscheint erst beim Exit (bekanntes Verhalten, kein Fehler).
- **Linux-vs-Windows-Diskrepanz bleibt offen:** der Linux-Lauf (mauven
  Ladebildschirm, 95,1 % WAV) ist gegen diese Windows-Binaries nicht
  prüfbar (keine Linux-Runtime in dieser Session; ROM-Identität über
  Umgebungen ungeprüft).

**Nächster Schritt (Vorschlag):** entweder (a) deep-RE des SpongeBob-Boot-
Crashs (Ring-Dump mit capstone disen) oder (b) WSL-Build gegen dieselbe
ROM laufen lassen, um die Linux/Windows-Diskrepanz einzugrenzen.
Eric entscheidet.

## Session 2026-12-12 (Linux): Pull fda5119 + Lessons aus der Windows-Session

**Pull:** a5796fa → fda5119 (fast-forward, 3 Commits der Windows-Session:
34cdd01 Doku, 95528ee CMake-MSVC-Zweig, fda5119 Doku SpongeBob-Crash).
Der MSVC-Fix (`if(MSVC) /W4 /utf-8`) ist damit COMMITTET — die frühere
Overwrite-Gefährdung (lokaler Fix vs. Pull) ist erledigt.

**Linux-Verifikation nach Pull (dieser Workspace):** Clean-Configure +
Voll-Build OK, `run-tests.sh` → **all ROMs OK (golden-verified)**. Der
MSVC-Zweig ist rein additiv, der Nicht-MSVC-Pfad unverändert.

**Lessons aus den Windows-Changes (übernommen):**
1. *CRLF-Drift vor dem Pull prüfen:* 76 „geänderte Dateien" waren reine
   CRLF↔LF-Drift; `git diff --ignore-cr-at-eol` zeigte nur die echte Änderung.
   Nie auf `git status`-Masse unter Windows-Checkout hinweg entscheiden.
2. *Pre-existing vs. Regression per A/B:* identisches geparktes
   Heartbeat-Muster (pc=0xfffffff8/sp=0 bitgleich) im ALTERN Build beweist,
   dass der SpongeBob-Boot-Crash auf Windows vor dem Pull existierte.
3. *Audio-Pfad unabhängig verifizieren:* synthetisches psg.gba (93,8 %
   non-zero WAV + golden-identisches PNG) statt des kommerziellen Titels —
   der crasht ja auf Windows komplett. Kontroll-ROMs antes commercial-ROM.
4. *Arg-Reihenfolge `gba_api_tests`:* 3. Arg ist psg.gba, nicht keys.gba —
   Vertauschung erzeugt 5 Schein-Fails.
5. *GUI-`--screenshot` = ROHER 240×160-Framebuffer als P6-PPM*, pixel-
   identisch zur CLI-PNG-Formel (0/38400) — GUI-Renderpfad damit headless
   verifizierbar.

**Offener Punkt (aus Windows-Session, hier nicht reproduzierbar):**
Linux rendert SpongeBob (mauven Ladebildschirm, hier verifiziert), die
Windows-Binaries rendern schwarz+still mit frühem Bad-PC-Crash. Da der
Crash pre-existing ist, Verdacht: MSVC-spezifisches UB (uninitialisierter
Speicher/Stack-Layout/Strict-Aliasing) im Core. Nächstes candidates:
(a) Ring-Dump mit capstone disen → Bad-PC root-causen, oder
(b) ROM-Identität Linux↔Windows einengen (identisches ROM, beide Builds,
Frames 1-600 Pixelweise vergleichen).

## Session 2026-12-12 (fortgesetzt): Option (a) — Windows-Boot-Crash root-geurteilt

- Ring-Dump (ringdump.cpp + capstone): Boot-Flow = Entry-Branch ->
  Palette-Fill-Loop @0x087fb268; Instr ~657 = Mitte des harmlosen Loops.
- **Root Cause:** Windows-Park-Signatur `pc=0xfffffff8/sp=0` = `r[15]=0,
  r[13]=0` = CPU ohne `reset()` gesteppt = `boot()`-Fehlschlag ignoriert
  (Rig trieb `Machine` direkt). CLI/GUI prüfen korrekt.
- **Fix:** `Machine::booted`-Flag + `runToCycle`-Guard (laute Ablehnung).
  Guard-Test GUARD_OK (3x Ablehnung, boot(false) bei fehlender ROM).
- **Latent:** boot() `r[15]`-Overwrite widerspricht Pipeline-Konvention +
  eigenem Comment; erste 2 Fetches auf unmapped 0x07fffff8 (OPEN_BUS=0 ->
  harmlose NOPs, deterministisch). Fix getestet: PNGs byte-identisch, aber
  scroll/affine-Trace + fifo_stress.wav 2-Zyklus-Phasenverschiebung ->
  zurueuggestellt + dokumentiert, wartet auf Re-Record-Signoff.
- Suite nach Revert: `all ROMs OK (golden-verified)`, Goldens byte-identisch
  zu HEAD (git checkout tests/golden).

## Session 2026-12-13 (Linux-GUI-Start + Headless-Audiofix)
- **Auftrag:** Linux-Version bauen, starten, Screenshot der kommerziellen ROM.
- **Befund 1:** `build/gba_gui` ist ein Platzhalter (Default-Config `GBA_BUILD_GUI=OFF`); echtes GUI-Target ist `build-gui/` bzw. `build-release/` ( SDL2 static aus `/workspace/sdl2-build`, Includes `/workspace/sdl2-shim` + `include-config-release`).
- **Befund 2 (echter Bug, gefixt):** GUI startete headless NICHT: `SDL_Init(...|SDL_INIT_AUDIO)` scheitert auf Maschinen ohne Audio-Geraet, und seit SDL 2.32.8 ist der Dummy-Audio-Treiber `demand_only=SDL_TRUE` (SDL_diskaudio.c:191, SDL_dummyaudio.c:62-64) -> `SDL_AudioInit(NULL)` ueberspringt ihn -> "No available audio device". Env-Workaround waere `SDL_AUDIODRIVER=dummy` (NICHT `SDL_AUDIO_DRIVER` -- das ist der Compile-Makro-Name!). Fix: Audio als separates `SDL_InitSubSystem` mit Warning + Manual-Pump-Fallback (src/gui/main.cpp).
- **Verifikation:** GUI headless (nur `SDL_VIDEODRIVER=dummy`) SpongeBob 600 Frames: 168.736.375 Zyklen, ~8.46 ms/frame, pumped=96000 Samples; Screenshot **pixel-identisch zur CLI** (`compare -metric AE` = 0). `gba_api_tests` mit ROM-Args: 38/38. Suite: all ROMs OK (golden-verified). Release-Tarball (`releases/gba-emulator-linux-x86_64.tar.gz`, 2.68 MB) neu gepackt + Smoke-Test aus gepacktem Binary erfolgreich.
- **Commit:** 8887b4c (gui-audiofix) + dieser WORKSTATE-Commit, beide gepusht.
- **Screenshot:** `sb_gui_3x.png` (Ladebildschirm: Shape-Motiv + 2-Zeilen OBJ-Schrift, weisse Fuellung + dunkle Kontur).
- **Naechster Schritt (unchanged):** Step 15 -- SpongeBob Lade->Titel-Ubergang debuggen.

## Session 2026-12-13 (Step 15): SpongeBob Ladebildschirm-Hängen — Root-Cause diagnostiziert

- **Auftrag:** Warum bleibt *SpongeBob – Battle for Bikini Bottom (U) [hI]* (`/workspace/sb.gba`, kommerziell, **niemals committen**) im Ladebildschirm statt ins Titel-Menü zu kommen?
- **Methode:** eigenes Probe-Rig `/workspace/.tmp/sb15/probe17..23.cpp`, linkt `src/core/machine.hpp` + `build-gui/libgba_core.a` (Muster `tools/ringdump`); Capstone-Disassembly der IWRAM-Routinen (`0x03003100..0x03003E98`); `cpu.traceInstr`-Regions-Zensus.
- **Root-Cause (verifiziert):** Die Lade-Routine treibt einen **Lade-Zähler** `[0x0300510C]` (IWRAM) über DMA-"Steps" (`bl 0x3E9C` = reine LDM/STM+Clamp-Kopierhelfer, **kein** Hardware-Wait). ROM-Branch-Logik:
  - `0x3314 cmp r4,#0xF` + `0x3320 bgt` → Inkrement-Pfad nur bei Zähler ≤15 ⇒ **cappt bei 16** (1. Hälfte, Kanäle 30…0).
  - `0x338C cmp r4,#0x10` + `0x3390 ble` → 2. Hälfte (Pfad >16, Kanäle 0…32) verlangt Zähler **≥17** — von 16 aus **unerreichbar**.
  - `0x31E4 cmp ip,#0x20` + `0x31E8 ldmdbgt` → Exit (Return) erst bei Zähler **>32**.
  ⇒ Zähler bleibt bei 16 stuck, Exit nie erreicht ⇒ **Ladebildschirm hängt ewig**.
- **Einziger ROM-Ausweg:** START-Press-Flanke-Handler `0x320C–0x3230` (liest KEYINPUT `0x04000130`, **active-low**; previous=released & current=pressed). Wenn Zähler ≤16 → `rsb r3,ip,#0x21; strle r3,[lr]` schreibt **`33 − Zähler`** (16→17). Damit ist der >16-Pfad erreichbar, Zähler läuft 17→33 selbst hoch, >32 ⇒ Epilog ⇒ Return.
- **Verifikation (Probe-Rig):**
  - probe22 Regions-Zensus **ohne** START (40 F): Zähler=**16**; Poll-Flag `[0x03007FF8]=1`; Dispatcher(`0x3D30`)/Flag-Setter(`0x3834`→`[0x03007FF8]=1`)/handler5(`0x3810`, schreibt `0x040000C6/D2`=0xB640)/VCount-Handler **alle aktiv**, IE=0x0025/IF=0x0000 ⇒ **IRQ-/Bus-Pfad i.O., NICHT der Hänger**.
  - probe22 Zensus **mit** START: Zähler=**33** (>32) → Exit ausgelöst; 2.7× mehr Instr/Fram (189k vs 70k) — Spiel arbeitet weiter.
  - probe20/21 START injiziert (F41–46): 16→17 (Flanke) → 33 (Selbst-Inkrement) → Lade-Funktion kehrt zurück (~F60) → **Bildschirm ändert sich** (`compare AE` = 31314/38400 ≈ 81.5 % Pixel).
  - probe23 Post-START (F600): DISPCNT=0x9444 (Mode 4, BG2+OBJ), **VCOUNT läuft** (PPU aktiv), Framebuffer = **exakt 1 Farbe** `0x00007FFF` (Azure RGB(0,127,255), 38400/38400 Px) — **kein Titel-Menü**.
- **Fazit:** Das Lade-Hängen ist **ROM-Verhalten** (Zähler-Cap 16 + START-only-Ausweg), **kein** Emulator-Bug im IRQ-/Bus-Pfad. Der Emulator exekutiert die ROM-Logik faithful (Zähler verläuft sauber 0→16; START-Overwrite `33−x` exakt wie disassembliert; keine dritte Inkrement-Stelle — nur `0x3178`/`0x3350`/`0x33C8`/`0x3230`).
- **Offen / NICHT verifiziert:**
  1. **Echtes Gerät nicht verfügbar** — ob Hardware dasselbe Cap-Zeigt, ist ungetestet. (Cap-Logik ist deterministischer ROM-Code; Emulator-Parität per Disassembly+Census belegt.)
  2. **Post-START-Azure-Bildschirm:** Spiel erreicht kein Titel-Menü. Verdacht: START-Skip umgeht eigentliche Initialisierung, ODER dieses ROM (Hack-Tag „[hI]") rendert Mode-4-Inhalte unvollständig. **Nicht aufgelöst.**
  3. **Verrackelter Text** auf dem Ladebildschirm (Mode-4-OBJ-Font-Tile-Mapping) = separates Render-Thema (siehe OBJ-Wrap-Fix `d26f77c`).
- **Kein Code-Change** im Emulator nötig für den Lade-Hängen (faithful). Bei Wunsch nach Titel-Menü: Rendering des Post-START-Zustands bzw. ROM-Intität/Verhalten auf echtem Gerät klären.

## Crash Bandicoot (ACQP) — Diagnose (Session)
**Gefixt & committed (087e1bb):** THUMB BL/BLX lr-Bit0 + THUMB ADD/SUB 3-Operand-Decode.
Suite 44/44 gruen, Golden-Paritaet C++ wiederhergestellt (CHECKSUM bc551859).
**Blocker (offen):** Crash bootet (Cart OK, EWRAM-Init 47537 Writes, Palette 258, IRQ-Setup
IE/IF/IME) entgleist aber bei der Boot-Initialisierung: nie VRAM-Writes, DISPCNT bleibt 0x40
(kein echter Modus), CPU landet bei pc=0x150 (BIOS-Shim-IRQ-Handler-Bereich; Handler 0x140
dispatchet via [0x03007FFC]). Emulator hat volle dot-accurate IRQ-Logik (VBlank/HBlank via
PPU) -- also nicht "VBlank fehlt". C++ rendert dasselbe ROM ebenfalls schwarz (fruehere
Verifikation) => geteiltes Limit (Boot/BIOS-shim-Ebene), kein reiner Rust-Portierungsbug.
**Naechste moegliche Schritte:** (a) IRQ-Dispatch-Detailtrace ([0x03007FFC]-Inhalt, wann IRQ
feuert), (b) Boot-/BIOS-shim-Kompatibilitaet pruefen, (c) C++-Trace direkt vergleichen.
