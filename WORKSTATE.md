# Work state

## Goal
Implement the GBA emulator from /workspace/gba-emulator-plan/ (14 steps), test ROM = SpongeBob (U) [hI].
User writes German; replies in German. Standing instruction: keep WORKSTATE / PROJECT_KNOWLEDGE updated
and committed ("Continue and make checkpoints").

## Current status
Step 05 COMPLETE and verified (commit b54b0c3). Next: Step 06 — BIOS-less boot + PPU basics.

## Done (verified)
- Step 01 (1918407): skeleton, CMake/Ninja, targets, Bus routing, dummy ROM, run-tests.sh.
- Step 02 (978b68e): tracer, PNG/WAV, goldens byte-identical re-runs.
- Step 03 (1c881e0): table-driven MMIO registry (97 GBATEK registers) wired into Bus; 64/64 unit checks;
  loop-trace acceptance harness; Step 02 goldens unchanged.
- Step 04 (dcf7914): ARM7TDMI ARM-mode interpreter; 45/45 cases, golden cpu_arm.txt. FIXED the
  EWRAM/IWRAM routing-swap regression (correct map: EWRAM=0x02000000 256K, IWRAM=0x03000000 32K).
- Step 05 (b54b0c3): Thumb mode + exceptions — 43/43 (39 table + 4 hand), golden cpu_thumb.txt
  CHECKSUM 6840fc3bfe932d2f; RECORD+verify double-run byte-identical; ARM 45/45 + unit 64/64 unchanged.
  - Thumb 16-bit ISA incl. PUSH/POP with LR/PC slots (bit8 of list field, keystone-verified) and 32-bit
    BL/BLX-immediate: offset = SignExtend22(imm10<<12|J1<<11|J2<<10|imm11<<1), target = hw1addr+4+off,
    LR = hw1addr+4 (4 keystone samples, fwd+bwd). BL stays Thumb, BLX -> ARM.
  - Exceptions: modes USR/FIQ/IRQ/SVC/ABT/UND, banked SPSR (spsrBank[6], T-bit in CPSR bit24), vector
    entry, MOVS/SUBS PC,LR restores CPSR+T. IE 0x04000200 / IF 0x04000202 (W1C), IME + EI-delay
    (pollIrq BEFORE eiPending raise -> pending IRQ waits for the next boundary, gboy lesson),
    LR_irq = notExecuted+4, single vector 0x18.
  - Hand sections: hand_bx (ARM<->Thumb interworking), hand_svc, hand_irq (trace: LR_irq=0x02000004),
    hand_ei_irq (detail=7: no-early / entered / restored; trace: main executes AT the ei boundary).
  - Cpu::reset() now clears ime/eiPending (handRun reuses one Cpu — state-leak fix found via detail=4).
  - Bus read16/read8 trace-bypass param (read32 pattern); diff audited — no address constants touched.

## Facts
- gba_run is STILL a frame-counter placeholder — the CPU is harness-exercised only. Wiring Cpu::step()
  into the frame loop + booting a real ROM = Step 06. BIOS 0x00000000 = open bus (not emulated); Step 06
  uses post-BIOS init (mGBA-style) per the plan.
- Encodings derived via keystone 0.9.2 + capstone 5.0.7 (host `as` is x86-only); NOT verified against real
  ARM hardware — flagged for Step 13. ARM-mode BLX-immediate still unimplemented (documented in cpu.cpp);
  Thumb BLX-im IS implemented. RRX still has no test case.
- Documented simplification: r[16] unified — R8–R14 NOT physically banked per mode (only SPSR is banked;
  LR written on exception entry). IRQ-bank stack (R13_irq) semantics flagged for Step 06/13.
- Bus routing (correct GBA map): EWRAM 0x02000000 (256K), IWRAM 0x03000000 (32K), IO 0x04000000, Palette
  0x05000000, VRAM 0x06000000, OAM 0x07000000, ROM 0x08000000 (mirrored by romSize).
- Toolchain: cmake 3.31.7, ninja, g++ 14.2, python3 + keystone/capstone under /workspace/.local. Debug =
  -Wall -Wextra -Werror. /tmp may be noexec; build/run test binaries from /workspace.

## Next: Step 06 — BIOS-less Boot + PPU Basics (steps/step-06-boot-bus-ppu-basics.md)
- Read the acceptance criteria BEFORE claiming done: Mode-3 homebrew golden PNG; scrolling text BG smooth;
  first minutes of a known commercial Mode-0 title (SpongeBob) render a sane title screen.
- Tasks: post-BIOS boot state (registers, stacks, DISPCNT sane, PALETTE/VRAM/OAM zeroed), cart header
  parse, dot-driven PPU (HBlank=68 dots, 456 total — NEVER whole-frame-at-VBlank, plan note), Mode 3/4/5,
  Mode 0/1 text BGs, 2D OBJ sprites, HBlank/VBlank IRQ wired to the Step-05 IRQ model, CPU into gba_run.
