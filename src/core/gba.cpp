#include "gba.h"
#include "bus.hpp"
#include <cstdio>

namespace gba {

// Cycles per frame: 280,593,600 Hz / 60 fps ≈ 4,676,560
static constexpr uint64_t CYCLES_PER_FRAME = 280593600ull / 60ull;

int gba_run(const Config& cfg, Result& res) {
    Bus bus;
    if (!bus.loadRom(cfg.romPath)) {
        std::fprintf(stderr, "error: cannot load ROM '%s'\n", cfg.romPath.c_str());
        return 1;
    }

    // Step 01 skeleton: no CPU execution yet (Steps 04/05).
    // We simply count frames against the cycle budget so the CLI/test
    // plumbing can be validated. A frame counter, not emulation.
    uint64_t budget = cfg.maxCycles ? cfg.maxCycles : cfg.frames * CYCLES_PER_FRAME;

    // Optional test hook: verify EWRAM wiring through the Bus.
    if (cfg.dumpEwram) {
        bus.write32(0x02000000, 0xDEADBEEFu, 0);
        uint32_t got = bus.read32(0x02000000, 0);
        std::fprintf(stderr, "ewram test: wrote 0xDEADBEEF, read 0x%08X %s\n",
                     got, got == 0xDEADBEEFu ? "OK" : "MISMATCH");
    }

    while (res.cycles < budget) {
        res.cycles += CYCLES_PER_FRAME;   // placeholder tick
        res.frames++;
        if (res.frames >= cfg.frames) break;
    }
    return 0;
}

} // namespace gba
