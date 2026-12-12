// Step 06 acceptance tests: PPU timing model + display modes 0/3/4/5 + OBJ.
//
// Run via scripts/run-tests.sh (build/gba_ppu_tests). Exit code = failure count.
// Self-checking against GBATEK-defined behaviour: VCOUNT/DISPSTAT timing,
// HBlank/VBlank/VCount IRQ wiring, scroll registers, BG+OBJ priority rules.
#include "core/bus.hpp"
#include "core/ppu.hpp"
#include <cstdio>
#include <cstring>
#include <cstdint>

static int g_checks = 0, g_failures = 0;
#define CHECK(cond, msg) do { g_checks++; if (!(cond)) { g_failures++; \
    std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, msg); } } while (0)

using namespace gba;

// IF register bits (GBATEK): 0=VBlank, 1=HBlank, 2=VCount, ...
static const uint16_t IF_VBLANK = 0x0001, IF_HBLANK = 0x0002, IF_VCOUNT = 0x0004;

// ---------------------------------------------------------------- helpers
// (pc = 0 everywhere: tests are not traced.)
static void write16(Bus& bus, uint32_t addr, uint16_t v, uint32_t pc = 0) { bus.write16(addr, v, pc); }
static uint16_t read16(Bus& bus, uint32_t addr, uint32_t pc = 0) { return bus.read16(addr, pc); }
static void vram16(Bus& bus, uint32_t off, uint16_t v) { bus.write16(0x06000000 + off, v, 0); }
static void pal16(Bus& bus, uint32_t off, uint16_t v) { bus.write16(0x05000000 + off, v, 0); }

// ---------------------------------------------------------------- timing
static void test_timing() {
    Bus bus; Ppu ppu(&bus); bus.attachPpu(&ppu);

    // Reset state (registry reset values, no flags): line 0, DISPSTAT 0, VCOUNT 0.
    CHECK(ppu.line() == 0, "reset: line 0");
    CHECK(read16(bus, 0x04000004, 0) == 0x0000, "reset: DISPSTAT reads 0 (registry)");
    CHECK(read16(bus, 0x04000006, 0) == 0, "reset: VCOUNT 0");

    // One line worth of cycles advances VCOUNT by exactly 1.
    ppu.step(Ppu::kLineCycles);
    CHECK(ppu.line() == 1, "after 1232 cycles: line 1");
    CHECK(read16(bus, 0x04000006, 0) == 1, "VCOUNT tracks line()");

    // HBlank flag at dot 1006 of every line.
    ppu.reset();
    ppu.step(1004);
    CHECK((read16(bus, 0x04000004, 0) & 0x0002) == 0, "dot 1004: HBlank flag not yet");
    ppu.step(2);
    CHECK((read16(bus, 0x04000004, 0) & 0x0002) != 0, "dot 1006: HBlank flag set");

    // VBlank flag: set entering line 160, held through line 227, cleared at 0.
    ppu.reset();
    for (int l = 0; l < 159; l++) ppu.step(Ppu::kLineCycles);
    CHECK((read16(bus, 0x04000004, 0) & 0x0001) == 0, "line 159: VBlank flag clear");
    ppu.step(Ppu::kLineCycles);                       // enter line 160
    CHECK((read16(bus, 0x04000004, 0) & 0x0001) != 0, "line 160: VBlank flag set");
    for (int l = 160; l < 227; l++) ppu.step(Ppu::kLineCycles);
    CHECK((read16(bus, 0x04000004, 0) & 0x0001) != 0, "line 227: VBlank flag still set");
    ppu.step(Ppu::kLineCycles);                       // wrap to line 0
    CHECK((read16(bus, 0x04000004, 0) & 0x0001) == 0, "frame wrap: VBlank flag cleared");

    // Full-frame budget: 228 lines * 1232 = 280896 cycles (GBATEK, ~59.73 Hz).
    ppu.reset();
    ppu.step(Ppu::kFrameCycles);
    CHECK(ppu.line() == 0, "one frame lands back on line 0");
    CHECK(ppu.totalCycles() == 280896, "frame = 280896 cycles (228*1232)");

    // VBlank IRQ (DISPSTAT bit 3 enable) fires on entry into line 160.
    ppu.reset();
    write16(bus, 0x04000004, 0x0008, 0);
    CHECK((read16(bus, 0x04000004, 0) & 0x0008) != 0, "DISPSTAT enable bit reads back");
    write16(bus, 0x04000202, 0xFFFF, 0);            // clear pending IF
    for (int l = 0; l < 160; l++) ppu.step(Ppu::kLineCycles);
    CHECK((read16(bus, 0x04000202, 0) & IF_VBLANK) != 0, "VBlank IRQ fires at line 160");

    // HBlank IRQ (DISPSTAT bit 4): visible lines only -> 160 per frame.
    ppu.reset();
    write16(bus, 0x04000004, 0x0010, 0);
    write16(bus, 0x04000202, 0xFFFF, 0);
    int hblankIrqs = 0;
    for (int l = 0; l < 228; l++) {
        ppu.step(Ppu::kLineCycles);
        if (read16(bus, 0x04000202, 0) & IF_HBLANK) { hblankIrqs++; write16(bus, 0x04000202, 0xFFFF, 0); }
    }
    CHECK(hblankIrqs == 160, "HBlank IRQ fires exactly 160x/frame (visible lines only)");

    // VCount match IRQ (LYC = DISPSTAT bits 8-15, enable bit 5).
    ppu.reset();
    write16(bus, 0x04000004, 0x0020 | (100 << 8), 0);
    write16(bus, 0x04000202, 0xFFFF, 0);
    for (int l = 0; l < 99; l++) ppu.step(Ppu::kLineCycles);
    CHECK((read16(bus, 0x04000202, 0) & IF_VCOUNT) == 0, "LYC=100: no IRQ before line 100");
    ppu.step(Ppu::kLineCycles);                       // enter line 100
    CHECK((read16(bus, 0x04000202, 0) & IF_VCOUNT) != 0, "LYC=100: VCount IRQ at line 100");
    // No re-fire while staying on the matched line (rising edge only).
    write16(bus, 0x04000202, 0xFFFF, 0);
    ppu.step(Ppu::kLineCycles * 2);                   // lines 101, 102
    CHECK((read16(bus, 0x04000202, 0) & IF_VCOUNT) == 0, "VCount IRQ is edge-triggered");
}

// ------------------------------------------------------------- mode 3
static void test_mode3() {
    Bus bus; Ppu ppu(&bus); bus.attachPpu(&ppu);
    write16(bus, 0x04000000, 3, 0);                 // mode 3: 16-bit direct colour

    vram16(bus, 5 * 240 * 2 + 10 * 2, 0x1234);   // line 5, x=10
    ppu.renderLineNow(5);
    CHECK(ppu.fb()[5 * 240 + 10] == 0x1234, "mode 3: VRAM pixel appears in framebuffer");
    CHECK(ppu.fb()[5 * 240 + 11] == 0x0000, "mode 3: neighbouring pixel stays backdrop");

    // (fb_ is 240x160 -- only visible lines exist; line 100 stays in range.)
    vram16(bus, 100 * 240 * 2 + 0, 0xABCD);      // independent line
    ppu.renderLineNow(100);
    CHECK(ppu.fb()[100 * 240] == 0xABCD, "mode 3: line 100 rendered independently");
}

// ------------------------------------------------------------- mode 0
// Shared setup: mode 0, BG0 enabled; char base block 1 (0x4000), screen base 0.
//   tile 0  (0x4000): all pixels idx 2 -> palette colour 2
//   tile 1  (0x4040): all pixels idx 0 -> transparent (backdrop)
//   tile 33 (0x4420): all pixels idx 4
// Map: (0,0)->tile 0, (1,0)->tile 1, (0,1)->tile 33.
static void setupMode0(Bus& bus) {
    write16(bus, 0x04000000, 0x0100, 0);            // mode 0 | BG0 enable
    write16(bus, 0x04000008, 0x04, 0);              // BGCNT0: prio 0, char base 1, screen base 0
    for (int i = 0; i < 16; i++) vram16(bus, 0x4000 + i * 2, 0x2222);  // tile 0
    for (int i = 0; i < 16; i++) vram16(bus, 0x4020 + i * 2, 0x0000);  // tile 1
    for (int i = 0; i < 16; i++) vram16(bus, 0x4420 + i * 2, 0x4444);  // tile 33
    vram16(bus, 0,  0);                          // map (0,0) -> tile 0
    vram16(bus, 2,  1);                          // map (1,0) -> tile 1
    vram16(bus, 64, 33);                         // map (0,1) -> tile 33
    pal16(bus, 2 * 2, 0x1234);                   // palette colour 2
    pal16(bus, 4 * 2, 0x8888);                   // palette colour 4
    pal16(bus, 0,     0xABCD);                   // palette colour 0 = backdrop
}

static void test_mode0() {
    Bus bus; Ppu ppu(&bus); bus.attachPpu(&ppu);
    setupMode0(bus);
    ppu.renderLineNow(0);

    CHECK(ppu.fb()[0] == 0x1234, "mode 0: tile+palette colour");
    CHECK(ppu.fb()[7] == 0x1234, "mode 0: last pixel of tile column 0");
    CHECK(ppu.fb()[8] == 0xABCD, "mode 0: transparent pixel shows backdrop");

    ppu.renderLineNow(8);                        // second map row
    CHECK(ppu.fb()[8 * 240] == 0x8888, "mode 0: map row 1 renders tile 33");

    // Vertical scroll: VOFS=8 -> screen row 0 samples map row 1.
    write16(bus, 0x04000012, 8, 0);                 // BG0VOFS
    ppu.renderLineNow(0);
    CHECK(ppu.fb()[0] == 0x8888, "mode 0: VOFS=8 samples map row 1");
    write16(bus, 0x04000012, 0, 0);

    // Horizontal scroll: HOFS=8 -> screen x 0 samples map column 1 (transparent).
    write16(bus, 0x04000010, 8, 0);                 // BG0HOFS
    ppu.renderLineNow(0);
    CHECK(ppu.fb()[0] == 0xABCD, "mode 0: HOFS=8 shows transparent tile");
    write16(bus, 0x04000010, 0, 0);
}

// ------------------------------------------------------------- BG priority
static void test_priority() {
    Bus bus; Ppu ppu(&bus); bus.attachPpu(&ppu);
    // Mode 0, BG0 + BG1 sharing one map (screen base 0).
    // BG0: char base 1 (tiles idx 2), BG1: char base 0 (tiles idx 1).
    write16(bus, 0x04000000, 0x0100 | 0x0200, 0);   // BG0 | BG1 enable
    write16(bus, 0x04000008, 0x03 | (1 << 2), 0);   // BGCNT0: prio 3, char base 1
    write16(bus, 0x0400000A, 0x00 | (2 << 2), 0);   // BGCNT1: prio 0, char base 2
    for (int i = 0; i < 16; i++) vram16(bus, 0x4000 + i * 2, 0x2222);  // BG0 tile: idx 2
    for (int i = 0; i < 16; i++) vram16(bus, 0x8000 + i * 2, 0x1111);     // BG1 tile: idx 1
    vram16(bus, 0, 0);                                         // map (0,0) -> tile 0
    pal16(bus, 1 * 2, 0x9999);                       // colour 1 (BG1)
    pal16(bus, 2 * 2, 0x7777);                       // colour 2 (BG0)
    ppu.renderLineNow(0);
    CHECK(ppu.fb()[0] == 0x9999, "priority: BG1 (prio 0) beats BG0 (prio 3)");

    // Equal priority -> lower BG number wins.
    write16(bus, 0x04000008, 0x00 | (1 << 2), 0);   // BGCNT0: prio 0, char base 1
    ppu.renderLineNow(0);
    CHECK(ppu.fb()[0] == 0x7777, "equal priority: BG0 (lower index) wins");
}

// ------------------------------------------------------------- OBJ + priority
static void test_objs() {
    Bus bus; Ppu ppu(&bus); bus.attachPpu(&ppu);
    // --- OBJ over BG: OBJ (prio 0) beats BG (prio 3); transparent -> BG shows.
    setupMode0(bus);                               // BG0 prio 0, char base 1 ...
    write16(bus, 0x04000008, 0x03 | (1 << 2), 0);     // ... but prio 3 for this test
    write16(bus, 0x04000000, 0x0100 | 0x1000, 0);     // mode 0 | BG0 | OBJ enable
    pal16(bus, 2 * 2, 0x7777);                     // BG colour 2
    // OAM entry 0 (8 bytes: attr0 @+0, attr1 @+2, attr2 @+4, affine @+6):
    //   attr0: Y=10 (shape 0), attr1: X=20 (size 0), attr2: tile 5, prio 0, pal 0.
    bus.write16(0x07000000 + 0, 0x000A, 0);
    bus.write16(0x07000000 + 2, 0x0014, 0);
    bus.write16(0x07000000 + 4, 0x0005, 0);
    for (int i = 0; i < 16; i++) vram16(bus, 0x100A0 + i * 2, 0x3333);  // OBJ tile: idx 3
    pal16(bus, 0x200 + 3 * 2, 0x4444);             // OBJ palette colour 3
    ppu.renderLineNow(10);
    CHECK(ppu.fb()[10 * 240 + 20] == 0x4444, "OBJ prio 0 beats BG prio 3");
    CHECK(ppu.fb()[10 * 240 + 27] == 0x4444, "OBJ: last pixel of 8x8 tile");
    for (int i = 0; i < 16; i++) vram16(bus, 0x100A0 + i * 2, 0x0000);  // make transparent
    ppu.renderLineNow(10);
    CHECK(ppu.fb()[10 * 240 + 20] == 0x7777, "transparent OBJ pixel -> BG visible");

    // --- OBJ vs OBJ: different priorities, then equal.
    write16(bus, 0x04000000, 0x1000, 0);              // OBJ only
    // OBJ 0: Y=0, X=0, tile 0, prio 1.
    bus.write16(0x07000000 + 0, 0x0000, 0);
    bus.write16(0x07000000 + 2, 0x0000, 0);
    bus.write16(0x07000000 + 4, 0x0400, 0);           // prio 1 (bits 10-11), tile 0
    // OBJ 1: Y=0, X=0, tile 1, prio 0.
    bus.write16(0x07000000 + 8 + 0, 0x0000, 0);
    bus.write16(0x07000000 + 8 + 2, 0x0000, 0);
    bus.write16(0x07000000 + 8 + 4, 0x0001, 0);       // prio 0, tile 1
    for (int i = 0; i < 16; i++) vram16(bus, 0x10000 + i * 2, 0x1111);  // tile 0: idx 1
    for (int i = 0; i < 16; i++) vram16(bus, 0x10020 + i * 2, 0x2222);  // tile 1: idx 2
    pal16(bus, 0x200 + 1 * 2, 0xAAAA);
    pal16(bus, 0x200 + 2 * 2, 0xBBBB);
    ppu.renderLineNow(0);
    CHECK(ppu.fb()[0] == 0xBBBB, "OBJ overlap: lower prio number wins");
    bus.write16(0x07000000 + 4, 0x0000, 0);           // OBJ 0 prio 0 too
    ppu.renderLineNow(0);
    CHECK(ppu.fb()[0] == 0xAAAA, "equal OBJ priority: lower OAM index wins");
}

// ------------------------------------------------------------- mode 4/5
static void test_mode45() {
    Bus bus; Ppu ppu(&bus); bus.attachPpu(&ppu);

    // Mode 4: 8bpp, 160x128, colour 0 = transparent -> backdrop.
    write16(bus, 0x04000000, 4, 0);
    bus.write8(0x06000000 + 10 * 160 + 5, 3, 0);     // line 10, x=5 -> idx 3
    pal16(bus, 3 * 2, 0x5678);
    pal16(bus, 0,     0x9999);                    // colour 0 = backdrop
    ppu.renderLineNow(10);
    CHECK(ppu.fb()[10 * 240 + 5] == 0x5678, "mode 4: pixel from 8bpp VRAM + palette");
    CHECK(ppu.fb()[10 * 240 + 4] == 0x9999, "mode 4: idx 0 -> backdrop");

    // Mode 5: 16bpp, 160x128; x >= 160 -> backdrop.
    write16(bus, 0x04000000, 5, 0);
    vram16(bus, 100 * 160 * 2 + 10 * 2, 0x1234);  // line 100, x=10
    pal16(bus, 0, 0x4444);
    ppu.renderLineNow(100);
    CHECK(ppu.fb()[100 * 240 + 10] == 0x1234, "mode 5: pixel from 16bpp VRAM");
    CHECK(ppu.fb()[100 * 240 + 160] == 0x4444, "mode 5: x>=160 -> backdrop");
}

// ------------------------------------------------------------- forced blank
static void test_forced_blank() {
    Bus bus; Ppu ppu(&bus); bus.attachPpu(&ppu);
    write16(bus, 0x04000000, 3 | 0x80, 0);           // mode 3 + forced blank
    vram16(bus, 0, 0x1234);
    ppu.renderLineNow(0);
    CHECK(ppu.fb()[0] == 0x7FFF, "forced blank: white line (RGB555 0x7FFF)");
    write16(bus, 0x04000000, 3, 0);                  // unblank
    ppu.renderLineNow(0);
    CHECK(ppu.fb()[0] == 0x1234, "blank off: normal rendering resumes");
}

// ------------------------------------------------------------- integration
// A full frame driven purely by Ppu::step() must equal the directly rendered
// line 0 (the stepped frame renders every visible line through renderLine).
static void test_integration() {
    Bus busA; Ppu ppuA(&busA); busA.attachPpu(&ppuA);
    setupMode0(busA);
    ppuA.step(Ppu::kFrameCycles);

    Bus busB; Ppu ppuB(&busB); busB.attachPpu(&ppuB);
    setupMode0(busB);
    ppuB.renderLineNow(0);

    CHECK(ppuA.line() == 0, "integration: frame ends on line 0");
    CHECK(ppuA.fb()[0] == ppuB.fb()[0], "integration: stepped frame == direct render");
    CHECK(ppuA.totalCycles() == Ppu::kFrameCycles, "integration: cycle counter exact");
}


// ------------------------------------------------------------- Step 07: windows
// Solid BG0 helper: every map cell -> tile 0 (all pixels idx 2) so BG0 fills
// the screen with palette colour 2; backdrop = palette colour 0.
static void setupSolidBg0(Bus& bus) {
    write16(bus, 0x04000000, 0x0100, 0);            // mode 0 | BG0 enable
    write16(bus, 0x04000008, 0x00 | (1 << 2), 0);   // BGCNT0: prio 0, char base 1, screen base 0
    for (int i = 0; i < 16; i++) vram16(bus, 0x4000 + i * 2, 0x2222);  // tile 0: all idx 2
    for (int i = 0; i < 1024; i++) vram16(bus, i * 2, 0);              // whole map -> tile 0
    pal16(bus, 2 * 2, 0x1234);                      // colour 2 = BG0 fill
    pal16(bus, 0,     0xABCD);                      // backdrop
}

static void test_windows() {
    Bus bus; Ppu ppu(&bus); bus.attachPpu(&ppu);
    setupSolidBg0(bus);
    // Baseline: windowing off -> BG0 everywhere.
    ppu.renderLineNow(0);
    CHECK(ppu.fb()[0] == 0x1234, "win: baseline BG0 solid");
    ppu.renderLineNow(100);
    CHECK(ppu.fb()[100 * 240 + 200] == 0x1234, "win: baseline BG0 solid (far pixel)");

    // WIN0 covering x[10,100), y[10,50).  WININ allows BG0 inside; WINOUT
    // (outside) disallows BG0 -> outside WIN0 shows the backdrop.
    write16(bus, 0x04000000, 0x0100 | (1 << 13), 0); // mode0 | BG0 | WIN0 enable
    write16(bus, 0x04000040, (10 << 8) | 100, 0);    // WIN0H: X1=10, X2=100
    write16(bus, 0x04000044, (10 << 8) | 50, 0);     // WIN0V: Y1=10, Y2=50
    write16(bus, 0x04000048, 0x0001, 0);             // WININ: BG0 allowed inside (bit 0)
    write16(bus, 0x0400004A, 0x0000, 0);             // WINOUT: no BG outside
    ppu.renderLineNow(20);                           // line inside WIN0 y-range
    CHECK(ppu.fb()[20 * 240 + 50] == 0x1234, "win: inside WIN0 BG0 visible");
    CHECK(ppu.fb()[20 * 240 + 150] == 0xABCD, "win: outside WIN0 (x) BG0 masked -> backdrop");
    ppu.renderLineNow(60);                           // line outside WIN0 y-range
    CHECK(ppu.fb()[60 * 240 + 50] == 0xABCD, "win: outside WIN0 (y) BG0 masked -> backdrop");

    // Half-open edges: right/bottom excluded.
    ppu.renderLineNow(20);
    CHECK(ppu.fb()[20 * 240 + 99] == 0x1234, "win: x=99 (X2-1) inside");
    CHECK(ppu.fb()[20 * 240 + 100] == 0xABCD, "win: x=100 (X2) outside (exclusive)");
    ppu.renderLineNow(49);
    CHECK(ppu.fb()[49 * 240 + 50] == 0x1234, "win: y=49 (Y2-1) inside");
    ppu.renderLineNow(50);
    CHECK(ppu.fb()[50 * 240 + 50] == 0xABCD, "win: y=50 (Y2) outside (exclusive)");

    // WIN0 beats WIN1 on overlap.  WIN1 x[50,200), y[10,50); WIN1 mask
    // disallows BG0, WIN0 mask allows it.
    write16(bus, 0x04000000, 0x0100 | (1 << 13) | (1 << 14), 0); // + WIN1 enable
    write16(bus, 0x04000042, (50 << 8) | 200, 0);    // WIN1H: X1=50, X2=200
    write16(bus, 0x04000046, (10 << 8) | 50, 0);     // WIN1V: Y1=10, Y2=50
    write16(bus, 0x04000048, 0x0001, 0);             // WININ: WIN0 BG0 on (bit0), WIN1 BG0 off (bits 8-11)
    ppu.renderLineNow(20);
    CHECK(ppu.fb()[20 * 240 + 60] == 0x1234, "win: WIN0 beats WIN1 on overlap (x=60 in both)");
    CHECK(ppu.fb()[20 * 240 + 150] == 0xABCD, "win: WIN1-only region (x=150) masks BG0");
}

// ------------------------------------------------------------- Step 07: color effects
static void test_color_effects() {
    Bus bus; Ppu ppu(&bus); bus.attachPpu(&ppu);
    setupSolidBg0(bus);
    pal16(bus, 2 * 2, 0x001F);                       // BG0 colour = pure red (R31 G0 B0)
    ppu.renderLineNow(0);
    CHECK(ppu.fb()[0] == 0x001F, "fx: baseline BG0 red");

    // Brightness increase (mode 2), 1st target BG0 (bit 0), EVY=16 -> white.
    write16(bus, 0x04000050, (2 << 6) | (1 << 0), 0); // BLDCNT: mode 2 | BG0 1st target
    write16(bus, 0x04000054, 16, 0);                   // BLDY: EVY=16
    ppu.renderLineNow(0);
    CHECK(ppu.fb()[0] == 0x7FFF, "fx: brighten EVY=16 -> white");

    // EVY=8 -> halfway: G,B rise to 15 (R stays 31) -> (31,15,15)=0x3DFF.
    write16(bus, 0x04000054, 8, 0);
    ppu.renderLineNow(0);
    CHECK(ppu.fb()[0] == 0x3DFF, "fx: brighten EVY=8 -> (31,15,15)");

    // EVY=0 -> unchanged.
    write16(bus, 0x04000054, 0, 0);
    ppu.renderLineNow(0);
    CHECK(ppu.fb()[0] == 0x001F, "fx: brighten EVY=0 -> unchanged");

    // Brightness decrease (mode 3), EVY=16 -> black.
    write16(bus, 0x04000050, (3 << 6) | (1 << 0), 0); // mode 3 | BG0
    write16(bus, 0x04000054, 16, 0);
    ppu.renderLineNow(0);
    CHECK(ppu.fb()[0] == 0x0000, "fx: darken EVY=16 -> black");

    // Mode 0 (off) -> no effect even with EVY=16.
    write16(bus, 0x04000050, 0x0000, 0);
    write16(bus, 0x04000054, 16, 0);
    ppu.renderLineNow(0);
    CHECK(ppu.fb()[0] == 0x001F, "fx: mode 0 -> no effect");

    // Wrong target (BG1, bit 1) -> BG0 unchanged.
    write16(bus, 0x04000050, (2 << 6) | (1 << 1), 0); // mode 2 | BG1 1st target
    write16(bus, 0x04000054, 16, 0);
    ppu.renderLineNow(0);
    CHECK(ppu.fb()[0] == 0x001F, "fx: target BG1 does not affect BG0");

    // Backdrop (BD, bit 5) brightness on a transparent BG.
    {
        Bus b2; Ppu p2(&b2); b2.attachPpu(&p2);
        write16(b2, 0x04000000, 0x0100, 0);           // mode 0 | BG0
        write16(b2, 0x04000008, 0x00 | (1 << 2), 0);   // BGCNT0 char base 1
        for (int i = 0; i < 16; i++) vram16(b2, 0x4000 + i * 2, 0x0000); // tile 0 transparent
        vram16(b2, 0, 0);                              // map -> transparent tile
        pal16(b2, 0, 0x001F);                           // backdrop = red
        p2.renderLineNow(0);
        CHECK(p2.fb()[0] == 0x001F, "fx: backdrop baseline red");
        write16(b2, 0x04000050, (2 << 6) | (1 << 5), 0); // mode 2 | BD 1st target
        write16(b2, 0x04000054, 16, 0);
        p2.renderLineNow(0);
        CHECK(p2.fb()[0] == 0x7FFF, "fx: backdrop brighten EVY=16 -> white");
    }

    // Window effect-bit gating: WIN0 effect bit OFF -> no fade inside;
    // WINOUT effect bit ON -> fade outside.
    {
        Bus b3; Ppu p3(&b3); b3.attachPpu(&p3);
        setupSolidBg0(b3);
        pal16(b3, 2 * 2, 0x001F);                       // BG0 red
        write16(b3, 0x04000000, 0x0100 | (1 << 13), 0); // BG0 | WIN0
        write16(b3, 0x04000040, (0 << 8) | 100, 0);     // WIN0H: X1=0, X2=100
        write16(b3, 0x04000044, (0 << 8) | 160, 0);     // WIN0V: Y1=0, Y2=160
        write16(b3, 0x04000048, 0x0001, 0);             // WININ: BG0 on, effect OFF (bit5=0)
        write16(b3, 0x0400004A, 0x0001 | (1 << 5), 0);  // WINOUT: BG0 on, effect ON (bit5=1)
        write16(b3, 0x04000050, (2 << 6) | (1 << 0), 0);// mode 2 | BG0 target
        write16(b3, 0x04000054, 16, 0);                 // EVY=16
        p3.renderLineNow(20);
        CHECK(p3.fb()[20 * 240 + 50] == 0x001F, "fx-gate: inside WIN0 (effect off) -> no fade");
        CHECK(p3.fb()[20 * 240 + 150] == 0x7FFF, "fx-gate: outside WIN0 (effect on) -> fade");
    }
}

int main() {
    test_timing();
    test_mode3();
    test_mode0();
    test_priority();
    test_objs();
    test_mode45();
    test_forced_blank();
    test_windows();
    test_color_effects();
    test_integration();
    std::printf("gba_ppu_tests: %d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
