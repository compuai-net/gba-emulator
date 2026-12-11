#pragma once
#include <cstdint>
#include "bus.hpp"

namespace gba {

// ARM7TDMI CPU state + ARM-mode interpreter (Step 04).
//
// PC model: r[15] is maintained as (address of the instruction being executed)
// + 8, matching ARM pipeline semantics. The interpreter fetches from r[15]-8,
// computes an explicit `next` fetch address for branches / PC writes, and on
// exit stores r[15] = next + 8. Instructions that read PC observe r[15].
//
// Encoding provenance: the host `as` is x86-only, so ARM encodings were derived
// with keystone-engine 0.9.2 + capstone 5.0.7 (installed under /workspace) and
// cross-checked by round-trip disassembly. Where the two tools agree we match
// them. NOTHING here is verified against real ARM hardware -- see WORKSTATE.md;
// the multiply field mapping and the MRS/MSR/SWP "misc" discriminators are
// keystone-derived and explicitly flagged for Step 13 compatibility testing.
struct Cpu {
    uint32_t r[16] = {};      // r13=sp r14=lr r15=pc (r15 == fetch_addr + 8)
    uint32_t cpsr = 0xD3;     // N/Z/C/V clear, SVC mode (0x13), IRQ+FIQ masked
    bool thumb = false;       // T state (Step 05 implements Thumb; BX sets this)

    Bus* bus = nullptr;
    uint64_t cycles = 0;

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

    // returns cycles consumed by this instruction
    uint32_t step();          // dispatch on thumb flag
    uint32_t stepArm();       // full ARM-mode interpreter (Step 04)
    uint32_t stepThumb();     // stub until Step 05

    // helper hooks for tracing
    void (*traceInstr)(uint32_t pc, uint32_t raw, const uint32_t* r, uint32_t cpsr);
};

} // namespace gba
