// Step 10 APU -- see apu.hpp for the modeled subset and deviations.
#include "apu.hpp"

namespace gba {

// Sound MMIO window (GBATEK "Sound Control Registers" 0x4000060-0x40000AF).
// (Step 10 originally used 0x4000600-0x400063F -- a wrong window that never
// matched the registry / retail games; fixed so the APU serves the real GBA
// sound block the cart actually writes.)
static const uint32_t kSndBase = 0x4000060u;
static const uint32_t kSndEnd  = 0x40000B0u;

// Individual register addresses inside the window.
static const uint32_t kSnd1CntL = 0x4000060u;  // ch1 sweep      (NR10)
static const uint32_t kSndCntL  = 0x4000080u;  // master vol/stereo (NR50)
static const uint32_t kSndCntH  = 0x4000082u;  // DMA enable     (NR51?)
static const uint32_t kSndCntX  = 0x4000084u;  // master enable  (NR52)
static const uint32_t kSndBias  = 0x4000086u;  // sound bias
static const uint32_t kFifoA    = 0x40000A0u;
static const uint32_t kFifoB    = 0x40000A4u;

void Apu::writeFifo(SoundFifo& f, uint32_t val, uint8_t size) {
    // Each 16-bit lane of the write pushes one s16 sample (low lane first).
    // Sound DMA normally uses 16-bit units; 32-bit writes push two samples.
    const uint32_t lanes = (size >= 4) ? 2u : 1u;
    for (uint32_t i = 0; i < lanes; i++)
        f.push((int16_t)((val >> (16 * i)) & 0xFFFFu));
}

void Apu::setSndCntX(uint16_t v) {
    const bool wasOn = masterEn_;
    sndCntX_ = v;
    masterEn_ = ((v >> 7) & 1) != 0;
    // GBATEK: clearing the master-enable bit resets the APU and the FIFOs.
    if (wasOn && !masterEn_) {
        fifoA_.reset();
        fifoB_.reset();
    }
}

void Apu::onWrite(uint32_t a, uint32_t val, uint8_t size) {
    if (a < kSndBase || a >= kSndEnd) return;

    if (a == kFifoA) { writeFifo(fifoA_, val, size); return; }
    if (a == kFifoB) { writeFifo(fifoB_, val, size); return; }

    switch (a) {
        case kSndCntL: sndCntL_ = (uint16_t)val; break;
        case kSndCntH: sndCntH_ = (uint16_t)val; break;
        case kSndCntX: setSndCntX((uint16_t)val); break;
        case kSndBias: sndBias_ = (uint16_t)val; break;
        default:
            // ch1-4 CNT slots: 0x4000060-0x400007E (stored + echoed; synthesis
            // is a documented follow-up).
            if (a < kSndCntL) chCnt_[(a - kSndBase) / 2u] = (uint16_t)val;
            break;
    }
}

uint32_t Apu::onRead(uint32_t a, uint8_t size) {
    (void)size;
    if (a < kSndBase || a >= kSndEnd) return 0;

    if (a == kFifoA || a == kFifoB) return 0;   // FIFOs are write-only

    switch (a) {
        case kSndCntL: return sndCntL_;
        case kSndCntH: return sndCntH_;
        case kSndCntX: return sndCntX_;
        case kSndBias: return sndBias_;
        default:
            if (a < kSndCntL) return chCnt_[(a - kSndBase) / 2u];
            return 0;
    }
}

int16_t Apu::sampleTick() {
    sampleCount_++;
    if (!masterEn_) return 0;   // master off: silence, no FIFO consumption

    // Direct sound: consume one FIFO A + one FIFO B sample and sum them.
    // (FIFO A/B playback is the path SpongeBob's software mixer feeds.)
    int32_t mix = 0;
    if (fifoA_.level() > 0) mix += fifoA_.pop();
    if (fifoB_.level() > 0) mix += fifoB_.pop();
    // Channel 1-4 synthesis contributes 0 in this increment (follow-up).

    if (mix > 32767)  mix = 32767;
    if (mix < -32768) mix = -32768;
    return (int16_t)mix;
}

uint32_t Apu::fifoLevel(int which) const {
    return which == 0 ? fifoA_.level() : fifoB_.level();
}

bool Apu::fifoLow() const {
    if (!masterEn_) return false;
    return fifoA_.level() < kFifoRefill || fifoB_.level() < kFifoRefill;
}

} // namespace gba
