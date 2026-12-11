# Project knowledge — GBA emulator

## Source of truth
- Plan: `/workspace/gba-emulator-plan/PLAN.md` + `steps/step-01..14-*.md` (14 steps).
- Dependency chain: 01 → 02 → 03 → 04 → 05 → 06 → 07 → (08, 09) → 10 → 11 → 12 → 13 → 14.
- Rules: no step "done" without acceptance test; golden hashes from Step 02 on; MMIO only via Bus;
  core (`gba_core`) must stay GUI-free; GUI (Step 14) uses only public `include/gba.h`.

## Test ROM
- `/workspace/gba-testrom/SpongeBob SquarePants - Battle for Bikini Bottom (U) [hI].gba`
  - 8,388,608 bytes, title `SBSPBATTLEBB`, maker `BSQE78`, entry offset `0x3F00`, first words `fa1ef00d 18206828 ...` (typical ARM `ldm sp!, {..}` prologue).
  - Header-checksum/logos: earlier quick script said mismatch, but that script was unreliable (wrong reference length/algorithm) — NOT conclusive. Verify properly in Step 06 (boot) — ROM boot behavior is the real test anyway.
- Extracted from `/workspace/uploads/d60f34e3313c-...zip`.

## Toolchain (this VM)
- cmake 3.31.7, ninja, g++ 14.2 (Alpine). Build: `cmake -B build -G Ninja && cmake --build build`.
- Build type Debug has -Wall -Wextra -Werror.

## Architecture decisions so far
- `gba_core` static lib: `src/core/{gba.cpp,bus.cpp}`, header `include/gba.h` (public API: `gba_run(Config, Result)`), `src/core/{bus.hpp,cpu.hpp}`.
- `gba_cli` (src/cli/main.cpp): flags --rom/--frames/--max-cycles/--dump-ewram (Step 02 adds --trace/--png/--wav).
- `gba_gui`: empty placeholder until Step 14.
- Bus memory map (Step 01 routing, Step 03 will add full MMIO dispatch):
  - BIOS 0x00000000: reads 0 (open bus) — NOT emulated yet (needed for Step 06 boot).
  - EWRAM 0x02000000–0x027FFFFF (256K), IWRAM 0x03000000–0x03007FFF, IO 0x04000000–0x040003FF (plain array skeleton),
    Palette 0x05000000–0x050003FF, VRAM 0x06000000–0x0600FFFF, OAM 0x07000000–0x070003FF, ROM 0x08000000–0x09FFFFFF (mirrored by modulo romSize).
  - ROM writes ignored (flash logic = Step 11). MemTraceFn hook exists (Step 02 will use it).
- Frame budget: 280593600/60 = 4,676,560 cycles/frame. Step 01 tick is a PLACEHOLDER (no CPU); real execution from Step 04.

## Known pitfalls (from gboy experience + this project)
- Region-check macros: mask-vs-base comparison bug (0x02000000 & 0x007FFFFF != 0x02000000) silently broke EWRAM; caught by --dump-ewram self-test. Keep explicit range macros (IS_*) and the self-test.
- Always check build exit code unfiltered (`tail`, never `| head` alone) before rendering/claiming success.

## Test status
- Step 01: build clean (Debug, -Werror), gba_cli --help OK, run-tests.sh dummy.gba PASS, --dump-ewram OK, SpongeBob loads+runs placeholder OK. Committed as first git commit in /workspace/gba-emulator.
