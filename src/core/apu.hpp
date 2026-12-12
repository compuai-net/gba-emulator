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
//     at 4000060h..4000081h are reset to zero").  PSG channel synthesis
//     (square/wave/noise + envelopes) lands in the Step 10b increment.
//   * SOUNDCNT_L (0x80) / SOUNDCNT_H (0x82) / SOUNDCNT_X (0x84) /
//     SOUNDBIAS (0x88) stored + echoed.  SOUNDBIAS sat at 0x86 in the first
//     pull-forward -- GBATEK says 0x88 (fixed here); the bias itself has no
//     effect on the signed 16-bit WAV output (it centres the hardware's
//     unsigned DAC) and is only echoed.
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
//     DMA-enable bits; Step 09 gating) holds <= 16 bytes ("4 x 32bits", the
//     GBATEK half-empty point); the run loop then fires triggerSpecial().
//   * Master-enable gating: SOUNDCNT_X bit 7 off => silence, FIFOs + replay
//     latches reset, PSG registers zeroed.
//   * Mixer (Step 10a = FIFO only): GBATEK "Max Output Levels" -- each FIFO
//     spans the FULL output range (+/-200h = +/-512), each PSG channel a
//     QUARTER (+/-80h = +/-128); six channels sum to +/-600h (+/-1536) which
//     is mapped onto the 16-bit WAV domain.  FIFO samples are scaled x4 to
//     reach +/-512, times the SOUNDCNT_H FIFO volume bit (0=50%, 1=100%).
//     Mono WAV = sum over the enabled pan sides (A:8/9, B:12/13).
//
// Documented deviations / follow-ups:
//   * PSG channel 1-4 synthesis (tone/sweep/duty/envelope, wave, noise LFSR)
//     and the SOUNDCNT_L/H PSG volume+enable application land in Step 10b.
//   * sampleTick() is driven by the run loop at ~cycles/350 (~48 kHz).
//   * A FIFO-empty timer overflow latches silence (0); hardware behaviour for
//     underrun is not documented in GBATEK.
//   * SOUNDCNT_L (0x80) is NOT zeroed on master-off: GBATEK's reset range
//     "0x60..0x81" is ambiguous about it and games re-initialise it at boot.
#include <cstdint>
#include <array>

namespace gba {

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
    // generic registry).
    void onWrite(uint32_t addr, uint32_t val, uint8_t size);
    uint32_t onRead(uint32_t addr, uint8_t size);

    // Timer-driven FIFO replay: called by the Bus on every TM0/TM1 overflow
    // (which = 0/1).  Pops one signed-8-bit sample from each FIFO whose
    // SOUNDCNT_H timer-select + DMA-enable match, latching it for the mixer.
    void onTimerOverflow(int which);

    // Advance one output tick (~350 master cycles = 48 kHz): mix the latched
    // FIFO samples (PSG channels land in Step 10b) -> mono s16.  0 when the
    // master is off.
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

private:
    Bus* bus_;

    uint16_t sndCntL_ = 0;   // 0x4000080  PSG master volume/stereo enable
    uint16_t sndCntH_ = 0;   // 0x4000082  FIFO volumes + DMA enable/timer/reset
    uint16_t sndCntX_ = 0;   // 0x4000084  bit 7 = PSG/FIFO master enable
    uint16_t sndBias_ = 0;   // 0x4000088  sound bias (echoed only; see header)
    bool     masterEn_ = false;
    uint16_t chCnt_[16] = {};          // ch1-4 PSG CNT slots (0x4000060-0x400007E)

    SoundFifo fifoA_, fifoB_;
    int16_t fifoCurA_ = 0, fifoCurB_ = 0;   // latched replay samples (s8 -> s16)
    uint64_t sampleCount_ = 0;

    // GBATEK: refill request once an enabled FIFO holds <= 4 x 32bit = 16 bytes.
    static constexpr uint32_t kFifoRefillBytes = 16;

    void writeFifo(SoundFifo& f, uint32_t val, uint8_t size);
    void setSndCntX(uint16_t v);
};

} // namespace gba
