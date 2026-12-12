// Step 10 APU -- see apu.hpp for the modeled subset and deviations.
// Step 10b adds the four PSG channels (GBATEK "GBA Sound Channel 1-4").
#include "apu.hpp"

namespace gba {

// Sound MMIO window (GBATEK "Sound Control Registers" 0x4000060-0x40000AF).
// (Step 10 originally used 0x4000600-0x400063F -- a wrong window that never
// matched the registry / retail games; fixed so the APU serves the real GBA
// sound block the cart actually writes.)
static const uint32_t kSndBase = 0x4000060u;
static const uint32_t kSndEnd  = 0x40000B0u;

// Individual register addresses inside the window (GBATEK).
static const uint32_t kSnd1CntL  = 0x4000060u;  // ch1 sweep (NR10)
static const uint32_t kSnd1CntH  = 0x4000062u;  // ch1 duty/len/env (NR11/NR12)
static const uint32_t kSnd1CntX  = 0x4000064u;  // ch1 freq/ctrl  (NR13/NR14)
static const uint32_t kSnd2CntL  = 0x4000068u;  // ch2 duty/len/env (NR21/NR22)
static const uint32_t kSnd2CntX  = 0x400006Cu;  // ch2 freq/ctrl  (NR23/NR24)
static const uint32_t kSnd3CntL  = 0x4000070u;  // ch3 stop/wave select (NR30)
static const uint32_t kSnd3CntH  = 0x4000072u;  // ch3 length/volume (NR31/NR32)
static const uint32_t kSnd3CntX  = 0x4000074u;  // ch3 freq/ctrl  (NR33/NR34)
static const uint32_t kSnd4CntL  = 0x4000078u;  // ch4 length/env (NR41/NR42)
static const uint32_t kSnd4CntH  = 0x400007Cu;  // ch4 freq/ctrl  (NR43/NR44)
static const uint32_t kSndCntL   = 0x4000080u;  // PSG master volume/stereo enable
static const uint32_t kSndCntH   = 0x4000082u;  // FIFO volume/enable/timer/reset
static const uint32_t kSndCntX   = 0x4000084u;  // master enable (bit 7) + ON flags
static const uint32_t kSndBias   = 0x4000088u;  // sound bias (GBATEK: 0x88)
static const uint32_t kWaveRam   = 0x4000090u;  // ch3 wave RAM (16 bytes)
static const uint32_t kFifoA     = 0x40000A0u;
static const uint32_t kFifoB     = 0x40000A4u;

// ---------------------------------------------------------------------------
// PSG helpers
// ---------------------------------------------------------------------------

// Tone frequency index -> per-tick 16.16 phase increment.
// f = 131072/(2048-n) Hz; ticks/s = 48000 -> inc = (131072<<16)/((2048-n)*48000).
static uint32_t toneIncFor(uint16_t n) {
    if (n > 2047) n = 2047;
    return (uint32_t)(((uint64_t)131072 << 16) / ((uint64_t)(2048 - n) * 48000u));
}

// CH3 sample-rate index -> per-tick 16.16 digit increment.
// rate = 2097152/(2048-n) digits/s -> inc = (2097152<<16)/((2048-n)*48000).
static uint32_t digitIncFor(uint16_t n) {
    if (n > 2047) n = 2047;
    return (uint32_t)(((uint64_t)2097152 << 16) / ((uint64_t)(2048 - n) * 48000u));
}

void Apu::PsgTone::setFreq(uint16_t f) {
    if (f > 2047) f = 2047;
    freq = f;
    toneInc = toneIncFor(f);
}

void Apu::PsgTone::restart() {
    // "Initial" (NRx4 bit 15): restart sound -- length, envelope, phase reset.
    len.acc = 0;
    off = false;
    phase = 0;
    env.vol = env.init;
    env.acc = 0;
    started = true;
}

void Apu::PsgCh3::restart() {
    len.acc = 0;
    lengthAcc = 0;
    off = false;
    digitAcc = 0;
    digitsPlayed = 0;
    curBank = bank;
    loadBank(curBank);
    started = true;
}

void Apu::PsgCh3::loadBank(uint8_t b) {
    // GBATEK playback order: MSB of byte 0, LSB of byte 0, MSB of byte 1, ...
    // Digit 0 must fall out of the shift register FIRST, so it sits in the
    // least significant nibble (output = low nibble, shift right by 4).
    // Digits d0..d15 pack into shLo, d16..d31 into shHi (128-bit register).
    const uint8_t* ram = waveRam_[b & 1];
    uint64_t lo = 0, hi = 0;
    for (int i = 0; i < 16; i++) {
        const uint64_t dHi = (uint64_t)(ram[i] >> 4);
        const uint64_t dLo = (uint64_t)(ram[i] & 0xF);
        // Byte i carries digits d(2i) (MSB) and d(2i+1) (LSB); digit k sits
        // in nibble k (d0 in the low nibble, shifted out first).  Bytes 0-7
        // pack into shLo, bytes 8-15 into shHi.
        if (i < 8) { lo |= dHi << (8 * i);      lo |= dLo << (8 * i + 4); }
        else        { hi |= dHi << (8 * (i - 8)); hi |= dLo << (8 * (i - 8) + 4); }
    }
    shLo = lo;
    shHi = hi;
}

void Apu::PsgCh3::shiftDigit() {
    // GBATEK: "the entire 128 bits are shifted, and the 4 least significant
    // bits are output" -- output = current low nibble, then shift right by 4.
    shLo = (shLo >> 4) | (shHi << 60);
    shHi >>= 4;
    if (++digitsPlayed >= 32) {
        // "After all 32 samples have been played, output ... will be
        // automatically restarted": 1-bank mode repeats the same bank,
        // 2-bank mode alternates selected -> other (documented deviation).
        if (twoBanks) curBank ^= 1;
        loadBank(curBank);
        digitsPlayed = 0;
    }
}

void Apu::PsgCh4::setNoiseInc() {
    // GBATEK: Frequency = 524288 / r / 2^(s+1) Hz (r=0 -> r=0.5).
    // With r2 = (divR ? divR : 1) (i.e. r = r2/2):
    //   freq = 524288 / (r2 * 2^s)  ->  inc = (524288<<16)/(r2*2^s*48000).
    const uint32_t r2 = divR ? divR : 1u;
    const uint32_t d = r2 << shiftS;             // r2 * 2^s (s <= 15, r2 <= 7)
    noiseInc = (uint32_t)(((uint64_t)524288 << 16) / ((uint64_t)d * 48000u));
}

void Apu::PsgCh4::restart() {
    len.acc = 0;
    lengthAcc = 0;
    off = false;
    noiseAcc = 0;
    lfsr = width7 ? 0x40u : 0x4000u;   // GBATEK initial value
    noiseOut = 0;
    env.vol = env.init;
    env.acc = 0;
    started = true;
    setNoiseInc();
}

void Apu::PsgCh4::lfsrStep() {
    // GBATEK "Noise Random Generator":
    //   X = X SHR 1; IF carry THEN Out=HIGH, X = X XOR 60h (7-bit) / 6000h
    //   (15-bit) ELSE Out=LOW.
    const uint32_t carry = lfsr & 1u;
    lfsr >>= 1;
    if (carry) {
        lfsr = (uint16_t)(lfsr ^ (width7 ? 0x60u : 0x6000u));
        noiseOut = 1;
    } else {
        noiseOut = 0;
    }
}

void Apu::resetPsg() {
    ch1_ = PsgTone();
    ch2_ = PsgTone();
    ch3_ = PsgCh3();
    ch4_ = PsgCh4();
    onFlags_ = 0;
}

// Clock one output tick: length counters (256 Hz), envelopes (64/period Hz),
// sweep (1/(time*7.8ms) Hz), tone phase, wave digits, noise LFSR.
void Apu::clockPsg() {
    // CH1/CH2/CH4: units of (64-n)/256 s.  CH3: (256-n)/256 s.
    auto expLen = [](PsgLen& l, uint8_t n, uint32_t maxN) {
        if (!l.flag) return false;
        l.acc += kLenInc;
        const uint32_t target = (uint32_t)(maxN - n);
        return l.acc >= (target << 16);
    };

    // --- CH1 ---
    if (ch1_.started && !ch1_.off) {
        if (expLen(ch1_.len, ch1_.len.value, 64)) {
            ch1_.off = true;
            onFlags_ &= ~0x1u;
        }
        // envelope
        if (ch1_.env.period) {
            ch1_.env.acc += kEnvInc[ch1_.env.period & 7];
            while (ch1_.env.acc >= 65536u) {
                ch1_.env.acc -= 65536u;
                if (ch1_.env.dir) { if (ch1_.env.vol < 15) ch1_.env.vol++; }
                else               { if (ch1_.env.vol > 0)  ch1_.env.vol--; }
            }
        }
        // sweep: X(t) = X(t-1) +/- X(t-1)/2^n, period = time x 7.8 ms
        if (ch1_.sweepTime) {
            ch1_.sweepAcc += kSweepInc[ch1_.sweepTime & 7];
            while (ch1_.sweepAcc >= 65536u) {
                ch1_.sweepAcc -= 65536u;
                uint32_t f = ch1_.freq;
                const uint32_t delta = f >> ch1_.sweepShift;
                f = ch1_.sweepDir ? (f > delta ? f - delta : 0) : (f + delta > 2047 ? 2047 : f + delta);
                ch1_.setFreq((uint16_t)f);
            }
        }
        ch1_.phase = (ch1_.phase + ch1_.toneInc) & 0xFFFFu;
    }

    // --- CH2 (no sweep) ---
    if (ch2_.started && !ch2_.off) {
        if (expLen(ch2_.len, ch2_.len.value, 64)) {
            ch2_.off = true;
            onFlags_ &= ~0x2u;
        }
        if (ch2_.env.period) {
            ch2_.env.acc += kEnvInc[ch2_.env.period & 7];
            while (ch2_.env.acc >= 65536u) {
                ch2_.env.acc -= 65536u;
                if (ch2_.env.dir) { if (ch2_.env.vol < 15) ch2_.env.vol++; }
                else               { if (ch2_.env.vol > 0)  ch2_.env.vol--; }
            }
        }
        ch2_.phase = (ch2_.phase + ch2_.toneInc) & 0xFFFFu;
    }

    // --- CH3 ---
    if (ch3_.started && !ch3_.off) {
        if (expLen(ch3_.len, ch3_.length, 256)) {
            ch3_.off = true;
            onFlags_ &= ~0x4u;
        }
        if (ch3_.enabled) {
            ch3_.digitAcc += ch3_.digitInc;
            while (ch3_.digitAcc >= 65536u) {
                ch3_.digitAcc -= 65536u;
                ch3_.shiftDigit();
            }
        }
    }

    // --- CH4 ---
    if (ch4_.started && !ch4_.off) {
        if (expLen(ch4_.len, ch4_.len.value, 64)) {
            ch4_.off = true;
            onFlags_ &= ~0x8u;
        }
        if (ch4_.env.period) {
            ch4_.env.acc += kEnvInc[ch4_.env.period & 7];
            while (ch4_.env.acc >= 65536u) {
                ch4_.env.acc -= 65536u;
                if (ch4_.env.dir) { if (ch4_.env.vol < 15) ch4_.env.vol++; }
                else               { if (ch4_.env.vol > 0)  ch4_.env.vol--; }
            }
        }
        ch4_.noiseAcc += ch4_.noiseInc;
        while (ch4_.noiseAcc >= 65536u) {
            ch4_.noiseAcc -= 65536u;
            ch4_.lfsrStep();
        }
    }
}

// ---------------------------------------------------------------------------
// FIFO + register handling (Step 10/10a, unchanged semantics)
// ---------------------------------------------------------------------------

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
    // replay latches reset too, and the PSG channel state + ON flags reset
    // (Step 10b).  (SOUNDCNT_L at 0x80 is deliberately NOT zeroed -- see the
    // deviation note in apu.hpp.)
    if (wasOn && !masterEn_) {
        fifoA_.reset();
        fifoB_.reset();
        fifoCurA_ = fifoCurB_ = 0;
        for (uint16_t& c : chCnt_) c = 0;
        resetPsg();
    }
}

void Apu::onWrite(uint32_t a, uint32_t val, uint8_t size) {
    if (a < kSndBase || a >= kSndEnd) return;

    if (a == kFifoA) { writeFifo(fifoA_, val, size); return; }
    if (a == kFifoB) { writeFifo(fifoB_, val, size); return; }

    // CH3 Wave RAM (0x90-0x9F): MMIO addresses the bank that is NOT playing
    // (GBATEK NR30 bit 6 selects the playing bank).
    if (a >= kWaveRam && a < kWaveRam + 16) {
        const uint32_t off = a - kWaveRam;
        uint8_t* bank = ch3_.waveRam_[(ch3_.bank ^ 1) & 1];
        const uint32_t lanes = (size >= 4) ? 4u : ((size == 2) ? 2u : 1u);
        for (uint32_t i = 0; i < lanes && off + i < 16; i++)
            bank[off + i] = (uint8_t)(val >> (8 * i));
        return;
    }

    // PSG CNT slots (0x60-0x7E): always stored for echo; the switch below
    // decodes the registers that carry synthesis semantics.
    if (a < kSndCntL) chCnt_[(a - kSndBase) / 2u] = (uint16_t)val;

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

        // --- CH1 (Step 10b) ---
        case kSnd1CntL: {   // sweep (NR10)
            const uint16_t v = (uint16_t)val;
            ch1_.sweepShift = (uint8_t)(v & 7);
            ch1_.sweepDir   = (uint8_t)((v >> 3) & 1);   // 0=increase, 1=decrease
            ch1_.sweepTime  = (uint8_t)((v >> 4) & 7);   // 0 disables
            break;
        }
        case kSnd1CntH: {   // duty/length/envelope (NR11/NR12)
            const uint16_t v = (uint16_t)val;
            ch1_.len.value   = (uint8_t)(v & 0x3F);
            ch1_.duty         = (uint8_t)((v >> 6) & 3);
            ch1_.env.period   = (uint8_t)((v >> 8) & 7);
            ch1_.env.dir      = (uint8_t)((v >> 11) & 1);
            ch1_.env.init     = (uint8_t)((v >> 12) & 0xF);
            break;
        }
        case kSnd1CntX: {   // frequency/control (NR13/NR14)
            const uint16_t v = (uint16_t)val;
            ch1_.len.flag = ((v >> 14) & 1) != 0;
            ch1_.setFreq((uint16_t)(v & 0x7FF));
            ch1_.restart();                 // lenient: any CNT_X write starts
            onFlags_ |= 0x1u;               // (deviation; bit 15 = restart)
            break;
        }

        // --- CH2 (Step 10b) ---
        case kSnd2CntL: {   // duty/length/envelope (NR21/NR22)
            const uint16_t v = (uint16_t)val;
            ch2_.len.value   = (uint8_t)(v & 0x3F);
            ch2_.duty         = (uint8_t)((v >> 6) & 3);
            ch2_.env.period   = (uint8_t)((v >> 8) & 7);
            ch2_.env.dir      = (uint8_t)((v >> 11) & 1);
            ch2_.env.init     = (uint8_t)((v >> 12) & 0xF);
            break;
        }
        case kSnd2CntX: {   // frequency/control (NR23/NR24)
            const uint16_t v = (uint16_t)val;
            ch2_.len.flag = ((v >> 14) & 1) != 0;
            ch2_.setFreq((uint16_t)(v & 0x7FF));
            ch2_.restart();
            onFlags_ |= 0x2u;
            break;
        }

        // --- CH3 (Step 10b) ---
        case kSnd3CntL: {   // stop/wave-RAM select (NR30)
            const uint16_t v = (uint16_t)val;
            ch3_.enabled  = ((v >> 7) & 1) != 0;
            ch3_.bank     = (uint8_t)((v >> 6) & 1);
            ch3_.twoBanks = ((v >> 5) & 1) != 0;
            break;
        }
        case kSnd3CntH: {   // length/volume (NR31/NR32)
            const uint16_t v = (uint16_t)val;
            ch3_.length   = (uint8_t)(v & 0xFF);
            ch3_.len.value = (uint8_t)(v & 0xFF);
            ch3_.volSel   = (uint8_t)((v >> 13) & 3);
            ch3_.forceVol = ((v >> 15) & 1) != 0;
            break;
        }
        case kSnd3CntX: {   // frequency/control (NR33/NR34)
            const uint16_t v = (uint16_t)val;
            ch3_.len.flag = ((v >> 14) & 1) != 0;
            ch3_.rate = (uint16_t)(v & 0x7FF);
            ch3_.digitInc = digitIncFor(ch3_.rate);
            ch3_.restart();
            onFlags_ |= 0x4u;
            break;
        }

        // --- CH4 (Step 10b) ---
        case kSnd4CntL: {   // length/envelope (NR41/NR42)
            const uint16_t v = (uint16_t)val;
            ch4_.len.value   = (uint8_t)(v & 0x3F);
            ch4_.env.period   = (uint8_t)((v >> 8) & 7);
            ch4_.env.dir      = (uint8_t)((v >> 11) & 1);
            ch4_.env.init     = (uint8_t)((v >> 12) & 0xF);
            break;
        }
        case kSnd4CntH: {   // frequency/control (NR43/NR44)
            const uint16_t v = (uint16_t)val;
            ch4_.len.flag = ((v >> 14) & 1) != 0;
            ch4_.divR   = (uint8_t)(v & 7);
            ch4_.width7 = ((v >> 3) & 1) != 0;
            ch4_.shiftS = (uint8_t)((v >> 4) & 0xF);
            ch4_.restart();
            onFlags_ |= 0x8u;
            break;
        }

        default:
            break;   // remaining PSG CNT slots: echoed via chCnt_ above
    }
}

uint32_t Apu::onRead(uint32_t a, uint8_t size) {
    (void)size;
    if (a < kSndBase || a >= kSndEnd) return 0;

    if (a == kFifoA || a == kFifoB) return 0;   // FIFOs are write-only

    // CH3 Wave RAM (0x90-0x9F): reads address the non-playing bank too.
    if (a >= kWaveRam && a < kWaveRam + 16) {
        const uint8_t* bank = ch3_.waveRam_[(ch3_.bank ^ 1) & 1];
        const uint32_t off = a - kWaveRam;
        return (size >= 2) ? ((uint32_t)bank[off] | ((uint32_t)bank[off + 1] << 8))
                           : bank[off];
    }

    switch (a) {
        case kSndCntL: return sndCntL_;
        case kSndCntH: return sndCntH_;
        case kSndCntX: return (uint32_t)((sndCntX_ & 0x80u) | onFlags_);  // ON flags RO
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

// Mixed PSG contribution in the +/-1536 domain (GBATEK "Max Output Levels":
// each PSG channel spans a QUARTER = +/-128 of the six-channel sum).
int32_t Apu::psgSample() const {
    // SOUNDCNT_H bits 0-1: PSG volume (0=25%, 1=50%, 2=100%, 3=prohibited).
    static const int kPsgPct[4] = { 25, 50, 100, 100 };
    const int psgPct = kPsgPct[sndCntH_ & 3];

    // SOUNDCNT_L: master volume R (bits 0-2) / L (bits 4-6), 0-7 (0 = silent);
    // per-channel enable R (bits 8-11) / L (bits 12-15).  Mono dump: a channel
    // counts once if either side is enabled; RIGHT master volume wins when
    // both sides are enabled (documented deviation).
    const int volR = sndCntL_ & 7;
    const int volL = (sndCntL_ >> 4) & 7;

    int32_t total = 0;
    // CH1/CH2: square (0/1) x envelope volume (0-15) -> 0..15.
    auto toneLevel = [](const PsgTone& t) -> int {
        if (!t.started || t.off) return 0;
        const bool high = ((t.phase >> 13) & 7u) < kDutySteps[t.duty & 3];
        return high ? t.env.vol : 0;
    };
    // CH3: wave digit (0-15) x NR32 volume factor.
    int ch3Level = 0;
    if (ch3_.started && !ch3_.off && ch3_.enabled) {
        const int digit = (int)(ch3_.shLo & 0xF);
        int pct = ch3_.forceVol ? 75
                  : (ch3_.volSel == 0 ? 0 : (ch3_.volSel == 1 ? 100
                     : (ch3_.volSel == 2 ? 50 : 25)));
        ch3Level = digit * pct / 100;          // 0..15
    }
    // CH4: noise (0/1) x envelope volume (0-15).
    int ch4Level = (ch4_.started && !ch4_.off)
                 ? (ch4_.noiseOut ? ch4_.env.vol : 0) : 0;

    // level(0..15) -> +/-128 domain, then PSG volume + master volume/pan.
    auto contrib = [&](int level, int enR, int enL) -> int32_t {
        if (!enR && !enL) return 0;
        const int vol = enR ? volR : volL;
        if (!vol) return 0;
        // 128 * level/15 * psgPct/100 * vol/7  (integer chain, monotonic).
        return (int32_t)((128 * level / 15) * psgPct / 100 * vol / 7);
    };

    // Pan bits: CH1 R=8/L=12, CH2 R=9/L=13, CH3 R=10/L=14, CH4 R=11/L=15.
    total += contrib(toneLevel(ch1_), (sndCntL_ >> 8) & 1, (sndCntL_ >> 12) & 1);
    total += contrib(toneLevel(ch2_), (sndCntL_ >> 9) & 1, (sndCntL_ >> 13) & 1);
    total += contrib(ch3Level,        (sndCntL_ >> 10) & 1, (sndCntL_ >> 14) & 1);
    total += contrib(ch4Level,        (sndCntL_ >> 11) & 1, (sndCntL_ >> 15) & 1);
    return total;
}

int16_t Apu::sampleTick() {
    sampleCount_++;
    if (!masterEn_) return 0;   // master off: silence

    clockPsg();   // Step 10b: advance the four PSG channels one output tick

    // Mixer (GBATEK "Max Output Levels"): each FIFO spans the FULL output
    // range (+/-200h = +/-512), each PSG channel a QUARTER (+/-80h = +/-128);
    // the six channels sum to +/-600h (+/-1536), mapped onto the 16-bit WAV
    // domain.  8-bit FIFO samples (-128..+127) are scaled x4 to reach the
    // +/-512 FIFO range, times the SOUNDCNT_H volume bit (0=50% -> x2,
    // 1=100% -> x4).  Mono WAV = sum over the enabled pan sides.
    int32_t total = 0;
    if ((sndCntH_ & 0x0300u) != 0)                       // A enabled R or L
        total += (int32_t)fifoCurA_ * ((sndCntH_ & 0x0004u) ? 4 : 2);
    if ((sndCntH_ & 0x3000u) != 0)                       // B enabled R or L
        total += (int32_t)fifoCurB_ * ((sndCntH_ & 0x0008u) ? 4 : 2);
    total += psgSample();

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
