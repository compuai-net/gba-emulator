#pragma once
// Step 02: audio ring buffer (48 kHz mono s16).
// No producer yet — the APU arrives in Step 10. Until then gba_run()
// pushes silent samples through the ring each frame, which exercises the
// push/drain plumbing so the CLI WAV output is testable now.
#include <cstdint>
#include <vector>

namespace gba {

class AudioRing {
public:
    static constexpr uint32_t kSampleRate = 48000;

    explicit AudioRing(uint32_t capacitySamples = kSampleRate * 2)
        : buf_(capacitySamples, 0) {}

    void push(int16_t s) {
        buf_[w_] = s;
        w_ = (w_ + 1) % (uint32_t)buf_.size();
        total_++;
    }

    uint32_t capacity() const { return (uint32_t)buf_.size(); }

    uint64_t pending() const {
        uint64_t c = capacity();
        return total_ < c ? total_ : c;
    }

    // Step 14: CONSUMING streaming read for front-ends (the GUI audio
    // callback). Advances the read cursor; data older than the capacity is
    // dropped, like hardware. drain() above stays the non-consuming whole-
    // buffer read the CLI WAV output uses (goldens depend on it).
    uint32_t readSome(int16_t* out, uint32_t max) {
        const uint32_t c = (uint32_t)buf_.size();
        uint64_t avail = total_ > r_ ? total_ - r_ : 0;
        if (avail > c) { r_ = total_ - c; avail = c; }   // overrun: drop oldest
        const uint32_t n = (uint32_t)(avail < (uint64_t)max ? avail : (uint64_t)max);
        for (uint32_t i = 0; i < n; i++) out[i] = buf_[(r_ + i) % c];
        r_ += n;
        return n;
    }

    // Drain everything currently buffered, oldest first.
    void drain(std::vector<int16_t>& out) const {
        out.clear();
        uint64_t n = pending();
        uint64_t c = capacity();
        // Oldest buffered sample sits at w_ when the ring is full, else at 0.
        uint32_t start = (total_ >= c) ? w_ : 0;
        out.reserve((size_t)n);
        for (uint64_t i = 0; i < n; i++)
            out.push_back(buf_[(start + i) % c]);
    }

private:
    std::vector<int16_t> buf_;
    uint32_t r_ = 0, w_ = 0;
    uint64_t total_ = 0;
};

} // namespace gba
