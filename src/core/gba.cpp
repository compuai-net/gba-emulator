#include "gba.h"
#include "bus.hpp"
#include "trace.hpp"
#include "audio.hpp"
#include <cstdio>
#include <string>

namespace gba {

// Cycles per frame: 280,593,600 Hz / 60 fps ≈ 4,676,560
static constexpr uint64_t CYCLES_PER_FRAME = 280593600ull / 60ull;
static constexpr int FB_W = 240, FB_H = 160;
// Samples pushed per frame through the audio ring (48000 / 60).
static constexpr uint32_t SAMPLES_PER_FRAME = AudioRing::kSampleRate / 60;

static std::string baseName(const std::string& p) {
    size_t slash = p.find_last_of('/');
    return slash == std::string::npos ? p : p.substr(slash + 1);
}

int gba_run(const Config& cfg, Result& res) {
    Bus bus;
    if (!bus.loadRom(cfg.romPath)) {
        std::fprintf(stderr, "error: cannot load ROM '%s'\n", cfg.romPath.c_str());
        return 1;
    }

    // --- trace sink (Step 02) -------------------------------------------
    TraceSink trace;
    bool haveTrace = false;
    if (!cfg.tracePath.empty()) {
        TraceInfo info;
        info.romName = baseName(cfg.romPath);
        info.frames = cfg.frames;
        haveTrace = trace.open(cfg.tracePath, info);
        if (!haveTrace)
            std::fprintf(stderr, "warning: cannot open trace file '%s'\n", cfg.tracePath.c_str());
    }
    if (haveTrace) {
        bus.setMemTrace([&trace](uint32_t a, uint32_t v, int s, uint32_t pc, bool w) {
            const bool mmio = (a >= 0x04000000u && a < 0x04000400u);
            trace.mem(mmio ? "MMIO" : "MEM", w, a, s, v, pc);
        });
    }

    // Step 01 skeleton: no CPU execution yet (Steps 04/05). We count frames
    // against the cycle budget so CLI/test plumbing can be validated.
    uint64_t budget = cfg.maxCycles ? cfg.maxCycles : cfg.frames * CYCLES_PER_FRAME;

    // --- scripted Bus self-test (validates trace + memory plumbing) ------
    if (cfg.dumpEwram) {
        bus.write32(0x02000000, 0xDEADBEEFu, 0);
        uint32_t got = bus.read32(0x02000000, 0);
        bus.write32(0x02000004, 0x12345678u, 0);
        uint32_t got2 = bus.read32(0x02000004, 0);
        std::fprintf(stderr, "ewram test: 0xDEADBEEF %s, 0x12345678 %s\n",
                     got == 0xDEADBEEFu ? "OK" : "MISMATCH",
                     got2 == 0x12345678u ? "OK" : "MISMATCH");
        if (got != 0xDEADBEEFu || got2 != 0x12345678u) return 2;
    }

    // --- audio ring: silence until the APU (Step 10) ----------------------
    AudioRing ring;

    // --- frame loop -------------------------------------------------------
    res.fb.assign(FB_W * FB_H, 0xFF000000u);
    while (res.cycles < budget) {
        res.cycles += CYCLES_PER_FRAME;   // placeholder tick
        res.frames++;
        for (uint32_t i = 0; i < SAMPLES_PER_FRAME; i++) ring.push(0);
        if (res.frames >= cfg.frames) break;
    }

    // Framebuffer: deterministic placeholder gradient (r = x, g = y) in
    // BGR555 until the PPU exists (Step 06). NOT real video output.
    for (int y = 0; y < FB_H; y++) {
        for (int x = 0; x < FB_W; x++) {
            uint32_t r5 = (uint32_t)x * 31u / (uint32_t)(FB_W - 1);
            uint32_t g5 = (uint32_t)y * 31u / (uint32_t)(FB_H - 1);
            res.fb[(size_t)y * FB_W + x] = (r5 << 10) | (g5 << 5) | 31u;
        }
    }

    ring.drain(res.audio);
    trace.close();
    return 0;
}

} // namespace gba
