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

int main() {
    test_registry_sanity();
    test_reset_values();
    test_access_semantics();
    test_loop_trace();
    std::printf("gba_tests: %d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
