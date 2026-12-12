#include "timers.hpp"
#include "bus.hpp"

namespace gba {

// GBATEK TMxH bits 0-1: prescaler selection (0=F/1, 1=F/64, 2=F/256,
// 3=F/1024); bits 3-5 are unused. With bit 2 (count-up timing) set on
// TM1..TM3 the prescaler is ignored and the timer ticks once per overflow
// of the previous timer (handled in step()).
static uint32_t divider(uint16_t ctrl) {
    static const uint32_t kDiv[4] = {1, 64, 256, 1024};
    return kDiv[ctrl & 3u];
}

void Timers::reset() {
    for (Timer& T : t_) {
        T.reload = T.ctrl = T.counter = 0;
        T.acc = 0;
        T.overflows = 0;
    }
}

void Timers::step(uint64_t cycles) {
    if (cycles == 0) return;
    for (int i = 0; i < 4; i++) {
        Timer& T = t_[i];
        T.overflows = 0;
        if (!(T.ctrl & 0x80)) { T.acc = 0; continue; }   // disabled
        uint64_t ticks;
        if (i > 0 && (T.ctrl & 0x04)) {
            // GBATEK bit 2 = Count-up Timing: one tick per overflow of the
            // previous timer (already processed in this same step, loop 0..3).
            // NB: the mask is 0x04 (bit 2), NOT 0x02 -- bit 1 is the prescaler
            // LSB, and testing it made prescaler codes 2/3 look "cascaded".
            ticks = t_[i - 1].overflows;
            T.acc = 0;
        } else {
            const uint32_t div = divider(T.ctrl);
            if (div == 0) { T.acc = 0; continue; }       // event/reserved
            T.acc += cycles;
            ticks = T.acc / div;
            T.acc -= ticks * div;
        }
        while (ticks--) {
            if (++T.counter == 0) {                       // 0xFFFF wrapped
                T.counter = T.reload;
                T.overflows++; ovfTotal[i]++;
                // Step 10: the DMA-sound FIFOs replay one 8-bit sample per
                // overflow of their selected timer (SOUNDCNT_H bit 10/14) --
                // regardless of the Timer IRQ-enable bit.
                bus_->soundTimerOverflow(i);
                // GBATEK TMxH bit 6 = Timer IRQ Enable. Bit 2 is the
                // count-up/cascade flag -- testing bit 2 here (the old code)
                // missed "IRQ on without cascade" and fired spurious IRQs for
                // "cascade without IRQ". IF flags per GBATEK: Timer0..3 are
                // bits 3..6 (bit 2 is the V-Counter match flag).
                if (T.ctrl & 0x40) bus_->raiseIrq(1u << (3 + i));
            }
        }
    }
}

void Timers::onWrite(uint32_t addr, uint32_t val, uint8_t size) {
    const int i = (int)((addr - 0x04000100u) >> 2);
    const uint32_t off = (addr - 0x04000100u) & 3u;
    Timer& T = t_[i];
    // Apply one 16-bit half: off 0/1 -> TMxL (reload), off 2/3 -> TMxH (ctrl).
    auto setHalf = [&](bool hi, uint16_t v) {
        if (!hi) {
            T.reload = v;
            // Step 08 (GBATEK): a TMxL write takes effect IMMEDIATELY -- the
            // counter is reloaded at once even while the timer runs (while
            // stopped it mirrors the reload; same assignment either way).
            T.counter = v;
            T.acc = 0;
        } else {
            const bool wasOn = (T.ctrl & 0x80) != 0;
            T.ctrl = v;
            const bool isOn = (v & 0x80) != 0;
            if (wasOn != isOn) { T.counter = T.reload; T.acc = 0; }
        }
    };
    if (size == 4) {
        setHalf(false, (uint16_t)(val & 0xFFFFu));
        setHalf(true, (uint16_t)(val >> 16));
    } else if (size == 2) {
        setHalf(off >= 2u, (uint16_t)val);
    } else {                                              // size 1
        const uint32_t bit = (off & 1u) ? 8u : 0u;
        if (off >= 2u) {
            const uint16_t cur = (uint16_t)((T.ctrl & ~(0xFFu << bit)) | (val << bit));
            const bool wasOn = (T.ctrl & 0x80) != 0;
            T.ctrl = cur;
            if (wasOn != ((cur & 0x80) != 0)) { T.counter = T.reload; T.acc = 0; }
        } else {
            const uint16_t cur = (uint16_t)((T.reload & ~(0xFFu << bit)) | (val << bit));
            T.reload = cur;
            T.counter = cur;   // Step 08: write-while-running reloads at once
            T.acc = 0;
        }
    }
}

uint32_t Timers::onRead(uint32_t addr, uint8_t size) const {
    const int i = (int)((addr - 0x04000100u) >> 2);
    const uint32_t off = (addr - 0x04000100u) & 3u;
    const Timer& T = t_[i];
    if (size == 4) return (uint32_t)T.counter | ((uint32_t)T.ctrl << 16);
    if (off < 2u) return T.counter;                       // TMxL reads = counter
    return T.ctrl;                                        // TMxH reads = control
}

} // namespace gba
