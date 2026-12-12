#include "timers.hpp"
#include "bus.hpp"

namespace gba {

// GBATEK prescaler field (TMxH bits 6-3): /1, /64, /256, /1024, /8192,
// event. Codes 5-7 are event/reserved -> no automatic clock. The field is
// masked to 3 bits (documented deviation: a reserved code such as 0b1000
// aliases onto /1, matching the common emulator treatment; SpongeBob's TM2
// uses exactly that case).
static uint32_t divider(uint16_t ctrl) {
    static const uint32_t kDiv[8] = {1, 64, 256, 1024, 8192, 0, 0, 0};
    return kDiv[(ctrl >> 3) & 7];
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
        if (i > 0 && (T.ctrl & 0x02)) {
            // Cascade: one tick per overflow of the previous timer, which has
            // already been processed in this same step (loop runs 0..3).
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
                T.overflows++;
                if (T.ctrl & 0x04) bus_->raiseIrq(1u << (3 + i));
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
            if (!(T.ctrl & 0x80)) T.counter = v;         // disabled: mirror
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
            if (!(T.ctrl & 0x80)) T.counter = cur;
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
