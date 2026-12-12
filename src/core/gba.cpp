#include "gba.h"
#include "machine.hpp"
#include "cart.hpp"
#include "trace.hpp"
#include "savestate.hpp"
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <string>

namespace gba {

static std::string baseName(const std::string& p) {
    size_t slash = p.find_last_of('/');
    return slash == std::string::npos ? p : p.substr(slash + 1);
}

// Diagnostic: optional full instruction trace, gated by the environment
// variable GBA_TRACE_INSTR=<path>. Off by default, so the golden test traces
// (which use --trace) are byte-identical. Each line: PC, CPSR, r0..r15.
static TraceSink* s_instrSink = nullptr;
static void instrTraceCb(uint32_t pc, uint32_t raw, const uint32_t* r, uint32_t cpsr) {
    (void)raw;
    if (s_instrSink) s_instrSink->instr(pc, false, cpsr, r);
}

int gba_run(const Config& cfg, Result& res) {
    // Step 14: the machine (Bus/PPU/APU/CPU/ring) plus the BIOS-less boot and
    // the cycle loop now live in Machine -- byte-for-byte the code the golden
    // tests were recorded against (see machine.cpp).
    Machine m;
    SavOpts sav;
    sav.path = cfg.savPath;
    sav.forceType = cfg.saveType;
    sav.forceSize = cfg.savSize;
    if (!m.boot(cfg.romPath, sav)) {
        std::fprintf(stderr, "error: cannot load ROM '%s'\n", cfg.romPath.c_str());
        return 1;
    }
    const bool forceValid = !cfg.saveType.empty() && cfg.saveType != "auto";

    // --- cartridge header + .sav status (Step 06/11 output, format kept) ---
    m.cart.saveType = m.savLoaded ? cartMediaName(m.bus.cartSave().media())
                    : (forceValid ? cfg.saveType : "auto");
    if (m.savLoaded)
        std::fprintf(stderr, "sav: loaded %s (media=%s size=%u)\n",
                     m.savPath.c_str(), cartMediaName(m.bus.cartSave().media()),
                     m.bus.cartSave().size());

    if (m.cart.valid) {
        std::fprintf(stderr, "cart: title=\"%s\" code=\"%s\" size=%zu save=%s "
                     "checksum=%s fixed=0x%02X(%s)\n",
                     m.cart.title, m.cart.gameCode, m.cart.romSize, m.cart.saveType.c_str(),
                     m.cart.checksumOk ? "OK" : "BAD", m.cart.fixed,
                     m.cart.fixedOk ? "OK" : "BAD");
    } else {
        std::fprintf(stderr, "cart: header too small (%zu bytes)\n", m.cart.romSize);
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
        m.bus.setMemTrace([&trace](uint32_t a, uint32_t v, int s, uint32_t pc, bool w) {
            const bool mmio = (a >= 0x04000000u && a < 0x04000400u);
            trace.mem(mmio ? "MMIO" : "MEM", w, a, s, v, pc);
        });
    }

    // --- scripted Bus self-test (validates trace + memory plumbing) ------
    if (cfg.dumpEwram) {
        m.bus.write32(0x02000000, 0xDEADBEEFu, 0);
        uint32_t got = m.bus.read32(0x02000000, 0);
        m.bus.write32(0x02000004, 0x12345678u, 0);
        uint32_t got2 = m.bus.read32(0x02000004, 0);
        std::fprintf(stderr, "ewram test: 0xDEADBEEF %s, 0x12345678 %s\n",
                     got == 0xDEADBEEFu ? "OK" : "MISMATCH",
                     got2 == 0x12345678u ? "OK" : "MISMATCH");
        if (got != 0xDEADBEEFu || got2 != 0x12345678u) return 2;
    }

    // Diagnostic: optional instruction trace (env-gated; golden-safe).
    if (const char* ipath = std::getenv("GBA_TRACE_INSTR"); ipath && *ipath) {
        static TraceSink sink;
        TraceInfo ti; ti.romName = baseName(cfg.romPath); ti.frames = cfg.frames;
        if (sink.open(ipath, ti)) { s_instrSink = &sink; m.cpu.traceInstr = instrTraceCb; }
    }

    // Diagnostic heartbeat (env-gated, golden-safe): GBA_HEARTBEAT=<every N
    // cycles> prints PC / stub-residency / r0 / r1 / sp so a long run can be
    // watched for progress vs. a stuck decompressor without a giant trace.
    const char* hb_env = std::getenv("GBA_HEARTBEAT");
    const uint64_t hb_every = (hb_env && *hb_env) ? strtoull(hb_env, nullptr, 10) : 0;

    // Step 12: --load-state restores the full machine state at this point,
    // overriding the BIOS-less reset above; --frames then runs that many MORE
    // frames from the restored cycle count (baseCycles).
    uint64_t baseCycles = 0;
    if (!cfg.loadStatePath.empty()) {
        std::string serr;
        if (!savestate::loadFile(cfg.loadStatePath, m.bus, m.cpu, m.ppu, m.apu, &serr)) {
            std::fprintf(stderr, "error: %s\n", serr.c_str());
            return 3;
        }
        baseCycles = m.cpu.cycles;
        std::fprintf(stderr, "savestate: loaded %s (resuming at cycle %llu)\n",
                     cfg.loadStatePath.c_str(), (unsigned long long)baseCycles);
    }

    uint64_t budget = baseCycles + (cfg.maxCycles
                    ? cfg.maxCycles
                    : (uint64_t)cfg.frames * Ppu::kFrameCycles);
    // Step 13: wall-clock timing of the emulation loop (bench/compat runs).
    const auto tStart = std::chrono::steady_clock::now();
    m.runToCycle(budget, hb_every);
    res.realSeconds = std::chrono::duration<double>(
        std::chrono::steady_clock::now() - tStart).count();
    res.cycles = m.cpu.cycles;
    res.frames = res.cycles / (uint64_t)Ppu::kFrameCycles;

    // Step 12: --save-state writes the full machine state after the run.
    if (!cfg.saveStatePath.empty()) {
        std::string serr;
        if (savestate::saveFile(cfg.saveStatePath, m.bus, m.cpu, m.ppu, m.apu, &serr))
            std::fprintf(stderr, "savestate: wrote %s (%llu cycles)\n",
                         cfg.saveStatePath.c_str(), (unsigned long long)m.cpu.cycles);
        else
            std::fprintf(stderr, "error: %s\n", serr.c_str());
    }

    // Step 11: auto-save on clean exit when the cart media was written.
    res.saveMedia = cartMediaName(m.bus.cartSave().media());
    if (m.bus.cartSave().dirty()) {
        res.saveWritten = m.bus.cartSave().saveFile(m.savPath);
        if (res.saveWritten)
            std::fprintf(stderr, "sav: wrote %s (media=%s)\n",
                         m.savPath.c_str(), res.saveMedia.c_str());
    }

    // Framebuffer: the PPU's 240x160 RGB555 words (Step 06).
    res.fb.assign(m.ppu.fb(), m.ppu.fb() + Machine::kFbW * Machine::kFbH);

    m.ring.drain(res.audio);
    trace.close();
    return 0;
}

} // namespace gba
