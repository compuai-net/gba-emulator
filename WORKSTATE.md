# Work state — GBA emulator

## Goal
Implement the 14-step GBA emulator plan in /workspace/gba-emulator-plan/; test ROM = SpongeBob (in /workspace/gba-testrom/).

## Current status
**Step 01 DONE & verified** (build + tests green, first git commit). Next: **Step 02 — headless harness, tracer, golden test infra.**

## Step 01 acceptance — all met
- [x] CMakeLists.txt (C++17, -Wall -Wextra -Werror in Debug), targets gba_core (static, no GUI deps) / gba_cli / gba_gui (placeholder).
- [x] Layout: include/gba.h, src/core/, src/cli/, src/gui/, tests/{asm,roms,golden}, docs/, scripts/run-tests.sh.
- [x] Clean configure+build from empty build dir (cmake -B build -G Ninja, exit 0).
- [x] gba_cli --help works; dummy ROM run prints frame counter (run-tests.sh PASS).
- [x] Bonus: Bus full memory-map routing implemented (Step 03 will add real MMIO dispatch); EWRAM self-test OK; SpongeBob ROM loads.
- [x] git repo initialized, commit 1: "Step 01: repo skeleton ...".

## Next: Step 02 requirements (from steps/step-02-headless-harness-tracer.md)
- [ ] CLI flags: --rom, --frames N, --png out.png, --wav out.wav, --trace file.log, --max-cycles.
- [ ] trace.hpp: instruction trace (PC, op, full register dump) + MMIO trace (addr, value, size, PC context) — Bus already exposes setMemTrace.
- [ ] Framebuffer uint32_t[240*160] owned by core; CLI writes PNG (vendor stb_image_write or tiny writer).
- [ ] Audio sink: ring buffer; CLI dumps WAV at fixed 48 kHz.
- [ ] Golden system: tests/golden/ + md5; run-tests.sh compares (PNG/WAV byte-identical).
- [ ] First dummy test ROM: infinite loop + one write to scratch address (validates trace plumbing). NOTE: dummy.gba from Step 01 is placeholder-only; Step 02 dummy needs a real (tiny) ARM/Thumb program — can hand-assemble machine code bytes with python.
- Acceptance: dummy ROM trace file contains its instruction stream; golden md5 recorded; re-run byte-identical.

## How to build/test
cd /workspace/gba-emulator && cmake -B build -G Ninja && cmake --build build && ./scripts/run-tests.sh
SpongeBob run: ./build/gba_cli --rom "/workspace/gba-testrom/SpongeBob SquarePants - Battle for Bikini Bottom (U) [hI].gba" --frames 5 --dump-ewram
