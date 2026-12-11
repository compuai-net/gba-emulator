#pragma once
// Public API of the GBA core (CLI/GUI use only this).
#include <cstdint>
#include <cstddef>
#include <string>

namespace gba {

struct Config {
    std::string romPath;
    uint32_t frames = 60;          // frames to run
    uint32_t maxCycles = 0;        // 0 = frames * cyclesPerFrame
    std::string tracePath;         // empty = no tracing
    std::string pngPath;           // empty = no PNG output
    bool dumpEwram = false;        // print EWRAM[0x200] after run (test hook)
};

struct Result {
    uint64_t cycles = 0;
    uint64_t frames = 0;
    uint32_t fbDirty = 0;          // framebuffer word-diff counter (test hook)
};

int gba_run(const Config& cfg, Result& res);   // returns 0 on success

} // namespace gba
