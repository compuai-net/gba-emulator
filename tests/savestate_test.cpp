// Step 12: savestate acceptance harness.
//
// Acceptance criteria (plan Step 12):
//   1. Round-trip is byte-identical: run N frames -> save -> restore into a
//      FRESH machine -> run N more frames -> the framebuffer (and the cycle
//      count) must match an uninterrupted 2N-frame run exactly.
//   2. A wrong-version / truncated / bad-magic file FAILS LOUDLY (load()
//      returns false with a message) -- never silently corrupts state.
//
// The machine setup + run loop mirror src/core/gba.cpp exactly (same init,
// same audio-ring pacing, same DMA-special trigger) so the reference run and
// the restored run are cycle-for-cycle identical.
//
// Usage: gba_savestate_tests <rom.gba>
#include "core/savestate.hpp"
#include "core/bus.hpp"
#include "core/cpu.hpp"
#include "core/ppu.hpp"
#include "core/apu.hpp"
#include "core/audio.hpp"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

using namespace gba;

namespace {

int g_failures = 0;
int g_checks = 0;
void check(bool cond, const std::string& what) {
    g_checks++;
    if (!cond) { g_failures++; std::fprintf(stderr, "  FAIL: %s\n", what.c_str()); }
}

// A self-contained machine, identical to the one gba_run() builds.
struct RefMachine {
    Bus bus;
    Ppu ppu;
    Apu apu;
    Cpu cpu;
    AudioRing ring;

    explicit RefMachine(const std::string& rom) : ppu(&bus), apu(&bus) {
        if (!bus.loadRom(rom)) {
            std::fprintf(stderr, "FATAL: cannot load ROM '%s'\n", rom.c_str());
            std::exit(2);
        }
        bus.attachPpu(&ppu);
        bus.attachApu(&apu);
        cpu.bus = &bus;
        cpu.reset(0x08000000u);
        cpu.r[13] = 0x03007FE0u;   // GBATEK SP_svc after BIOS hand-off
        cpu.r[15] = 0x08000000u;   // cart entry branch
        cpu.ime = false;
        cpu.cpsr &= ~0x80u;        // unmask IRQs (matches gba_run boot)
    }

    // Run until cpu.cycles >= target (mirrors gba_run's main loop verbatim).
    void runTo(uint64_t target) {
        while (cpu.cycles < target) {
            uint32_t c = cpu.step();
            if (c == 0) break;
            ppu.step(c);
            bus.stepTimers(c);
            const uint64_t audioTarget = cpu.cycles / 350ull;
            const uint64_t audioCap = ring.capacity();
            while (ring.pending() < (audioTarget < audioCap ? audioTarget : audioCap))
                ring.push(apu.sampleTick());
            if (apu.fifoLow()) bus.dma().triggerSpecial();
        }
    }

    std::vector<uint32_t> fb() const {
        return std::vector<uint32_t>(ppu.fb(), ppu.fb() + 240 * 160);
    }
};

// Compare two framebuffers; report up to `maxReport` differing pixels.
int fbDiff(const std::vector<uint32_t>& a, const std::vector<uint32_t>& b,
           int maxReport = 5) {
    int diffs = 0;
    for (size_t i = 0; i < a.size() && i < b.size(); i++) {
        if (a[i] != b[i]) {
            if (diffs < maxReport)
                std::fprintf(stderr, "    fb[%zu]: ref=0x%08x got=0x%08x\n",
                             i, a[i], b[i]);
            diffs++;
        }
    }
    return diffs;
}

} // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        std::fprintf(stderr, "usage: %s <rom.gba>\n", argv[0]);
        return 2;
    }
    const std::string rom = argv[1];
    const uint64_t frame = Ppu::kFrameCycles;   // 280,896
    const uint64_t S = 100 * frame;             // save point
    const uint64_t T = 200 * frame;             // end point

    std::printf("== savestate round-trip on %s ==\n", rom.c_str());

    // --- reference: uninterrupted 200 frames -------------------------------
    RefMachine ref(rom);
    ref.runTo(T);
    std::vector<uint32_t> fbRef = ref.fb();
    const uint64_t refCycles = ref.cpu.cycles;

    // --- interrupted: 100 frames -> save -> restore into a FRESH machine ---
    RefMachine a(rom);
    a.runTo(S);
    std::vector<uint32_t> fbAtS = a.fb();
    const uint64_t saveCycles = a.cpu.cycles;

    Writer w;
    savestate::save(a.bus, a.cpu, a.ppu, a.apu, w);
    const std::vector<uint8_t> blob = w.buf;
    std::printf("  state blob: %zu bytes (saved at cycle %llu)\n",
                blob.size(), (unsigned long long)saveCycles);

    RefMachine b(rom);                 // fresh machine, same ROM, reset
    std::string err;
    check(savestate::load(b.bus, b.cpu, b.ppu, b.apu, blob, &err),
          "load(valid blob) succeeds");
    if (!err.empty()) std::printf("  (load note: %s)\n", err.c_str());
    b.runTo(T);
    std::vector<uint32_t> fbB = b.fb();

    // --- the round-trip must be byte-identical -----------------------------
    int d = fbDiff(fbRef, fbB);
    check(d == 0, "framebuffer byte-identical after restore + 100 more frames");
    check(b.cpu.cycles == refCycles,
          "cycle count identical (restored run ends where the reference ends)");

    // --- meaningfulness: the ROM must actually change the framebuffer ------
    // (otherwise a corrupted restore could still match; guard against a vacuous
    //  pass on a static screen).
    int dyn = fbDiff(fbAtS, fbRef);
    std::printf("  dynamics: %d px differ between frame 100 and frame 200\n", dyn);
    check(dyn > 0, "ROM is dynamic over the test window (test is meaningful)");

    // --- file round-trip (exercises saveFile/loadFile, the CLI path) -------
    const std::string tmp = "gba_savestate_rt.tmp";
    check(savestate::saveFile(tmp, a.bus, a.cpu, a.ppu, a.apu, &err),
          "saveFile writes a state file");
    RefMachine c(rom);
    check(savestate::loadFile(tmp, c.bus, c.cpu, c.ppu, c.apu, &err),
          "loadFile reads it back");
    c.runTo(T);
    check(fbDiff(fbRef, c.fb()) == 0, "file round-trip framebuffer identical");
    std::remove(tmp.c_str());

    // --- failure modes must be LOUD, never silent --------------------------
    // (a) wrong version
    {
        std::vector<uint8_t> bad = blob;
        bad[8] = 99; bad[9] = 0; bad[10] = 0; bad[11] = 0;   // version = 99
        RefMachine x(rom);
        err.clear();
        bool ok = savestate::load(x.bus, x.cpu, x.ppu, x.apu, bad, &err);
        check(!ok, "wrong-version file is rejected");
        check(!err.empty(), "wrong-version rejection carries a message");
        std::printf("  wrong-version -> %s\n", err.c_str());
    }
    // (b) bad magic
    {
        std::vector<uint8_t> bad = blob;
        bad[0] = 'X';
        RefMachine x(rom);
        err.clear();
        bool ok = savestate::load(x.bus, x.cpu, x.ppu, x.apu, bad, &err);
        check(!ok, "bad-magic file is rejected");
        std::printf("  bad-magic     -> %s\n", err.c_str());
    }
    // (c) truncated
    {
        std::vector<uint8_t> bad(blob.begin(), blob.begin() + blob.size() / 2);
        RefMachine x(rom);
        err.clear();
        bool ok = savestate::load(x.bus, x.cpu, x.ppu, x.apu, bad, &err);
        check(!ok, "truncated file is rejected");
        std::printf("  truncated     -> %s\n", err.c_str());
    }

    std::printf("== savestate: %d/%d checks passed ==\n",
                g_checks - g_failures, g_checks);
    return g_failures ? 1 : 0;
}
