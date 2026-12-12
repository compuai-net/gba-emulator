// Step 03 acceptance tests: MMIO registry reset values + access semantics,
// and the loop-trace harness ("every access with PC context" acceptance).
//
// Run via scripts/run-tests.sh (build/gba_tests). Exit code = failure count.
#include "core/bus.hpp"
#include "core/mmio.hpp"
#include "core/trace.hpp"
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
#include <unistd.h>

static int g_checks = 0, g_failures = 0;
#define CHECK(cond, msg) do { g_checks++; if (!(cond)) { g_failures++; \
    std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, msg); } } while (0)

using namespace gba;

// ---------------------------------------------------------------- registry
static void test_registry_sanity() {
    CHECK(Mmio::regCount() == 97, "registry must hold the 97 parsed GBATEK entries");
    // Spot-check a few known names via find().
    struct { uint32_t addr; const char* name; uint8_t size; MmioAccess acc; } expect[] = {
        {0x04000000, "DISPCNT",   2, MmioAccess::RW},
        {0x04000006, "VCOUNT",    2, MmioAccess::RO},
        {0x04000010, "BG0HOFS",   2, MmioAccess::WO},
        {0x04000130, "KEYINPUT",  2, MmioAccess::RO},
        {0x04000200, "IE",        2, MmioAccess::RW},
        {0x04000300, "POSTFLG",   1, MmioAccess::RW},
    };
    for (const auto& e : expect) {
        const MmioReg* r = Mmio().find(e.addr);
        CHECK(r != nullptr, "find() must locate declared register");
        if (r) {
            CHECK(std::strcmp(r->name, e.name) == 0, "name matches GBATEK");
            CHECK(r->size == e.size, "size matches GBATEK");
            CHECK(r->access == e.acc, "access matches GBATEK");
        }
    }
    // Every declared register must sit inside the IO window.
    // (Table is private; verify through find() on a few edges instead.)
    Mmio m;
    uint32_t v = 0;
    CHECK(m.read(0x04000000, 2, &v), "read inside window OK");
    CHECK(!m.read(0x03FFFFFC, 1, &v), "read below window rejected");
    CHECK(!m.read(0x04000400, 1, &v), "read above window rejected");
}

// ----------------------------------------------------------- reset values
// Sampled list; sources in docs/mmio-registers.md (GBATEK citations).
static void test_reset_values() {
    Bus bus;
    const uint32_t PC = 0x08000000;
    struct { uint32_t addr; uint16_t val; const char* what; } rw16[] = {
        {0x04000000, 0x0000, "DISPCNT reset 0x0000 (mode 0)"},
        {0x04000004, 0x0000, "DISPSTAT reset 0x0000 (no flags)"},
        {0x04000006, 0x0000, "VCOUNT reset 0 (LY starts at 0)"},
        {0x04000200, 0x0000, "IE reset 0x0000"},
        {0x04000202, 0x0000, "IF reset 0x0000"},
        {0x04000204, 0x0000, "WAITCNT reset 0x0000"},
        {0x04000208, 0x0000, "IME reset 0 (BIOS EI later)"},
    };
    for (const auto& e : rw16) {
        uint16_t got = bus.read16(e.addr, PC);
        if (got != e.val) { g_failures++; g_checks++;
            std::printf("FAIL reset %s: got 0x%04X want 0x%04X\n", e.what, got, e.val); }
        else { g_checks++; }
    }
    // POSTFLG: GBATEK "After initial reset, the GBA BIOS initializes the
    // register to 01h".
    CHECK(bus.read8(0x04000300, PC) == 0x01, "POSTFLG reset 0x01 (GBATEK)");
    // KEYINPUT idle: "0=Pressed, 1=Released", bits 10-15 unused => 0x03FF.
    CHECK(bus.read16(0x04000130, PC) == 0x03FF, "KEYINPUT idle read 0x03FF");
}

// ------------------------------------------------------- access semantics
static void test_access_semantics() {
    Bus bus;
    const uint32_t PC = 0x08000000;
    // RW round-trips at 8/16/32-bit width.
    bus.write16(0x04000008, 0xABCD, PC);              // BG0CNT
    CHECK(bus.read16(0x04000008, PC) == 0xABCD, "BG0CNT 16-bit round-trip");
    bus.write8(0x04000008, 0x34, PC);
    CHECK(bus.read8(0x04000008, PC) == 0x34, "BG0CNT 8-bit write visible");
    CHECK((bus.read16(0x04000008, PC) & 0xFF) == 0x34, "byte write keeps high byte");
    bus.write32(0x04000028, 0x11223344, PC);          // BG2X (size 4, W)
    uint32_t got = bus.read32(0x04000028, PC);
    CHECK(got == 0x11223344, "BG2X 32-bit round-trip (WO stub readable)");
    // RO: writes ignored (VCOUNT, KEYINPUT).
    bus.write16(0x04000006, 0xFFFF, PC);
    CHECK(bus.read16(0x04000006, PC) == 0x0000, "VCOUNT write ignored (RO)");
    bus.write16(0x04000130, 0x0000, PC);
    CHECK(bus.read16(0x04000130, PC) == 0x03FF, "KEYINPUT write ignored (RO)");
    // IF write-1-to-clear (GBATEK), exercised via the device hook raiseIrq().
    Mmio mm;
    uint32_t v = 0;
    mm.raiseIrq(0x0001);                              // V-Blank flag set
    mm.read(0x04000202, 2, &v);
    CHECK(v == 0x0001, "raiseIrq sets IF bit");
    mm.write(0x04000202, 2, 0x0001);                  // ack: write 1 clears
    mm.read(0x04000202, 2, &v);
    CHECK(v == 0x0000, "IF write-1-to-clear");
    // Unknown IO byte: must not crash, reads 0xFF-ish, writes dropped.
    const uint32_t unk = 0x040003FC;
    CHECK(Mmio().find(unk) == nullptr, "0x040003FC is undeclared");
    CHECK(bus.read8(unk, PC) == 0xFF, "unknown IO reads 0xFF (no crash)");
    bus.write8(unk, 0x5A, PC);
    CHECK(bus.read8(unk, PC) == 0xFF, "unknown IO write dropped");
}

// ------------------------------------------------------------ loop trace
// "Trace log shows every access with PC context" (Step 03 acceptance).
// Without a CPU yet (Step 04), a loop of synthetic accesses through the real
// Bus stands in for a loop ROM: same registry, same trace plumbing.
static void test_loop_trace() {
    char tmpl[] = "/tmp/gba_mmio_loop_XXXXXX";
    int fd = ::mkstemp(tmpl);
    if (fd < 0) { CHECK(false, "mkstemp for loop trace"); return; }
    ::close(fd);
    std::string path = tmpl;

    TraceSink trace;
    TraceInfo info; info.romName = "mmio-loop"; info.frames = 16;
    CHECK(trace.open(path, info), "trace opens");

    Bus bus;
    bus.setMemTrace([&trace](uint32_t a, uint32_t v, int s, uint32_t pc, bool w) {
        const bool mmio = (a >= 0x04000000u && a < 0x04000400u);
        trace.mem(mmio ? "MMIO" : "MEM", w, a, s, v, pc);
    });

    struct { uint32_t addr; uint8_t size; } loop[] = {
        {0x04000000, 2}, {0x04000004, 2}, {0x04000006, 2}, {0x04000008, 2},
        {0x04000010, 2}, {0x04000028, 4}, {0x04000130, 2}, {0x04000200, 2},
        {0x04000202, 2}, {0x04000208, 2}, {0x04000300, 1}, {0x04000301, 1},
    };
    constexpr size_t kLoop = sizeof(loop) / sizeof(loop[0]);
    for (int iter = 0; iter < 16; iter++) {
        uint32_t pc = 0x08000000u + (uint32_t)iter * 0x40u;   // synthetic ARM PC
        for (size_t j = 0; j < kLoop; j++) {
            const auto& e = loop[j];
            switch (e.size) {
            case 1: bus.write8(e.addr, (uint8_t)iter, pc);
                    (void)bus.read8(e.addr, pc); break;
            case 2: bus.write16(e.addr, (uint16_t)(iter * 0x111), pc);
                    (void)bus.read16(e.addr, pc); break;
            default: bus.write32(e.addr, 0xDEADBEEFu + (uint32_t)iter, pc);
                     (void)bus.read32(e.addr, pc); break;
            }
        }
    }
    trace.close();

    // Verify: every sampled register has >=1 MMIO R and >=1 MMIO W line, all
    // with PC context (pc=0x08......).
    FILE* f = std::fopen(path.c_str(), "r");
    CHECK(f != nullptr, "trace log written");
    if (!f) return;
    std::vector<std::string> lines;
    char buf[512];
    int mmioR = 0, mmioW = 0, withPc = 0;
    std::vector<bool> sawR(16, false), sawW(16, false);
    while (std::fgets(buf, sizeof(buf), f)) {
        std::string l = buf;
        if (l.rfind("MMIO R ", 0) == 0) mmioR++;
        else if (l.rfind("MMIO W ", 0) == 0) mmioW++;
        if (l.find("pc=0x8") != std::string::npos) withPc++;  // 0x08...... prints without leading zero
        for (size_t i = 0; i < kLoop; i++) {
            char pat[32]; std::snprintf(pat, sizeof(pat), "addr=0x%x ", loop[i].addr);
            if (l.find(pat) != std::string::npos) {
                if (l.rfind("MMIO R ", 0) == 0) sawR[i] = true;
                if (l.rfind("MMIO W ", 0) == 0) sawW[i] = true;
            }
        }
    }
    std::fclose(f);
    CHECK(mmioR == 16 * 12 && mmioW == 16 * 12, "16 iters x 12 regs: R and W counts");
    CHECK(withPc == mmioR + mmioW, "every MMIO line carries PC context");
    for (size_t i = 0; i < kLoop; i++) {
        CHECK(sawR[i] && sawW[i], "each sampled register appears as R and W");
    }
    std::remove(path.c_str());
    std::printf("loop-trace: %d MMIO R + %d MMIO W lines, all with pc context\n", mmioR, mmioW);
}

// ------------------------------------------------------- Step 06: timers
// Pins the GBATEK timer semantics that were initially wrong here:
//  * prescaler = TMxH bits 0-1 {F/1, F/64, F/256, F/1024} (not bits 3-5)
//  * timer IRQ enable = TMxH bit 6 (bit 2 is the count-up/cascade flag)
//  * IF flags: Timer0..3 = bits 3..6 (GBATEK IF: bit 2 = V-Counter match)
//  * TM1..TM3 bit 2 = tick once per overflow of the previous timer
static void test_timers() {
    const uint32_t PC = 0x08000000;
    auto prog = [](Bus& bus, int i, uint16_t reload, uint16_t ctrl) {
        bus.write16(0x04000100u + 4u * (uint32_t)i, reload, PC);  // TMxL
        bus.write16(0x04000102u + 4u * (uint32_t)i, ctrl, PC);    // TMxH
    };
    auto iflags = [](Bus& bus) { return bus.read16(0x04000202u, PC, false); };

    // 1) Prescaler codes with reload 0xFFFE (2 ticks per overflow):
    //    overflow period = 2 * {1, 64, 256, 1024} CPU cycles.
    struct { uint16_t code; uint32_t period; } psc[] = {
        {0, 2}, {1, 128}, {2, 512}, {3, 2048},
    };
    for (const auto& p : psc) {
        Bus bus;
        prog(bus, 0, 0xFFFE, (uint16_t)(0xC0u | p.code));  // start+IRQ | code
        bus.stepTimers(p.period - 1);
        CHECK((iflags(bus) & 0x0008u) == 0, "no Timer0 IRQ one cycle below period");
        bus.stepTimers(1);
        CHECK((iflags(bus) & 0x0008u) != 0, "Timer0 IRQ exactly at prescaler period");
    }

    // 2) IRQ enable is bit 6 -- bit 2 (cascade flag) must NOT raise IRQs.
    {
        Bus bus;
        prog(bus, 0, 0xFFFE, 0x84);   // start + bit2 set, bit6 clear
        bus.stepTimers(2);            // F/1: overflow every 2 cycles
        CHECK((iflags(bus) & 0x0008u) == 0, "TMxH bit 2 must not enable the timer IRQ");
    }
    {
        Bus bus;
        prog(bus, 0, 0xFFFE, 0xC0);   // start + bit6
        bus.stepTimers(2);
        CHECK((iflags(bus) & 0x0008u) != 0, "TMxH bit 6 enables the timer IRQ");
    }

    // 3) IF bit mapping: Timer i raises exactly IF bit 3+i (0x08/0x10/0x20/0x40).
    {
        const uint16_t expect[4] = {0x0008, 0x0010, 0x0020, 0x0040};
        for (int i = 0; i < 4; i++) {
            Bus bus;
            prog(bus, i, 0xFFFE, 0xC0);   // F/1, start + IRQ, no cascade
            bus.stepTimers(2);
            CHECK(iflags(bus) == expect[i], "timer i raises exactly IF bit 3+i");
        }
    }

    // 4) Cascade: TM1 bit 2 ticks once per TM0 overflow. TM0 F/1 overflows
    //    every 2 cycles; TM1 reload 0xFFFF overflows on its very first tick.
    {
        Bus bus;
        prog(bus, 0, 0xFFFE, 0x80);   // F/1, start, IRQ off
        prog(bus, 1, 0xFFFF, 0xC4);   // cascade + start + IRQ
        bus.stepTimers(2);
        CHECK((iflags(bus) & 0x0010u) != 0, "TM1 cascades from TM0 overflow");
        CHECK((iflags(bus) & 0x0008u) == 0, "TM0 IRQ stays disabled");
    }

    // 5) SpongeBob's boot programming end to end: TM0/TM1 reload 0xFFFE with
    //    prescaler code 2 (F/256) => 512-cycle overflow = the 32.768 kHz
    //    sound sample rate. TM2 cascades from TM1 (bit 2, reload 0xFC00 =>
    //    1024 ticks) with the timer IRQ on => one IRQ per 1024*512 cycles.
    {
        Bus bus;
        prog(bus, 0, 0xFFFE, 0x82);
        prog(bus, 1, 0xFFFE, 0xC2);   // game keeps TM1 IRQ off; we observe it
        bus.stepTimers(511);
        CHECK((iflags(bus) & 0x0010u) == 0, "TM1 silent one cycle below 512");
        bus.stepTimers(1);
        CHECK((iflags(bus) & 0x0010u) != 0, "TM1 overflows every 512 cycles (32.768 kHz)");
    }
    {
        Bus bus;
        prog(bus, 0, 0xFFFE, 0x82);
        prog(bus, 1, 0xFFFE, 0x82);   // exactly as programmed in the ROM
        prog(bus, 2, 0xFC00, 0xC4);   // cascade + start + IRQ
        // 512-cycle chunks: TM1 overflows once per chunk; TM2 needs 1024.
        for (int c = 0; c < 1023; c++) bus.stepTimers(512);
        CHECK((iflags(bus) & 0x0020u) == 0, "TM2 silent after 1023 cascaded ticks");
        bus.stepTimers(512);          // 524288 cycles = 1024 * 512 total
        CHECK((iflags(bus) & 0x0020u) != 0, "TM2 IRQ once per 1024*512 cycles");
        // Sanity: the TM2 period spans more than one video frame (280896),
        // i.e. it is a slow audio-side event, not a per-scanline one.
        CHECK(524288u > 280896u, "TM2 period spans more than one frame");
    }

    // 6) Step 08: TMxL write semantics -- reads show the live counter while
    //    running; a write while running reloads the counter IMMEDIATELY
    //    (GBATEK), a write while stopped mirrors it.
    {
        Bus bus;
        prog(bus, 0, 0x0000, 0x80);            // F/1, start, IRQ off
        bus.stepTimers(100);
        CHECK(bus.read16(0x04000100u, PC, false) == 100u, "TMxL reads the live counter");
        bus.write16(0x04000100u, 0xFF00, PC);  // write while running
        CHECK(bus.read16(0x04000100u, PC, false) == 0xFF00u,
              "TMxL write while running reloads the counter at once");
        bus.stepTimers(1);
        CHECK(bus.read16(0x04000100u, PC, false) == 0xFF01u,
              "counter resumes from the written reload");
    }
    {
        Bus bus;
        prog(bus, 0, 0x0000, 0x00);            // stopped
        bus.write16(0x04000100u, 0xABCD, PC);
        CHECK(bus.read16(0x04000100u, PC, false) == 0xABCDu,
              "stopped timer mirrors the reload value");
    }
}

int main() {
    test_registry_sanity();
    test_reset_values();
    test_access_semantics();
    test_loop_trace();
    test_timers();
    std::printf("gba_tests: %d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
