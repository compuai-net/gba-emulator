#pragma once
// Step 10: Audio Processing Unit (APU) -- pulled forward from the Step 10
// plan because the commercial validation ROM (SpongeBob) parks in its
// audio/loading state machine waiting on the sound FIFO: without a working
// FIFO/direct-sound path the title screen never renders (verified: 1 unique
// color even after the SWI/Div IRQ-storm fix dfc0662).
//
// Scope of this increment (honest, verified subset):
//   * Sound MMIO decode for 0x4000600-0x400063F (Bus routes here).
//   * Control registers stored + readable: SOUND1..4 CNT (ch1-4), SOUNDCNT_L
//     (master volume/stereo), SOUNDCNT_H (DMA A/B enable), SOUNDCNT_X
//     (master enable, bit 7), SOUNDBIAS.
//   * FIFO A/B: 16-deep s16 ring buffers with push / level / reset, fed by
//     DMA writes to 0x4000630/0x4000634 (Bus routes those to the APU, so the
//     DMA engine's bus_->write16/32 pushes samples automatically).
//   * Direct-sound playback: each sample tick consumes one FIFO A + one FIFO
//     B sample (when master-enabled) and emits their sum -> the run loop's
//     ring.  This is what makes the game's "wait for playback" loop progress.
//   * Master-enable gating: SOUNDCNT_X bit 7 off => silence + FIFO reset.
//
// Documented deviations / follow-ups (GBATEK + plan note: "the formulas are
// the thing that breaks -- verify against hardware captures early"):
//   * Channel 1-4 synthesis (tone/sweep/duty/envelope, wave, noise LFSR) and
//     master-volume/stereo/bias application are NOT implemented yet; the CNT
//     registers are stored + echoed but contribute silence.  The FIFO path
//     (which gates SpongeBob) is independent of channel synthesis.
//   * sampleTick() is driven by the run loop at ~cycles/350 (~48 kHz) to stay
//     bit-compatible with the pre-APU silence fill (silent ROMs keep their
//     golden WAVs byte-for-byte).
//   * FIFO write lane packing for 32-bit writes (two s16, low then high) is an
//     approximation; sound DMA normally uses 16-bit units.
#include <cstdint>
#include <array>

namespace gba {

class Bus;

// 16-deep s16 sound FIFO (GBATEK: FIFO A/B are 16-sample deep).
struct SoundFifo {
    std::array<int16_t, 16> data{};
    uint32_t head = 0, tail = 0, count = 0;

    void push(int16_t s) {
        if (count >= 16) return;          // full: drop (game paces via DMA trigger)
        data[head] = s;
        head = (head + 1) & 15u;
        count++;
    }
    int16_t pop() {
        if (count == 0) return 0;
        int16_t s = data[tail];
        tail = (tail + 1) & 15u;
        count--;
        return s;
    }
    uint32_t level() const { return count; }
    void reset() { head = tail = count = 0; }
};

class Apu {
public:
    static constexpr uint32_t kMasterClock = 16777216u;  // 16.78 MHz
    static constexpr uint32_t kSampleRate  = 48000u;     // matches AudioRing

    explicit Apu(Bus* bus = nullptr) : bus_(bus) {}

    // MMIO.  Bus routes 0x4000600-0x400063F here (takes precedence over the
    // generic registry, whose sound entries sit at wrong addresses).
    void onWrite(uint32_t addr, uint32_t val, uint8_t size);
    uint32_t onRead(uint32_t addr, uint8_t size);

    // Advance one sample tick (~350 master cycles): consume the FIFOs and
    // return the mixed mono s16 sample.  Returns 0 when master-disabled.
    int16_t sampleTick();

    // FIFO levels (0=A, 1=B) + the "needs refill" hint for the DMA trigger.
    // fifoLow() only considers FIFOs whose SOUNDCNT_H DMA-enable bit is set
    // (A: bits 8/9, B: bits 12/13) -- Step 09 fix, see apu.cpp.
    uint32_t fifoLevel(int which) const;
    bool fifoLow() const;

    bool masterEnabled() const { return masterEn_; }
    uint64_t sampleCount() const { return sampleCount_; }

private:
    Bus* bus_;

    uint16_t sndCntL_ = 0;   // 0x4000620  master volume + stereo pan
    uint16_t sndCntH_ = 0;   // 0x4000622  DMA A/B enable + timer DMA enables
    uint16_t sndCntX_ = 0;   // 0x4000624  bit 7 = master enable
    uint16_t sndBias_ = 0;   // 0x4000628  sound bias (DAC DC offset)
    bool     masterEn_ = false;
    uint16_t chCnt_[16] = {};          // ch1-4 CNT slots (0x4000600-0x400061E)

    SoundFifo fifoA_, fifoB_;
    uint64_t sampleCount_ = 0;

    static constexpr uint32_t kFifoRefill = 8;  // DMA refills below this level

    void writeFifo(SoundFifo& f, uint32_t val, uint8_t size);
    void setSndCntX(uint16_t v);
};

} // namespace gba
