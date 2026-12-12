#pragma once
// Step 06 (pulled forward from Step 08): minimal GBA timer block (TM0..TM3).
//
// Why pulled forward: the SpongeBob acceptance ROM programs TM0/TM1 (cascade,
// no IRQ) and TM2 (reload 0xFC00, IRQ-on-overflow bit set, IE bit 5 enabled)
// during boot and then polls TM2CNT_L (~once per frame). With frozen counters
// the game never leaves its boot/wait loop, so Step 06's commercial-ROM
// acceptance criterion cannot be met without at least counting timers.
//
// Modeled (GBATEK "Timer 0-3"):
//   - TMxL: reload value on write; READS return the live counter.
//   - TMxH: bit 7 enable; bits 6-3 prescaler (/1, /64, /256, /1024, /8192,
//     event); bit 2 IRQ on overflow; bit 1 cascade (clocked by the previous
//     timer's overflow events).
//   - Counter increments per tick; 0xFFFF -> reload is an overflow and raises
//     IF bit 3+i when bit 2 is set (Timer0=IF3 .. Timer3=IF6).
//   - While disabled the counter mirrors the reload value (read-back sane).
//
// NOT modeled (Step 08 scope): event-input clocking, low-power flag (bit 0),
// cycle-exact tick alignment, reserved prescaler codes beyond the &7 mask.
#include <cstdint>

namespace gba {

class Bus;

class Timers {
public:
    explicit Timers(Bus* bus) : bus_(bus) {}
    void reset();
    // Advance all timers by `cycles` master-clock cycles; raise IRQs as needed.
    void step(uint64_t cycles);
    // Route a Bus access inside 0x4000100..0x400010F (the MMIO registry is
    // bypassed for this window: Timers owns the state).
    void onWrite(uint32_t addr, uint32_t val, uint8_t size);
    uint32_t onRead(uint32_t addr, uint8_t size) const;

private:
    struct Timer {
        uint16_t reload = 0;    // TMxL written value
        uint16_t ctrl = 0;      // TMxH
        uint16_t counter = 0;   // live counter (mirrors reload while disabled)
        uint64_t acc = 0;       // fractional-cycle accumulator
        uint64_t overflows = 0; // overflows emitted in the current step() (cascade)
    };
    Timer t_[4];
    Bus* bus_;
};

} // namespace gba
