#include "gba.h"
#include "bus.hpp"
#include "ppu.hpp"
#include "cpu.hpp"
#include "cart.hpp"
#include "trace.hpp"
#include "audio.hpp"
#include "apu.hpp"    // Step 10: APU (sound FIFO + direct-sound playback)
#include <cstdio>
#include <string>

namespace gba {

// Step 06: a GBA frame is 228 lines * 1232 cycles = 280,896 CPU cycles
// (~59.73 Hz at the 16.78 MHz master clock) -- GBATEK "LCD Dimensions".
static constexpr int FB_W = 240, FB_H = 160;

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

    // --- cartridge header (Step 06: title / size / checksum) --------------
    Cartridge cart;
    cart.parse(bus.romPtr(), bus.romSize());
    if (cart.valid) {
        std::fprintf(stderr, "cart: title=\"%s\" code=\"%s\" size=%zu save=%s "
                     "checksum=%s fixed=0x%02X(%s)\n",
                     cart.title, cart.gameCode, cart.romSize, cart.saveType.c_str(),
                     cart.checksumOk ? "OK" : "BAD", cart.fixed,
                     cart.fixedOk ? "OK" : "BAD");
    } else {
        std::fprintf(stderr, "cart: header too small (%zu bytes)\n", cart.romSize);
    }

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

    // --- audio ring: driven by the APU (Step 10) --------------------------
    AudioRing ring;

    // --- Step 06: real boot + CPU/PPU execution ---------------------------
    // Post-BIOS init state (plan: "mGBA-style init"): registers cleared, SVC
    // mode with IRQ/FIQ masked, stack in IWRAM, IME off, DISPCNT 0 (display
    // off), palette/VRAM/OAM zeroed (Bus defaults). The CPU starts at the
    // cartridge entry-point field 0x08000000 -- commercial and homebrew carts
    // place their boot branch there (the BIOS hands control to the cart the
    // same way; the logo at 0x04..0x9F rules out 0x08000008 as an entry).
    Ppu ppu(&bus);
    bus.attachPpu(&ppu);
    Apu apu(&bus);                       // Step 10: sound MMIO + FIFO/direct-sound
    bus.attachApu(&apu);
    Cpu cpu;
    cpu.bus = &bus;
    cpu.reset(0x08000000u);              // regs 0, SVC, IRQ/FIQ masked, sp=IWRAM
    // GBATEK: a real BIOS leaves SP_svc = 0x03007FE0; Cpu::reset() keeps
    // 0x03007F00 for the Step 04/05 test contract, so boot sets it here.
    cpu.r[13] = 0x03007FE0u;
    cpu.r[15] = 0x08000000u;             // boot at the cart entry branch (+0)
    cpu.ime = false;                     // IME also gated by MMIO 0x04000208
    // The real BIOS hands the cartridge control with IRQs unmasked
    // (CPSR.I=0): commercial carts never clear CPSR.I themselves and rely on
    // VBlank IRQs being deliverable from the first frame. Verified against
    // SpongeBob -- with CPSR.I left masked its boot loop stalls for ever
    // waiting for its first VBlank handler. BIOS-less hand-off must match.
    cpu.cpsr &= ~0x80u;                  // unmask IRQs at the BIOS-less hand-off

    uint64_t budget = cfg.maxCycles
                    ? cfg.maxCycles
                    : (uint64_t)cfg.frames * Ppu::kFrameCycles;
    while (cpu.cycles < budget) {
        uint32_t c = cpu.step();
        if (c == 0) break;               // defensive: never spin forever
        ppu.step(c);
        bus.stepTimers(c);               // Step 06: timers run on the master clock
        // Audio: silence until the APU (Step 10); keep the ring drained so
        // the WAV output stays deterministic.
        // ~802 silent samples per frame (48 kHz / ~59.73 Hz).
        // Target ~cycles/350 samples (~802/frame at 48 kHz / ~59.73 Hz),
        // CAPPED at the ring capacity (2 s = 96000): pending() is min(total,capacity),
        // so an uncapped larger target is unreachable and this loop spun forever --
        // it stalled every ROM at frame 120 (cpu.cycles/350 crosses 96000 there).
        const uint64_t audioTarget = cpu.cycles / 350ull;
        const uint64_t audioCap = ring.capacity();
        while (ring.pending() < (audioTarget < audioCap ? audioTarget : audioCap))
            ring.push(apu.sampleTick());   // Step 10: APU drives the ring (0 when master-off)
        // Step 10: sound-FIFO refill -- run queued special-timing (sound) DMA
        // channels when the APU FIFO drops below the refill threshold.
        if (apu.fifoLow()) bus.dma().triggerSpecial();
    }
    res.cycles = cpu.cycles;
    res.frames = res.cycles / (uint64_t)Ppu::kFrameCycles;

    // Framebuffer: the PPU's 240x160 RGB555 words (Step 06).
    res.fb.assign(ppu.fb(), ppu.fb() + FB_W * FB_H);

    ring.drain(res.audio);
    trace.close();
    return 0;
}

} // namespace gba
