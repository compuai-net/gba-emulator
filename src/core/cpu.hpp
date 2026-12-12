#pragma once
#include <cstdint>
#include "bus.hpp"

namespace gba {
    class Writer;
    class Reader;

// ARM7TDMI CPU state + ARM-mode and Thumb-mode interpreters (Steps 04/05).
//
// PC model: r[15] is maintained as (address of the instruction being executed)
// + 8, matching ARM pipeline semantics. The interpreter fetches from r[15]-8,
// computes an explicit `next` fetch address for branches / PC writes, and on
// exit stores r[15] = next + 8. Instructions that read PC observe r[15].
// Thumb note: real Thumb PC = addr+4; here r[15] still == addr+8, so Thumb
// PC-relative operands use (r[15]-4) == addr+4.
//
// Encoding provenance: the host `as` is x86-only, so ARM/Thumb encodings were
// derived with keystone-engine 0.9.2 + capstone 5.0.7 (installed under
// /workspace) and cross-checked by round-trip disassembly. Where the two tools
// agree we match them. NOTHING here is verified against real ARM hardware --
// see WORKSTATE.md; the multiply field mapping, the MRS/MSR/SWP "misc"
// discriminators, the Thumb DP flag details, the BL imm11-only decode and the
// LSR/ASR imm5==0 behaviour are keystone/capstone-derived and explicitly
// flagged for Step 13 compatibility testing.
struct Cpu {
    uint32_t r[16] = {};      // r13=sp r14=lr r15=pc (r15 == fetch_addr + 8)
    uint32_t cpsr = 0xD3;     // N/Z/C/V clear, SVC mode (0x13), IRQ+FIQ masked
    bool thumb = false;       // T state; BX / exceptions / SPSR-restore set this

    Bus* bus = nullptr;
    uint64_t cycles = 0;

    // --- Step 05: processor modes -----------------------------------------
    // CPSR mode field is bits[4:0]. GBA/ARMv4 modes:
    enum : int { MODE_USR = 0x10, MODE_FIQ = 0x11, MODE_IRQ = 0x12,
                MODE_SVC = 0x13, MODE_ABT = 0x17, MODE_UND = 0x1B };
    int mode() const { return cpsr & 0x1F; }
    void setMode(int m) { cpsr = (cpsr & ~0x1Fu) | (uint32_t)m; }
    // Bank index for the per-mode SPSR array: USR=0 (no real bank), FIQ=1,
    // IRQ=2, SVC=3, ABT=4, UND=5. Unknown modes fall back to 0.
    static int bankIdx(int m);
    uint32_t spsrBank[6] = {};   // SPSR per banked mode (saved CPSR on entry)
    // Step 06 fix: per-mode LR bank (r14). On real ARM every privileged mode
    // has its own r13/r14; an exception overwrites the target mode's r14.
    // Step 14b fix: r13 (SP) is banked too. The old "BIOS-less single SP"
    // design let the game's IWRAM IRQ handler push onto the interrupted
    // mode's stack: SpongeBob's tile-copy frame at [0x3007f5c..0x3007f78]
    // was overwritten by the shim+handler pushes, and the game's conditional
    // `ldmdbge sp,{r4..pc}` popped the IRQ's saved regs (r4=SPSR!, pc=shim
    // LR) -> open-bus jump at ~30M cycles, no title screen. Reset seeds every
    // bank with the hardware reset value 0x03007FE0 (GBATEK SP_irq), so a mode
    // the game never initializes still has a valid IWRAM stack. USR/System
    // share slot 0. switchMode()/MSR/restoreCpsrOnReturn() swap r13+r14.
    uint32_t r14Bank[6] = {};
    uint32_t spBank[6] = {};
    void switchMode(int newMode);

    // --- Step 05: interrupt master enable + EI delay (gboy lesson) --------
    bool ime = false;            // GBA master enable (internal; no MMIO bit)
    bool eiPending = false;      // ei() raises ime at the NEXT instruction boundary
    bool halted = false;         // Step 06: HALT mode (GBATEK 0x04000301 HALTCNT).
                                 // While set the CPU executes nothing; it wakes
                                 // when (IE & IF) != 0 (GBATEK: "the CPU is paused
                                 // as long as (IE AND IF)=0").
    void ei();                   // schedule delayed IME raise
    void di();                   // clear IME and cancel a pending ei()
    // IRQ dispatch at an instruction boundary. Returns true when an exception
    // was taken. Requires ime && !(cpsr.I). IE/IF read from MMIO (0x04000200 /
    // 0x04000202, GBATEK). All IRQ bits share vector 0x18 (lowest bit = highest
    // priority, but the vector is fixed).
    bool pollIrq(Bus& bus);

    // Exception vectors live at vectorBase + {SWI 0x08, IRQ 0x18, FIQ 0x1C}.
    // Real hardware: vectorBase == 0 (BIOS at 0x00000000). Test hook: the
    // harness points vectorBase at EWRAM and installs a handler there.
    uint32_t vectorBase = 0x00000000u;

    // Take an exception: save CPSR into the NEW mode's SPSR (with the T bit
    // carried in CPSR bit 24 -- emulator convention), switch mode, force ARM
    // state (thumb=false, T=0), write the banked LR, jump to `vector`.
    void enterException(uint32_t vector, int newMode, bool setI, bool setF,
                        uint32_t retAddr);
    // Exception return helper: a MOVS/SUBS that writes PC in a banked mode
    // restores CPSR from that mode's SPSR (and re-syncs the thumb flag).
    void restoreCpsrOnReturn();
    // Native SWI #6 (Div) service -- see cpu.cpp. Invoked from the SWI trap
    // paths (ARM + Thumb) when the SWI number is 6 (BIOS-less bridge).
    void svcDiv();
    // HLE BIOS: native SWI service run at trap time (bios_hle.cpp).
    void hleSwi(uint32_t n, uint32_t swiAddr);
    // HLE IntrWait retry marker: address of the SWI being re-executed after a
    // halted wait (so the retry does not discard the flag that ended the wait).
    uint32_t hleWaitAddr = 0xFFFFFFFFu;

    // CPSR condition-flag helpers.
    bool flagN() const { return (cpsr >> 31) & 1; }
    bool flagZ() const { return (cpsr >> 30) & 1; }
    bool flagC() const { return (cpsr >> 29) & 1; }
    bool flagV() const { return (cpsr >> 28) & 1; }
    void setFlags(bool n, bool z, bool c, bool v) {
        cpsr = (cpsr & 0x0FFFFFFFu) | ((uint32_t)n << 31) | ((uint32_t)z << 30)
             | ((uint32_t)c << 29) | ((uint32_t)v << 28);
    }

    // Condition-code evaluation (bits[31:28]); cond 0xE/0xF treat AL.
    bool condHolds(uint32_t cond) const;

    // Reset to GBA boot state: PC = romBase + 8 (boot skips the vector table),
    // SVC mode, IRQ/FIQ masked, all GP regs 0.
    void reset(uint32_t romBase);
    // Step 12: savestates.
    void saveState(Writer& w) const;
    bool loadState(Reader& rd);

    // returns cycles consumed by this instruction
    uint32_t step();          // boundary (IRQ poll + EI delay) then dispatch
    uint32_t stepArm();       // full ARM-mode interpreter (Step 04 + SWI)
    uint32_t stepThumb();     // full 16-bit Thumb interpreter (Step 05)

    // helper hooks for tracing.  DEFAULT-INITIALIZED: the Step 14 Machine
    // refactor exposed that this raw function pointer used to rely on lucky
    // zeroed stack slots (the CLI segfaulted calling garbage once the Machine
    // member layout changed the stack layout).  nullptr = tracing off.
    void (*traceInstr)(uint32_t pc, uint32_t raw, const uint32_t* r, uint32_t cpsr) = nullptr;
};

} // namespace gba
