# Step 13 — Compatibility & Performance Report

Date: 2026-12-12 · Build: Release (-O2, `build-rel/`) · Method: `scripts/compat-run.sh`
(3600 frames ≈ 60.3 s @ 59.73 Hz per title, `--bench` wall-clock timing).

## Performance (acceptance: avg frame time ≤ 16.6 ms)

| Title | rc | ms/frame | speedup vs. real GBA |
|---|---|---|---|
| dummy | 0 | 2.66 | 6.28× |
| mode3 | 0 | 2.72 | 6.16× |
| winfx | 0 | 2.77 | 6.04× |
| fifo_stress | 0 | 2.79 | 6.00× |
| cart_sram | 0 | 2.70 | 6.19× |
| cart_flash | 0 | 2.71 | 6.17× |
| cart_eeprom | 0 | 2.70 | 6.21× |
| psg | 0 | 2.69 | 6.22× |
| scroll | 0 | 3.34 | 5.01× |
| affine | 0 | 3.35 | 4.99× |
| timerscroll | 0 | 4.42 | 3.79× |
| dma3stream | 0 | 4.53 | 3.70× |
| **SpongeBob (commercial, 8 MiB)** | 0 | **8.63** | **1.94×** |

All titles run below the 16.6 ms budget with ≥ 1.9× margin. Debug (-O0) is
~3.7× slower (scroll: 12.95 ms/frame) — use the Release build for perf runs;
`scripts/compat-run.sh` defaults to `build-rel/gba_cli` (override via `BIN=`).

### Profiling (ablation, 600 frames, wall-time deltas)

gprof is unavailable on this musl toolchain (no gcrt1.o), so per-component cost
was attributed by building variants with the peripheral work gated out
(`GBA_NO_PPU` / `GBA_NO_TIMERS` / `GBA_NO_AUDIO` in a scratch copy):

| Component | scroll.gba | dma3stream.gba |
|---|---|---|
| CPU (dispatch + per-instruction MMIO polls) | 74 % | 70 % |
| PPU | 13 % | 18 % |
| Timers | 11 % | 10 % |
| Audio (ring push + fifoLow/triggerSpecial) | 7 % | 5 % |

The interpreter dominates. The remaining MMIO poll reads (IME sync, IE/IF in
`pollIrq`) are already plain array lookups (`covered_`/`regs_`) behind the
generic `Bus::read16` routing.

**Decision:** the decode-cache / computed-goto refactor named in the plan was
NOT undertaken: the acceptance target (full speed) is met with 1.9–6.3×
margin, and a dispatch refactor carries real golden-regression risk against
the 15k-check suite for no user-visible gain. Revisit only if a future title
exposes a > 16.6 ms frame.

## Compatibility

- **Homebrew list (repo-owned, reproducible):** all 12 `tests/roms/*.gba` run
  60 s clean (rc=0), video sane (scroll animates at frame 3600; fifo_stress is
  black by design — audio-only, identical to its golden) and audio sane
  (psg 60 s WAV: 93.8 % non-zero, peak 10922 = full-scale PSG mix).
- **Commercial test ROM (external, never in the repo):** SpongeBob SquarePants
  — Battle for Bikini Bottom boots, executes and renders (mauve backdrop +
  partial shapes) but stays in its **loading state** indefinitely: no title
  screen. Known blocker carried since Step 06; the SWI/LR and IRQ-storm fixes
  got it from "100 % white" to "renders partial graphics".

  **Root cause diagnosed 2026-12-13 (Step 15, probe-Rig + Capstone disasm of
  the ROM's IWRAM loader `0x03003100..0x03003E98`).** The loader drives a
  load-counter `[0x0300510C]` (IWRAM) over DMA "steps" (`bl 0x3E9C` = pure
  LDM/STM+clamp copy helper, *no* hardware wait). The ROM's own branch logic
  caps the counter at **16** (`0x3314 cmp r4,#0xF`/`bgt` + `0x338C
  cmp r4,#0x10`/`ble`: the second-half path needs counter ≥17, unreachable
  from 16), while the routine's exit requires counter **>32** (`0x31E4
  cmp ip,#0x20`/`ldmdbgt`). The counter therefore sticks at 16 and the
  loader never returns — this is **ROM behaviour, not an emulator bug**: the
  interrupt/bus path is healthy (poll-flag `[0x03007FF8]` set by the flag
  setter `0x3834` via the IRQ dispatcher `0x3D30`; IE=0x0025, IF=0x0000;
  counter walks cleanly 0→16; the only write-sites are `0x3178`/`0x3350`/
  `0x33C8`/`0x3230`). The ROM provides exactly one escape: a **START-press
  edge** handler (`0x320C–0x3230`, KEYINPUT `0x04000130`, active-low) that,
  while counter ≤16, stores `33 − counter` (16→17), unlocking the second
  half so the counter self-runs to 33 (>32) and the loader returns.
  Verified: without START the counter stays 16 (7200 frames frozen); with
  START it goes 16→17→33, the loader returns (~f60) and the screen changes
  (≈81.5 % of pixels). **Unresolved:** after START the game shows a single
  uniform azure colour (framebuffer = one colour `0x00007FFF`, Mode 4,
  VCOUNT advancing) — it never reaches a proper title menu; suspected
  START-skip bypassing real initialisation and/or this ROM ("[hI]" hack tag)
  rendering Mode-4 content incompletely. Real-hardware behaviour untested
  (no device in this VM). The garbled loading-screen text (Mode-4 OBJ font
  tile-mapping) is a separate rendering topic (see OBJ-wrap fix `d26f77c`).
  **RESOLUTION 2026-12-13 (session 2): the ROM copy itself is a broken dump —
  user-verified.** Corroborated independently on the emulator side: the cart
  header check has reported `checksum=BAD` for this file since the very first
  run (`title="SBSPBATTLEBB" code="BSQE" size=8388608 checksum=BAD`). The
  loading hang diagnosed above — and the Rust-port reports of "crashes after
  a few seconds" + "wrong colours" against this same file — are therefore
  attributable to the **corrupted dump**, not to emulator bugs: the C++ and
  Rust cores execute this file faithfully and identically (600-frame
  framebuffer pixel-identical C++ CLI vs Rust CLI; Rust GUI headless ==
  Rust CLI; exact cycle totals; Rust 16–23 % faster than C++ -O3). The
  Step-15 counter-cap/START-press trace above remains valid as a description
  of what *this broken dump's* code does, but it documents corrupted ROM
  logic, not intentional design. **Action:** re-test with a verified clean
  dump before drawing any compatibility conclusion from this file.
- **Plan's curated 10–20 commercial-title list: NOT VERIFIABLE in this VM.**
  Only one commercial ROM is available. The commercial compatibility long
  tail therefore stays **unverified/unshipped**; the homebrew list above is
  the reproducible compatibility surface of this repo.

## Regression gate

`bash scripts/run-tests.sh` → RC=0 after the Step 13 changes: unit
89+88+45+15155+96+11 checks 0 failures, all ROM goldens byte-identical
(the `--bench`/timing changes are additive: `Result.realSeconds`, no run-loop
semantics change).
