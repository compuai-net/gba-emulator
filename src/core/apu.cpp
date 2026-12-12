// Step 10 APU -- see apu.hpp for the modeled subset and deviations.
#include "apu.hpp"

namespace gba {

// Sound MMIO window (GBATEK "Sound Control Registers" 0x4000060-0x40000AF).
// (Step 10 originally used 0x4000600-0x400063F -- a wrong window that never
// matched the registry / retail games; fixed so the APU serves the real GBA
// sound block the cart actually writes.)
static const uint32_t kSndBase = 0x4000060u;
static const uint32_t kSndEnd  = 0x40000B0u;

// Individual register addresses inside the window (GBATEK).
static const uint32_t kSnd1CntL = 0x4000060u;  // ch1 sweep
static const uint32_t kSndCntL  = 0x4000080u;  // PSG master volume/stereo enable
static const uint32_t kSndCntH  = 0x4000082u;  // FIFO volume/enable/timer/reset
static const uint32_t kSndCntX  = 0x4000084u;  // master enable (bit 7)
static const uint32_t kSndBias  = 0x4000088u;  // sound bias (GBATEK: 0x88, was 0x86)
static const uint32_t kFifoA    = 0x40000A0u;
static const uint32_t kFifoB    = 0x40000A4u;

void Apu::writeFifo(SoundFifo& f, uint32_t val, uint8_t size) {
    // GBATEK: FIFO samples are SIGNED 8-BIT.  A write pushes its bytes
    // low-to-high ("Data 0 being located in the least significant byte which
    // is replayed first"): 8-bit = 1 sample, 16-bit = 2, 32-bit = 4.
    // Verified against SpongeBob: its software mixer streams packed 8-bit
    // samples (0xfcfcfcfc = 4x -4) via 32-bit sound-DMA words.
    const uint32_t lanes = (size >= 4) ? 4u : ((size == 2) ? 2u : 1u);
    for (uint32_t i = 0; i < lanes; i++)
        f.pushByte((uint8_t)(val >> (8 * i)));
}

void Apu::setSndCntX(uint16_t v) {
    const bool wasOn = masterEn_;
    sndCntX_ = v;
    masterEn_ = ((v >> 7) & 1) != 0;
    // GBATEK: while bit 7 is cleared, PSG + FIFO sounds are disabled and all
    // PSG registers (0x4000060-0x400007E) reset to zero; the FIFOs and the
    // replay latches reset too.  (SOUNDCNT_L at 0x80 is deliberately NOT
    // zeroed -- see the deviation note in apu.hpp.)
    if (wasOn && !masterEn_) {
        fifoA_.reset();
        fifoB_.reset();
        fifoCurA_ = fifoCurB_ = 0;
        for (uint16_t& c : chCnt_) c = 0;
    }
}

void Apu::onWrite(uint32_t a, uint32_t val, uint8_t size) {
    if (a < kSndBase || a >= kSndEnd) return;

    if (a == kFifoA) { writeFifo(fifoA_, val, size); return; }
    if (a == kFifoB) { writeFifo(fifoB_, val, size); return; }

    switch (a) {
        case kSndCntL: sndCntL_ = (uint16_t)val; break;
        case kSndCntH: {
            // GBATEK bits 11/15 (W?): FIFO A/B reset pulses.  Modelled as
            // RISING-EDGE (0->1) resets: games may hold the bit high (SpongeBob
            // writes SOUNDCNT_H=0xda06 once, keeping bits 11+15 set); a
            // level-triggered reset would then block the FIFO forever.
            const uint16_t nv = (uint16_t)val;
            if ((nv & 0x0800u) && !(sndCntH_ & 0x0800u)) { fifoA_.reset(); fifoCurA_ = 0; }
            if ((nv & 0x8000u) && !(sndCntH_ & 0x8000u)) { fifoB_.reset(); fifoCurB_ = 0; }
            sndCntH_ = nv;
            break;
        }
        case kSndCntX: setSndCntX((uint16_t)val); break;
        case kSndBias: sndBias_ = (uint16_t)val; break;
        default:
            // ch1-4 PSG CNT slots: 0x4000060-0x400007E (stored + echoed;
            // synthesis is the Step 10b increment).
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

void Apu::onTimerOverflow(int which) {
    // GBATEK "DMA-Sound Playback Procedure": on every overflow of the FIFO's
    // selected sound timer, move ONE 8-bit sample from the FIFO into the
    // sound circuit.  Independent of the Timer IRQ-enable bit.
    if (!masterEn_) return;
    if (which != 0 && which != 1) return;   // sound timers are TM0/TM1 only
    // FIFO A: timer select = SOUNDCNT_H bit 10 (0=TM0, 1=TM1); enable bits 8/9.
    if ((((sndCntH_ >> 10) & 1u) == (uint32_t)which) && (sndCntH_ & 0x0300u))
        fifoCurA_ = (int16_t)(int8_t)fifoA_.popByte();
    // FIFO B: timer select = bit 14; enable bits 12/13.
    if ((((sndCntH_ >> 14) & 1u) == (uint32_t)which) && (sndCntH_ & 0x3000u))
        fifoCurB_ = (int16_t)(int8_t)fifoB_.popByte();
}

int16_t Apu::sampleTick() {
    sampleCount_++;
    if (!masterEn_) return 0;   // master off: silence

    // Mixer (Step 10a = FIFO direct sound; PSG channels land in Step 10b).
    // GBATEK "Max Output Levels": each FIFO spans the FULL output range
    // (+/-200h = +/-512), each PSG channel a QUARTER (+/-80h = +/-128); the
    // six channels sum to +/-600h (+/-1536), mapped onto the 16-bit WAV
    // domain.  8-bit FIFO samples (-128..+127) are scaled x4 to reach the
    // +/-512 FIFO range, times the SOUNDCNT_H volume bit (0=50% -> x2,
    // 1=100% -> x4).  Mono WAV = sum over the enabled pan sides.
    int32_t total = 0;
    if ((sndCntH_ & 0x0300u) != 0)                       // A enabled R or L
        total += (int32_t)fifoCurA_ * ((sndCntH_ & 0x0004u) ? 4 : 2);
    if ((sndCntH_ & 0x3000u) != 0)                       // B enabled R or L
        total += (int32_t)fifoCurB_ * ((sndCntH_ & 0x0008u) ? 4 : 2);

    int32_t out = (total * 32768) / 1536;
    if (out > 32767)  out = 32767;
    if (out < -32768) out = -32768;
    return (int16_t)out;
}

uint32_t Apu::fifoLevel(int which) const {
    return which == 0 ? fifoA_.level() : fifoB_.level();
}

// Step 09 fix (potential bug found via SpongeBob trace analysis): the DMA
// sound refill request must only consider the FIFOs the game actually enabled
// in SOUNDCNT_H (GBATEK: bit 8/9 = DMA A enable RIGHT/LEFT, bit 12/13 = DMA B
// enable RIGHT/LEFT).  The old unconditional OR of both levels kept
// fifoLow() permanently true for any game streaming only ONE FIFO (the other
// never gets fed -> level 0 forever), so triggerSpecial() re-fired the sound
// channel on EVERY run-loop iteration: unpaced refills, drop-while-full
// pushes, and -- with IRQ-on-end -- an IF storm of DMA interrupts.
// SpongeBob enables A-LEFT + B-RIGHT (SOUNDCNT_H=0xda06), so both FIFOs stay
// considered there (verified: no regression, FIFO writes unchanged).
// Step 10: threshold = the GBATEK half-empty point "4 x 32bits (16 bytes)".
bool Apu::fifoLow() const {
    if (!masterEn_) return false;
    const bool dmaA = (sndCntH_ & 0x0300u) != 0u;
    const bool dmaB = (sndCntH_ & 0x3000u) != 0u;
    if (dmaA && fifoA_.level() <= kFifoRefillBytes) return true;
    if (dmaB && fifoB_.level() <= kFifoRefillBytes) return true;
    return false;
}

} // namespace gba
