#pragma once
#include <cstdint>
#include "bus.hpp"

namespace gba {

struct Cpu {
    uint32_t r[16] = {};      // r13=sp r14=lr r15=pc
    uint32_t cpsr = 0x1F;     // IRQ|FIQ masked, THUMB=0, Supervisor
    bool thumb = false;

    Bus* bus = nullptr;
    uint64_t cycles = 0;

    // returns cycles consumed by this instruction
    uint32_t step();          // dispatch on thumb flag
    uint32_t stepArm();
    uint32_t stepThumb();

    // helper hooks for tracing
    void (*traceInstr)(uint32_t pc, uint32_t raw, const uint32_t* r, uint32_t cpsr);
};

} // namespace gba
