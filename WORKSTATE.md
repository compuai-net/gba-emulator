# Work state

## Goal
Implement the GBA emulator from /workspace/gba-emulator-plan/ (14 steps), test ROM = SpongeBob (U) [hI].
User writes German; replies in German. Standing instruction: keep WORKSTATE / PROJECT_KNOWLEDGE updated
and committed ("Continue and make checkpoints"). Finish a step before stopping.

## Current status
**Step 07 (windows + colour special effects) DONE and golden-verified this commit.** WIN0/WIN1 + outside
window masks (WIN0H/WIN0V/WIN1H/WIN1V, WININ/WINOUT, DISPCNT bits 13-15) plus the brightness colour-effect
path (BLDCNT modes 0-3, BLDALPHA EVA/EVB, BLDY EVY) are implemented in `src/core/ppu.cpp` and covered by
22 new PPU unit checks (44 -> 66). A homebrew window/effect test ROM `tests/roms/winfx.gba`
(`tests/asm/gen_winfx_test.py`) renders a solid-red BG0 with a brightened WIN0 rectangle over the blue
backdrop; golden `tests/golden/winfx.{png,trace.log,wav}` recorded. **Also fixed a genuine display bug:**
the CLI PNG converter (`src/cli/main.cpp`) decoded the GBA framebuffer as BGR555 (bits 0-4 = blue) while the
GBA hardware and `Ppu::applyFade` use RGB555 (bits 0-4 = **red**); re-pointed it to RGB555. This is a pure
R<->B channel swap (proven pixel-exact on mode3.png: old (247,0,0) -> new (0,0,247), zero non-swap diffs);
only `mode3.png` golden changed (dummy/scroll are grayscale/empty), re-recorded.
Earlier in this line of work: Step 06 SWI/LR-clobber fix (per-mode r14 banking + non-SVC boot mode) and the
Step-10 APU sound-window fix (APU re-pointed from the wrong 0x4000600 window to the real 0x4000060 sound
block; sound FIFO feed 0 -> 71,971 writes/300f, WAV audible). SpongeBob's title is STILL not rendered — the
cart paints its loading screen + audio but never transitions (parked in the loading/audio state machine;
needs deep RE of the loader or the full BIOS, Step 13).
Full suite green: unit 85/85, ARM 56/56, Thumb 43/43, PPU 66/66, DMA 20/20, APU 27/27; all ROM goldens
(dummy/mode3/scroll/winfx) byte-identical across separate process runs (`bash scripts/run-tests.sh` →
EXIT=0, "all ROMs OK (golden-verified)").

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

SpongeBob (acceptance (c)) still BLOCKED: the timer fix (d7846b1) got it out of the old HALT loop and the
SWI/LR-clobber fix (this commit) got it out of the `bl wrapper; swi; mov pc,lr` BIOS-call loop — it now boots
far (VRAM clear, palette, DISPCNT, ~196 KB EWRAM decompress) AND runs its IWRAM audio driver (DMA2CNT_H
0xb640/0x0 re-arm loop, sound-FIFO feed) — but the title still does NOT render: the ROM is parked in a
loading/audio state machine (see "SpongeBob boot state"). Rendering it needs the APU (Step 10) finished or
deep RE of the audio/loading driver.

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

## Facts
- Correct GBA map: EWRAM 0x02000000 (256K), IWRAM 0x03000000 (32K), IO 0x04000000, Palette 0x05000000,
  VRAM 0x06000000, OAM 0x07000000, ROM 0x08000000.
- Semantics derived from keystone/capstone + GBATEK; NOT verified against real ARM hardware (Step 13).
- Toolchain: cmake 3.31.7, ninja, g++ 14.2, python3 + keystone/capstone. Debug = -Wall -Wextra -Werror.
  /tmp may be noexec; build/run from /workspace. nasm NOT installed; tests/asm/ has gen_*.py ROM builders.
- run-tests.sh invokes gba_cli with --dump-ewram; manual trace comparisons MUST include that flag or
  they mismatch the deadbeef EWRAM-selftest trace lines (false "stale golden" alarm, 2026-12-12).

## Next (Step 07 remainder -> Step 08+)
- Step 07 windows + colour effects — DONE (this commit). Remaining Step-07 scope still open per plan:
  affine BGs (BG2/BG3 rotation+scale, matrix regs 0x1000-0x101F), mid-frame display switching / HBlank-IRQ
  tricks, and OBJ-window interplay polish. These are larger and can be a follow-up commit.
- SpongeBob commercial title — STILL BLOCKED (loading/audio state machine); revisit at Step 13 (BIOS) or
  via deep RE of the cart loader. The APU sound-window fix got audio flowing but the title transition is
  gated on the loader, not the APU.
- Recommendation: continue Step 07 (affine BGs) or move to Step 08 (timers were already pulled forward in
  Step 06) / Step 09 (interrupts) per plan order. Keep checkpointing WORKSTATE / PROJECT_KNOWLEDGE.

