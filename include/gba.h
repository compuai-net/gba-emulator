#pragma once
// Public API of the GBA core (CLI/GUI use only this).
#include <cstdint>
#include <cstddef>
#include <string>
#include <vector>

namespace gba {

struct Config {
    std::string romPath;
    uint32_t frames = 60;          // frames to run
    uint32_t maxCycles = 0;        // 0 = frames * cyclesPerFrame
    std::string tracePath;         // empty = no tracing   (Step 02)
    std::string pngPath;           // empty = no PNG output (Step 02)
    std::string wavPath;           // empty = no WAV output (Step 02)
    bool dumpEwram = false;        // scripted EWRAM self-test via the Bus
};

struct Result {
    uint64_t cycles = 0;
    uint64_t frames = 0;
    uint32_t fbDirty = 0;                  // framebuffer word-diff counter
    std::vector<uint32_t> fb;              // 240*160 BGR555 framebuffer (Step 02 placeholder until PPU, Step 06)
    std::vector<int16_t> audio;            // drained audio ring (silence until APU, Step 10)
};

int gba_run(const Config& cfg, Result& res);   // returns 0 on success

} // namespace gba
