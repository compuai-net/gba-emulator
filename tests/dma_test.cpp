// Step 06 acceptance tests: DMA engine (pulled forward from Step 09).
//
// Run via scripts/run-tests.sh (build/gba_dma_tests). Exit code = failures.
// Self-checking against GBATEK "DMA Transfer Channels": register decode
// (incl. the straddling 32-bit CNT_L/CNT_H write SpongeBob uses), immediate
// execution, VBlank/HBlank deferral + drain, repeat, IRQ-on-end, address
// modes.
#include "core/bus.hpp"
#include "core/dma.hpp"
#include <cstdio>
#include <cstdint>

static int g_checks = 0, g_failures = 0;
#define CHECK(cond, msg) do { g_checks++; if (!(cond)) { g_failures++; \
    std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, msg); } } while (0)

using namespace gba;

// DMA3 register block (channel 3 = the one SpongeBob's boot stub uses).
static const uint32_t SAD3  = 0x40000D4u;
static const uint32_t DAD3  = 0x40000D8u;
static const uint32_t CNTL3 = 0x40000DCu;
static const uint32_t CNTH3 = 0x40000DEu;

// CNT_H bits (GBATEK):
static const uint16_t H_REPEAT  = 0x0200;
static const uint16_t H_32BIT   = 0x0400;
static const uint16_t H_T_VBLANK= 0x1000;  // timing bits 12-13 = 01
static const uint16_t H_T_HBLANK= 0x2000;  // timing = 10
static const uint16_t H_T_SPECIAL= 0x3000;  // timing = 11 (sound FIFO)
static const uint16_t H_IRQ     = 0x4000;
static const uint16_t H_ENABLE  = 0x8000;

static void arm(Bus& bus, uint32_t src, uint32_t dst, uint32_t transfers, uint16_t cntH) {
    bus.write32(SAD3, src, 0);
    bus.write32(DAD3, dst, 0);
    bus.write16(CNTL3, (uint16_t)transfers, 0);   // GBATEK: CNT_L = unit count
    bus.write16(CNTH3, cntH, 0);
}

static void test_immediate_32() {
    Bus bus;
    for (int i = 0; i < 10; i++) bus.write32(0x02000000u + 4u * i, 0xDEAD0000u + i, 0);
    arm(bus, 0x02000000u, 0x03000000u, 10, H_ENABLE | H_32BIT);  // immediate, word
    bool ok = true;
    for (int i = 0; i < 10; i++)
        if (bus.read32(0x03000000u + 4u * i, 0) != 0xDEAD0000u + i) ok = false;
    CHECK(ok, "immediate 32-bit copy EWRAM->IWRAM");
    CHECK(bus.dma().channel(3).enabled() == false, "immediate: enable auto-clears");
}

static void test_spongebob_straddle() {
    // SpongeBob's boot stub writes CNT_L+CNT_H in ONE word store:
    //   0x40000DC <- 0x8400_00xx  (cntH=0x8400: 32-bit+enable, cntL=xx)
    Bus bus;
    for (int i = 0; i < 9; i++) bus.write32(0x02000000u + 4u * i, 0x11110000u + i, 0);
    bus.write32(SAD3, 0x02000000u, 0);
    bus.write32(DAD3, 0x03000000u, 0);
    bus.write32(CNTL3, 0x84000008u, 0);   // cntL=8 -> 8 transfers, cntH=0x8400
    bool ok = true;
    for (int i = 0; i < 8; i++)
        if (bus.read32(0x03000000u + 4u * i, 0) != 0x11110000u + i) ok = false;
    CHECK(ok, "straddling word write arms+runs 32-bit immediate");
    // Regression: exactly CNT_L units -- the 9th word must stay untouched
    // (CNT_L+1 overran OAM by one word in SpongeBob, clobbering sprite 0).
    CHECK(bus.read32(0x03000000u + 4u * 8, 0) == 0, "no extra unit past CNT_L");
    // Decode check: cntL=8 survived; CNT_H bit10 (32-bit) set. The enable bit
    // (15) auto-clears after the immediate transfer completes (GBATEK).
    CHECK(bus.dma().channel(3).cntL == 8 &&
          (bus.dma().channel(3).cntH & H_32BIT) != 0,
          "CNT_L/CNT_H decode from straddling write");
}

static void test_16bit() {
    Bus bus;
    for (int i = 0; i < 8; i++) bus.write16(0x02000000u + 2u * i, (uint16_t)(0x2200 + i), 0);
    arm(bus, 0x02000000u, 0x03000000u, 8, H_ENABLE);  // bit10 clear -> halfwords
    bool ok = true;
    for (int i = 0; i < 8; i++)
        if (bus.read16(0x03000000u + 2u * i, 0) != (uint16_t)(0x2200 + i)) ok = false;
    CHECK(ok, "16-bit immediate copy");
}

static void test_vblank_deferred_and_drain() {
    Bus bus;
    for (int i = 0; i < 4; i++) bus.write32(0x02000000u + 4u * i, 0x33330000u + i, 0);
    arm(bus, 0x02000000u, 0x03001000u, 4, H_ENABLE | H_32BIT | H_T_VBLANK);
    CHECK(bus.dma().channel(3).queued, "VBlank-timed: queued");
    // Raw IWRAM access (bus.read32 would drain -- that is the next check).
    const uint32_t* dstRaw = (const uint32_t*)(bus.iwram() + 0x1000);
    CHECK(dstRaw[0] == 0 && dstRaw[1] == 0, "VBlank-timed: dest untouched before event");
    // Drain: a CPU read of the destination range runs the transfer.
    CHECK(bus.read32(0x03001004u, 0) == 0x33330001u, "drain: dest read runs transfer");
    CHECK(!bus.dma().channel(3).queued, "drain: queued cleared");

    // Re-arm; this time the Ppu signal (not a drain) runs it.
    arm(bus, 0x02000000u, 0x03002000u, 4, H_ENABLE | H_32BIT | H_T_VBLANK);
    CHECK(bus.dma().channel(3).queued, "VBlank-timed: queued again");
    bus.dma().signalVBlank();
    bool ok = true;
    for (int i = 0; i < 4; i++)
        if (bus.read32(0x03002000u + 4u * i, 0) != 0x33330000u + i) ok = false;
    CHECK(ok, "signalVBlank runs deferred transfer");
}

static void test_hblank_deferred() {
    Bus bus;
    for (int i = 0; i < 4; i++) bus.write32(0x02000000u + 4u * i, 0x44440000u + i, 0);
    arm(bus, 0x02000000u, 0x03003000u, 4, H_ENABLE | H_32BIT | H_T_HBLANK);
    CHECK(bus.dma().channel(3).queued, "HBlank-timed: queued");
    bus.dma().signalHBlank();
    CHECK(bus.read32(0x03003000u, 0) == 0x44440000u, "signalHBlank runs deferred transfer");
    // VBlank signal must NOT run HBlank-timed channels.
    arm(bus, 0x02000000u, 0x03004000u, 4, H_ENABLE | H_32BIT | H_T_HBLANK);
    bus.dma().signalVBlank();
    CHECK(bus.dma().channel(3).queued, "VBlank signal leaves HBlank channel queued");
}

static void test_repeat() {
    Bus bus;
    for (int i = 0; i < 4; i++) bus.write32(0x02000000u + 4u * i, 0x55550000u + i, 0);
    arm(bus, 0x02000000u, 0x03005000u, 4, H_ENABLE | H_32BIT | H_T_VBLANK | H_REPEAT);
    bus.dma().signalVBlank();
    CHECK(bus.read32(0x03005000u, 0) == 0x55550000u, "repeat: first run");
    CHECK(bus.dma().channel(3).enabled(), "repeat: enable stays set");
    // Change the source, re-signal -> runs again with fresh data.
    bus.write32(0x02000000u, 0x66660000u, 0);
    bus.dma().signalVBlank();
    CHECK(bus.read32(0x03005000u, 0) == 0x66660000u, "repeat: re-runs on next VBlank");
}

static void test_irq_on_end() {
    Bus bus;
    for (int i = 0; i < 2; i++) bus.write32(0x02000000u + 4u * i, 0x77770000u + i, 0);
    arm(bus, 0x02000000u, 0x03006000u, 2, H_ENABLE | H_32BIT | H_IRQ);
    // Channel 3 -> IF bit 11 (GBATEK IE/IF table: DMA0..3 = bits 8..11).
    uint16_t iff = bus.read16(0x04000202u, 0);
    CHECK((iff & 0x0800u) != 0, "IRQ-on-end raises IF bit 8+ch");
    bus.write16(0x04000202u, 0x0800u, 0);  // write-1-to-clear
    CHECK((bus.read16(0x04000202u, 0) & 0x0800u) == 0, "IF bit clears");
}

static void test_addr_modes() {
    Bus bus;
    // Pattern word i lives at 0x02000000+4i with value 0x88880000+i.
    for (int i = 0; i < 5; i++) bus.write32(0x02000000u + 4u * i, 0x88880000u + i, 0);
    // src ctrl = 1 (decrement, CNT_H bits 7-8), dest fixed (bits 5-6 = 2).
    arm(bus, 0x02000010u, 0x03007000u, 4,
        H_ENABLE | H_32BIT | (uint16_t)(1 << 7) | (uint16_t)(2 << 5));
    // Reads src 0x10,0x0C,0x08,0x04 -> words 0x88880004,03,02,01; dest fixed
    // -> final value = last read = word at 0x04 = 0x88880001.
    CHECK(bus.read32(0x03007000u, 0) == 0x88880001u, "src-decrement + fixed dest");
}

// Step 09: special (sound-FIFO) timing -- queued, NOT run by VBlank/HBlank
// signals, run by triggerSpecial() (the run loop calls it when the APU FIFO
// drops below the refill threshold).
static void test_special_timing() {
    Bus bus;
    for (int i = 0; i < 4; i++) bus.write32(0x02000000u + 4u * i, 0x99990000u + i, 0);
    arm(bus, 0x02000000u, 0x03007100u, 4, H_ENABLE | H_32BIT | H_T_SPECIAL);
    CHECK(bus.dma().channel(3).timing() == 3, "timing bits 12-13 decode to 3 (special)");
    CHECK(bus.dma().channel(3).queued, "special-timed: queued");
    bus.dma().signalVBlank();
    CHECK(bus.dma().channel(3).queued, "VBlank signal leaves special channel queued");
    bus.dma().signalHBlank();
    CHECK(bus.dma().channel(3).queued, "HBlank signal leaves special channel queued");
    bus.dma().triggerSpecial();
    CHECK(bus.read32(0x03007100u, 0) == 0x99990000u, "triggerSpecial runs sound DMA");
    CHECK(!bus.dma().channel(3).queued, "special run de-queues (no repeat)");
}

// The EXACT sound-DMA control word from SpongeBob's trace (DMA1->FIFO_A and
// DMA2->FIFO_B, re-armed every frame): CNT_H=0xb640 = enable(15) + special
// timing(12-13=11) + repeat(9) + 32-bit(10) + src-increment(7-8=0) +
// dest-FIXED(5-6=2) -> every unit writes to the same FIFO port.
static void test_special_repeat_fixed_port() {
    Bus bus;
    for (int i = 0; i < 4; i++) bus.write32(0x02000000u + 4u * i, 0xAAAA0000u + i, 0);
    const uint16_t cntH = H_ENABLE | H_REPEAT | H_32BIT | H_T_SPECIAL | (uint16_t)(2 << 5);
    CHECK(cntH == 0xB640u, "control word matches SpongeBob's observed 0xb640");
    arm(bus, 0x02000000u, 0x03007200u, 4, cntH);
    bus.dma().triggerSpecial();
    // dest fixed: every unit writes to the SAME port address; the last unit
    // wins (a real FIFO accumulates via push -- IWRAM cannot).
    CHECK(bus.read32(0x03007200u, 0) == 0xAAAA0003u, "dest fixed: port gets last unit");
    CHECK(bus.dma().channel(3).enabled(), "repeat: enable stays set");
    CHECK(bus.dma().channel(3).queued, "repeat: re-armed for next trigger");
    // dest-FIXED: the value landing on the port is the LAST unit read
    // (src + 3*4), so change that word to prove the re-run picked up fresh data.
    bus.write32(0x02000000u + 12u, 0xBBBB0003u, 0);
    bus.dma().triggerSpecial();
    CHECK(bus.read32(0x03007200u, 0) == 0xBBBB0003u, "repeat: re-runs on next trigger");
}

// Step 10c regression: reads inside the DMA window must return LIVE register
// state.  runChannel clears the enable (busy) bit in the channel struct when
// a transfer completes; the MMIO registry copy is stale by construction (it
// only ever holds the last written bytes).  Games that poll "DMA done?" via
// CNT_H bit 15 -- and the Step 10c FIFO-stress ROM's poll loop in particular
// -- depend on observing the cleared busy bit through the Bus.
static void test_mmio_readback_live() {
    Bus bus;
    for (int i = 0; i < 4; i++) bus.write32(0x02000000u + 4u * i, 0x77770000u + i, 0);

    // 1. Immediate: runs on the 0->1 enable edge; read-back must show busy cleared.
    arm(bus, 0x02000000u, 0x03007300u, 4, H_ENABLE | H_32BIT);
    CHECK(bus.read32(0x03007300u, 0) == 0x77770000u, "readback: immediate copy landed");
    uint16_t h = bus.read16(CNTH3, 0);
    CHECK((h & H_ENABLE) == 0, "immediate: CNT_H read-back shows busy cleared");
    CHECK((h & H_32BIT) != 0, "immediate: CNT_H read-back keeps other bits");

    // 2. Special timing: queued -> triggerSpecial -> busy cleared on read-back.
    arm(bus, 0x02000000u, 0x03007400u, 4,
        H_ENABLE | H_32BIT | H_T_SPECIAL | (uint16_t)(2 << 5));
    h = bus.read16(CNTH3, 0);
    CHECK((h & H_ENABLE) != 0, "special: busy still set while queued");
    bus.dma().triggerSpecial();
    h = bus.read16(CNTH3, 0);
    CHECK((h & H_ENABLE) == 0, "special: CNT_H read-back shows busy cleared after run");
    CHECK((h & H_T_SPECIAL) == H_T_SPECIAL, "special: timing bits survive read-back");

    // 3. Repeat: enable stays set (re-armed) -- read-back must reflect that.
    arm(bus, 0x02000000u, 0x03007500u, 4, H_ENABLE | H_REPEAT | H_32BIT | H_T_SPECIAL);
    bus.dma().triggerSpecial();
    h = bus.read16(CNTH3, 0);
    CHECK((h & H_ENABLE) != 0, "repeat: busy stays set in read-back (re-armed)");

    // 4. SAD/DAD/CNT_L read back the programmed values (word/half/byte sizes).
    arm(bus, 0x02000100u, 0x03007600u, 9, H_ENABLE | H_32BIT | H_T_SPECIAL);
    CHECK(bus.read32(SAD3, 0) == 0x02000100u, "SAD read-back (word)");
    CHECK(bus.read32(DAD3, 0) == 0x03007600u, "DAD read-back (word)");
    CHECK(bus.read16(CNTL3, 0) == 9, "CNT_L read-back (half)");
    CHECK(bus.read8(CNTL3, 0) == 9, "CNT_L read-back (byte low)");
    CHECK(bus.read8(CNTL3 + 1, 0) == 0, "CNT_L read-back (byte high)");
    // CNT_H byte reads: the busy bit (15) lives in the high byte.
    CHECK((bus.read8(CNTH3 + 1, 0) & 0x80) != 0, "CNT_H high byte: busy set while queued");
    bus.dma().triggerSpecial();
    CHECK((bus.read8(CNTH3 + 1, 0) & 0x80) == 0, "CNT_H high byte: busy cleared after run");
}

int main() {
    test_immediate_32();
    test_spongebob_straddle();
    test_16bit();
    test_vblank_deferred_and_drain();
    test_hblank_deferred();
    test_repeat();
    test_irq_on_end();
    test_addr_modes();
    test_special_timing();
    test_special_repeat_fixed_port();
    test_mmio_readback_live();
    std::printf("dma_tests: %d checks, %d failures\n", g_checks, g_failures);
    return g_failures != 0;
}
