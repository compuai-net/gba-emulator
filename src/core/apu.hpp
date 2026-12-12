#pragma once
// Step 10: Audio Processing Unit (APU) -- pulled forward from the Step 10
// plan because the commercial validation ROM (SpongeBob) parks in its
// audio/loading state machine waiting on the sound FIFO: without a working
// FIFO/direct-sound path the title screen never renders (verified: 1 unique
// color even after the SWI/Div IRQ-storm fix dfc0662).
//
// Modeled subset (GBATEK "GBA Sound", live-fetched 2026-12-12):
//   * Sound MMIO decode 0x4000060-0x40000AF (Bus routes read+write here).
//   * SOUND1..4 CNT slots stored + echoed (0x60-0x7E); zeroed while the
//     master enable (SOUNDCNT_X bit 7) is off (GBATEK: "all PSG registers
//     at 4000060h..4000081h are reset to zero").
//   * SOUNDCNT_L (0x80) / SOUNDCNT_H (0x82) / SOUNDCNT_X (0x84) /
//     SOUNDBIAS (0x88) stored + echoed.  SOUNDBIAS sat at 0x86 in the first
//     pull-forward -- GBATEK says 0x88 (fixed in Step 10a); the bias itself
//     has no effect on the signed 16-bit WAV output (it centres the
//     hardware's unsigned DAC) and is only echoed.
//   * FIFO A/B (0xA0/0xA4): 32-byte rings of SIGNED 8-BIT samples
//     (-128..+127; GBATEK "signed 8bit data", capacity "8 x 32bit").  A
//     write pushes its bytes low-to-high ("Data 0 ... least significant byte
//     ... replayed first"): 8-bit write = 1 sample, 16-bit = 2, 32-bit = 4.
//     Verified against the commercial ROM: SpongeBob's software mixer
//     streams packed 8-bit samples (0xfcfcfcfc = 4x -4) via 32-bit sound
//     DMA words.
//   * Timer-driven replay (GBATEK "DMA-Sound Playback Procedure"): each
//     overflow of the FIFO's selected sound timer (SOUNDCNT_H bit 10 for A,
//     bit 14 for B; 0=TM0, 1=TM1) moves ONE 8-bit sample from the FIFO into
//     the sound circuit -- independent of the Timer IRQ-enable bit.  The Bus
//     notifies the APU on every TM0/TM1 overflow (Bus::soundTimerOverflow).
//     The popped sample is latched (zero-order hold) and mixed at the
//     48 kHz output tick.
//   * DMA refill request: fifoLow() is true while an ENABLED FIFO (SOUNDCNT_H
//     DMA-enable bits; Step 09 gating) holds <= 16 bytes (the GBATEK
//     half-empty point); the run loop then fires triggerSpecial().
//   * Master-enable gating: SOUNDCNT_X bit 7 off => silence, FIFOs + replay
//     latches + PSG channel state reset, PSG registers zeroed.
//
// Step 10b -- PSG channel synthesis (GBATEK "GBA Sound Channel 1-4"):
//   * CH1 (0x60-0x64): tone (freq = 131072/(2048-n) Hz), 4-step duty,
//     volume envelope (step time n/64 s, direction, initial volume 1-15),
//     length counter (GBATEK: units of (64-n)/256 s, active when the NR14
//     length flag is set) and frequency sweep (X(t) = X(t-1) +/- X(t-1)/2^n,
//     period = time x 7.8 ms, time 0 disables).
//   * CH2 (0x68/0x6C): tone channel without sweep (identical duty/envelope/
//     length layout to CH1's CNT_H).
//   * CH3 (0x70-0x74 + Wave RAM 0x90-0x9F): 4-bit wave playback from the
//     16-byte-per-bank Wave RAM, modelled as GBATEK's 128-bit shift register
//     (output = least significant nibble; sample order = MSB of byte 0, LSB
//     of byte 0, ...).  NR30 selects the playing bank (bit 6), 1- vs 2-bank
//     dimension (bit 5) and the on/off (bit 7); MMIO reads/writes address the
//     OTHER bank.  Sample rate = 2097152/(2048-n) digits/s.  Volume
//     (NR32 bits 13-14: 0=mute/1=100%/2=50%/3=25%, bit 15 = force 75%).
//   * CH4 (0x78/0x7C): noise via the GBATEK polynomial counter -- 15-bit
//     (X >>= 1; if carry: Out=HIGH, X ^= 0x6000) or 7-bit (X ^= 0x60),
//     initial X = 0x4000/0x40; frequency = 524288/r/2^(s+1) Hz (r=0 => 0.5).
//     Envelope + length like CH1/CH2.
//   * SOUNDCNT_X bits 0-3 are the read-only per-channel ON flags (set when a
//     channel's Frequency/Control register is written -- our lenient "write
//     starts the channel" model, see deviations -- and cleared when the
//     length expires; NOT cleared by the envelope).
//   * Mixer (GBATEK "Max Output Levels"): each FIFO spans the FULL output
//     range (+/-200h = +/-512), each PSG channel a QUARTER (+/-80h = +/-128);
//     six channels sum to +/-600h (+/-1536) mapped onto the 16-bit WAV
//     domain.  FIFO samples scale x4 (100%) / x2 (50%) via SOUNDCNT_H bits
//     2/3.  PSG channels scale by SOUNDCNT_H bits 0-1 (0=25%, 1=50%,
//     2=100%, 3=prohibited->100%) and SOUNDCNT_L master volume (bits 0-2 R /
//     4-6 L, 0-7; 0 = silent) + per-channel pan/enable (bits 8-11 R,
//     12-15 L).  Mono WAV: a channel counts once if either side is enabled;
//     the master volume of the RIGHT side wins when both are enabled.
//   * Synthesis runs at the 48 kHz output tick: per-channel fixed-point
//     accumulators advance tone phase / wave digits / LFSR steps / length /
//     envelope / sweep per tick (zero-order hold between ticks).
//
// Documented deviations:
//   * A write to a channel's Frequency/Control register STARTS the channel
//     (hardware strictly requires the NRx4 bit-15 "Initial" trigger); bit 15
//     performs the same full restart.  This keeps homebrew test ROMs simple.
//   * Master volume 0 = silent; n>0 scales n/7 (GBATEK gives no percentages).
//   * SOUNDCNT_H bit 0-1 value 3 ("prohibited") is treated as 100%.
//   * 2-bank CH3 playback alternates selected -> other bank every 32 digits
//     (GBATEK: "output will start by replaying the currently selected bank").
//   * Wave-RAM bank that MMIO addresses = playing bank XOR 1 (GBATEK:
//     "reading/writing ... will address the other (not selected) bank").
//   * Tone frequencies above ~8 kHz alias at the 48 kHz output tick
//     (zero-order hold); hardware resamples at 32.768 kHz (SOUNDBIAS).
//   * sampleTick() is driven by the run loop at ~cycles/350 (~48 kHz).
//   * A FIFO-empty timer overflow latches silence (0); hardware behaviour for
//     underrun is not documented in GBATEK.
//   * SOUNDCNT_L (0x80) is NOT zeroed on master-off: GBATEK's reset range
//     "0x60..0x81" is ambiguous about it and games re-initialise it at boot.
#include <cstdint>
#include <array>

namespace gba {
    class Writer;
    class Reader;

class Bus;

// 32-byte sound FIFO (GBATEK: "the capacity of the FIFO is 8 x 32bit
// (32 bytes)"); samples are signed 8-bit.
struct SoundFifo {
    std::array<uint8_t, 32> data{};
    uint32_t head = 0, tail = 0, count = 0;

    void pushByte(uint8_t b) {
        if (count >= 32) return;          // full: drop (game paces via DMA trigger)
        data[head] = b;
        head = (head + 1) & 31u;
        count++;
    }
    uint8_t popByte() {
        if (count == 0) return 0;
        uint8_t b = data[tail];
        tail = (tail + 1) & 31u;
        count--;
        return b;
    }
    uint32_t level() const { return count; }   // bytes
    void reset() { head = tail = count = 0; }
};

class Apu {
public:
    static constexpr uint32_t kMasterClock = 16777216u;  // 16.78 MHz
    static constexpr uint32_t kSampleRate  = 48000u;     // matches AudioRing

    explicit Apu(Bus* bus = nullptr) : bus_(bus) {}

    // MMIO.  Bus routes 0x4000060-0x40000AF here (takes precedence over the
    // generic registry), including the CH3 Wave RAM window 0x90-0x9F.
    void onWrite(uint32_t addr, uint32_t val, uint8_t size);
    uint32_t onRead(uint32_t addr, uint8_t size);

    // Timer-driven FIFO replay: called by the Bus on every TM0/TM1 overflow
    // (which = 0/1).  Pops one signed-8-bit sample from each FIFO whose
    // SOUNDCNT_H timer-select + DMA-enable match, latching it for the mixer.
    void onTimerOverflow(int which);

    // Advance one output tick (~350 master cycles = 48 kHz): clock the PSG
    // channels (tone phase / wave digits / noise LFSR / length / envelope /
    // sweep) and mix latched FIFO samples + PSG channels -> mono s16.
    // 0 when the master is off.
    int16_t sampleTick();

    // FIFO levels in bytes (0=A, 1=B) + the latched (currently replayed)
    // sample (0=A, 1=B).
    uint32_t fifoLevel(int which) const;
    int16_t fifoCur(int which) const { return which == 0 ? fifoCurA_ : fifoCurB_; }
    // "needs refill" hint for the DMA trigger: an enabled FIFO holding
    // <= kFifoRefillBytes (GBATEK half-empty: 4 x 32bit = 16 bytes).  Only
    // FIFOs whose SOUNDCNT_H DMA-enable bit is set are considered
    // (A: bits 8/9, B: bits 12/13) -- Step 09 fix, see apu.cpp.
    bool fifoLow() const;

    bool masterEnabled() const { return masterEn_; }
    uint64_t sampleCount() const { return sampleCount_; }
    // Step 12: savestates (FIFOs + latches + PSG channels).
    void saveState(Writer& w) const;
    bool loadState(Reader& rd);

    // Test hooks (Step 10b): current tone frequency index of CH1/CH2 (after
    // sweep) and the CH3 wave digit currently at the shift-register output.
    uint16_t psgToneFreq(int which) const { return which == 0 ? ch1_.freq : ch2_.freq; }
    int psgCh3Digit() const { return (int)(ch3_.shLo & 0xF); }

private:
    Bus* bus_;

    uint16_t sndCntL_ = 0;   // 0x4000080  PSG master volume/stereo enable
    uint16_t sndCntH_ = 0;   // 0x4000082  FIFO volumes + DMA enable/timer/reset
                            //            + PSG volume (bits 0-1)
    uint16_t sndCntX_ = 0;   // 0x4000084  bit 7 = master enable; bits 0-3 =
                            //            read-only ON flags (OR-ed on read)
    uint16_t sndBias_ = 0;   // 0x4000088  sound bias (echoed only; see header)
    bool     masterEn_ = false;
    uint8_t  onFlags_ = 0;   // SOUNDCNT_X bits 0-3 (PSG channel ON flags)
    uint16_t chCnt_[16] = {};          // ch1-4 PSG CNT slots (0x4000060-0x400007E)

    SoundFifo fifoA_, fifoB_;
    int16_t fifoCurA_ = 0, fifoCurB_ = 0;   // latched replay samples (s8 -> s16)
    uint64_t sampleCount_ = 0;

    // GBATEK: refill request once an enabled FIFO holds <= 4 x 32bit = 16 bytes.
    static constexpr uint32_t kFifoRefillBytes = 16;

    // --- Step 10b: PSG channel state -------------------------------------
    // Volume envelope shared by CH1/CH2/CH4 (GBATEK NRx2: step time n/64 s,
    // direction 0=decrease/1=increase, initial volume 1-15).
    struct PsgEnv {
        uint8_t period = 0;    // 0 = no envelope
        uint8_t dir = 0;       // 0 = decrease, 1 = increase
        uint8_t init = 0;      // initial volume (0 = no sound)
        uint8_t vol = 0;       // current volume 0-15
        uint32_t acc = 0;      // 16.16 step accumulator
    };
    // Length counter shared by all four channels (GBATEK: CH1/2/4 units of
    // (64-n)/256 s, CH3 of (256-n)/256 s; the counter runs at 256 Hz and the
    // channel stops when the NRx4 length flag is set and it expires).
    struct PsgLen {
        uint8_t value = 0;
        bool flag = false;     // NRx4 bit 14
        uint32_t acc = 0;      // 16.16; +349 per 48 kHz tick (= 256 Hz)
    };

    struct PsgTone {           // CH1 (+ sweep) and CH2
        uint16_t freq = 0;     // current tone index 0-2047 (after sweep)
        uint8_t duty = 2;      // 0=12.5% 1=25% 2=50% 3=75%
        PsgEnv env;
        PsgLen len;
        bool started = false;  // Frequency/Control register written
        bool off = false;      // length expired
        uint32_t phase = 0;    // 16.16 phase accumulator (mod 65536)
        uint32_t toneInc = 0;  // per-tick phase increment (recomputed on freq change)
        // CH1 sweep (NR10): X(t) = X(t-1) +/- X(t-1)/2^n, period time x 7.8 ms.
        uint8_t sweepShift = 0, sweepTime = 0, sweepDir = 0;
        uint32_t sweepAcc = 0;
        void restart();        // reset runtime state from the stored registers
        void setFreq(uint16_t f);   // recompute toneInc
    };
    PsgTone ch1_, ch2_;

    struct PsgCh3 {
        bool enabled = false;  // NR30 bit 7 (0 = stop)
        uint8_t bank = 0;      // NR30 bit 6: playing bank select
        bool twoBanks = false; // NR30 bit 5: 0 = one bank/32 digits, 1 = two/64
        uint8_t length = 0;    // NR31 bits 0-7 (0-255)
        bool lengthFlag = false; // NR34 bit 14
        uint8_t volSel = 0;    // NR32 bits 13-14: 0=mute 1=100% 2=50% 3=25%
        bool forceVol = false; // NR32 bit 15: force 75%
        uint16_t rate = 0;     // NR33 bits 0-10: sample-rate index
        bool started = false, off = false;
        PsgLen len;
        uint32_t lengthAcc = 0;
        uint32_t digitAcc = 0;      // 16.16 digit accumulator
        uint32_t digitInc = 0;      // per-tick digit increment
        uint64_t shLo = 0, shHi = 0; // active 128-bit shift register (GBATEK)
        uint8_t curBank = 0;        // bank currently being shifted
        uint32_t digitsPlayed = 0;  // digits shifted from curBank (0-32)
        uint8_t waveRam_[2][16] = {}; // 2 banks x 16 bytes = 32 x 4-bit digits
        void restart();
        void loadBank(uint8_t b);     // pack waveRam_[b] into the shift register
        void shiftDigit();            // output = low nibble; shift right by 4
    };
    PsgCh3 ch3_;

    struct PsgCh4 {
        uint8_t divR = 0;      // NR43 bits 0-2 (r; 0 => 0.5)
        bool width7 = false;   // NR43 bit 3: 0 = 15-bit, 1 = 7-bit counter
        uint8_t shiftS = 0;    // NR43 bits 4-7
        PsgEnv env;
        PsgLen len;
        bool started = false, off = false;
        uint32_t lengthAcc = 0;
        uint32_t noiseAcc = 0;     // 16.16 LFSR-step accumulator
        uint32_t noiseInc = 0;     // per-tick LFSR steps
        uint16_t lfsr = 0x4000;    // polynomial counter (initial 0x4000/0x40)
        uint8_t noiseOut = 0;      // current output level (0/1)
        void restart();
        void setNoiseInc();
        void lfsrStep();
    };
    PsgCh4 ch4_;

    // Length counter rate: 256 Hz -> (256<<16)/48000 = 349 per tick.
    static constexpr uint32_t kLenInc = (256u << 16) / kSampleRate;
    // Envelope step-time increments (rate = 64/period Hz), precomputed.
    static constexpr uint32_t kEnvInc[8] = { 0, 87, 43, 29, 21, 17, 14, 12 };
    // Sweep period increments (period = time x 7.8 ms), precomputed.
    static constexpr uint32_t kSweepInc[8] = { 0, 175, 87, 58, 43, 35, 29, 25 };
    // Duty high-window sizes in 8-step phase (GBATEK Wave Duty table).
    static constexpr uint8_t kDutySteps[4] = { 1, 2, 4, 6 };

    void writeFifo(SoundFifo& f, uint32_t val, uint8_t size);
    void setSndCntX(uint16_t v);
    void resetPsg();             // master-off: zero all channel runtime state
    void clockPsg();             // advance all channels one output tick
    int32_t psgSample() const;   // mixed PSG contribution in the +/-1536 domain
};

} // namespace gba
