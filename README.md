# gba

A Game Boy Advance emulator written from scratch in C++17, following a
14-step implementation plan with golden-file regression testing at every step.

Validated against a real commercial cartridge (SpongeBob SquarePants — Battle
for Bikini Bottom (U) [hI], 8 MiB) plus a self-written dummy ROM.

## Features (current state: Step 06, work in progress)

- **CPU** — ARM7TDMI ARM-mode interpreter (Step 04) and Thumb-mode with
  exceptions/IRQ machinery (Step 05): full 16-bit Thumb subset, BX
  interworking, processor modes with banked SPSR, BL/BLX-immediate.
- **Bus** — table-driven MMIO registry with 97 GBATEK-documented registers
  (0x04000000–0x04000301), ROM/EWRAM/IWRAM/VRAM/OAM/palette routing
  (Step 03).
- **PPU** — line-based dot-counted renderer (1232 cycles/line, 228 lines),
  modes 3/4/5, BG text mode, sprite (OBJ) pipeline, VBlank/HBlank IRQ timing.
- **DMA** — 4 channels (general + sound), VBlank/HBlank triggers,
  write-through MMIO mirrors.
- **Headless harness** — instruction/memory traces, framebuffer→PNG,
  audio ring→WAV, byte-identical golden tests (Step 02).
- **Cartridge header parsing** with title/game-code/checksum diagnostics.

Known limitations: no BIOS (games boot via a generated BIOS shim), no Halt
mode yet, no sound channels yet (Step 09), no GUI yet (Step 14). The title
screen of the test ROM is not rendered yet — the emulator stalls in the ROM's
Halt-mode idle loop (diagnosed, next work item).

## Building

Requirements: CMake ≥ 3.16, a C++17 compiler (g++/clang), Ninja (optional),
Python 3 (test generators), optional: keystone-engine + capstone (only for
regenerating encoding tables).

```sh
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug
cmake --build build
scripts/run-tests.sh        # golden-verified regression suite
```

Run it:

```sh
./build/gba_cli --rom some.gba --frames 60 --png out.png --trace trace.log
```

## Testing

Every step is locked in by golden files (`tests/golden/`): CPU ARM (45/45),
CPU Thumb (43/43), MMIO units (64 checks), PPU (44 checks), DMA (20 checks) and
the dummy-ROM trace/PNG/WAV goldens. Test ROM encodings were cross-verified
with keystone 0.9.2 + capstone 5.0.7; see PROJECT_KNOWLEDGE.md for the details.

## Layout

```
src/core/     emulator core (no GUI/audio deps by contract)
src/cli/      headless driver (gba_cli)
src/gui/      placeholder GUI (Step 14)
tests/        unit + golden test harness
scripts/      test runner, MMIO table + BIOS shim generators
docs/         MMIO register documentation, step previews
```

## References

- GBATEK — Ultimate GBA hardware reference (register semantics, timings)
- ARM7TDMI Technical Reference Manual (exception/banking semantics)
