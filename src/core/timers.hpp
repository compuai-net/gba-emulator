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
//   - TMxH: bits 0-1 prescaler (0=F/1, 1=F/64, 2=F/256, 3=F/1024);
//     bit 2 count-up timing/cascade (TM1..TM3 tick once per overflow of the
//     previous timer; prescaler ignored then); bits 3-5 unused;
//     bit 6 timer IRQ enable; bit 7 start/stop.
//   - Counter increments per tick; 0xFFFF -> reload is an overflow and raises
//     IF bit 3+i when bit 6 is set (GBATEK IF: bit 2 = V-Counter match,
//     bits 3..6 = Timer 0..3 overflow).
//   - While disabled the counter mirrors the reload value (read-back sane).
//
// NOT modeled (Step 08 scope): event-input clocking, low-power flag (bit 0),
// cycle-exact tick alignment, reserved prescaler codes beyond the &7 mask.
#include <cstdint>

namespace gba {
    class Writer;
    class Reader;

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
    // Step 12: savestates (TM0..TM3 + overflow totals).
    void saveState(Writer& w) const;
    bool loadState(Reader& rd);
    // Diagnostic (irq-storm investigation): cumulative overflow counts per timer.
    uint64_t ovfTotal[4] = {};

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
