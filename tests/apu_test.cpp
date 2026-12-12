// Step 10 acceptance tests: APU sound FIFO + direct-sound playback.
//
// Run via scripts/run-tests.sh (build/gba_apu_tests). Exit code = failures.
// Self-checking: control-register echo, master-enable gating, FIFO push /
// level / reset / overflow, direct-sound consumption + A/B mixing, 32-bit
// FIFO write lane packing, and the DMA->FIFO->playback path that gates the
// commercial validation ROM (SpongeBob's software mixer feeds the FIFO).
#include "core/bus.hpp"
#include "core/apu.hpp"
#include <cstdio>
#include <cstdint>

static int g_checks = 0, g_failures = 0;
#define CHECK(cond, msg) do { g_checks++; if (!(cond)) { g_failures++; \
    std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, msg); } } while (0)

using namespace gba;

// Sound MMIO (GBATEK).
static const uint32_t CNT_L  = 0x4000080u;  // master volume / stereo
static const uint32_t CNT_H  = 0x4000082u;  // DMA A/B enable
static const uint32_t CNT_X  = 0x4000084u;  // bit 7 = master enable
static const uint32_t BIAS   = 0x4000086u;  // sound bias
static const uint32_t FIFO_A = 0x40000A0u;
static const uint32_t FIFO_B = 0x40000A4u;

// DMA channel 3 registers (the one SpongeBob's boot stub uses).
static const uint32_t SAD3  = 0x40000D4u;
static const uint32_t DAD3  = 0x40000D8u;
static const uint32_t CNTL3 = 0x40000DCu;
static const uint32_t CNTH3 = 0x40000DEu;

struct Harness { Bus bus; Apu apu{&bus}; Harness() { bus.attachApu(&apu); } };

static void test_master_off_silence() {
    Harness h;
    CHECK(!h.apu.masterEnabled(), "master disabled by default");
    CHECK(h.apu.sampleTick() == 0, "master-off: sampleTick is silent");
}

static void test_control_reg_echo() {
    Harness h;
    h.bus.write16(CNT_L, 0x1234, 0);
    h.bus.write16(CNT_H, 0x0A00, 0);
    h.bus.write16(CNT_X, 0x0080, 0);
    h.bus.write16(BIAS,  0x0200, 0);
    CHECK(h.bus.read16(CNT_L, 0) == 0x1234, "SOUNDCNT_L echo");
    CHECK(h.bus.read16(CNT_H, 0) == 0x0A00, "SOUNDCNT_H echo");
    CHECK(h.bus.read16(CNT_X, 0) == 0x0080, "SOUNDCNT_X echo");
    CHECK(h.bus.read16(BIAS,  0) == 0x0200, "SOUNDBIAS echo");
    CHECK(h.apu.masterEnabled(), "SOUNDCNT_X bit7 enables the master");
    // ch1 CNT slot stores + echoes.
    h.bus.write16(0x4000060u, 0x00FF, 0);
    CHECK(h.bus.read16(0x4000060u, 0) == 0x00FF, "SOUND1CNT_L echo");
    // FIFOs are write-only.
    CHECK(h.bus.read16(FIFO_A, 0) == 0, "FIFO_A reads as 0 (WO)");
}

static void test_fifo_push_level() {
    Harness h;
    h.bus.write16(CNT_X, 0x0080, 0);
    h.bus.write16(CNT_H, 0x0200, 0);   // bit 9 = DMA A enable LEFT (Step 09 fix)
    h.bus.write16(FIFO_A, 1000, 0);
    h.bus.write16(FIFO_A, -1000, 0);
    CHECK(h.apu.fifoLevel(0) == 2, "FIFO A level=2 after two pushes");
    CHECK(h.apu.fifoLevel(1) == 0, "FIFO B level=0");
    CHECK(h.apu.fifoLow(), "FIFO low at level 2 (< 8), DMA A enabled");
}

// Step 09 fix: fifoLow() must only consider the FIFOs whose SOUNDCNT_H
// DMA-enable bits are set.  A game streaming only FIFO A must not have
// triggerSpecial() re-fired every run-loop iteration because the never-fed
// FIFO B reads level 0 forever.
static void test_fifo_low_gating() {
    Harness h;
    h.bus.write16(CNT_X, 0x0080, 0);           // master on
    for (int i = 0; i < 16; i++) h.bus.write16(FIFO_B, 100 + i, 0);  // B full
    CHECK(!h.apu.fifoLow(), "no DMA-enable bits: fifoLow false (empty A ignored)");
    h.bus.write16(CNT_H, 0x0200, 0);           // bit 9 = DMA A enable LEFT
    CHECK(h.apu.fifoLow(), "A enabled + A empty -> low (B full irrelevant)");
    h.bus.write16(CNT_H, 0x1000, 0);           // bit 12 = DMA B enable RIGHT
    CHECK(!h.apu.fifoLow(), "B enabled + B full -> not low (A empty irrelevant)");
    h.bus.write16(CNT_H, 0x0100, 0);           // bit 8 = DMA A enable RIGHT
    CHECK(h.apu.fifoLow(), "A-RIGHT enable also counts");
    h.bus.write16(CNT_H, 0x2000, 0);           // bit 13 = DMA B enable LEFT
    CHECK(!h.apu.fifoLow(), "B-LEFT enable also counts (B still full)");
    h.bus.write16(CNT_H, 0x0000, 0);
    CHECK(!h.apu.fifoLow(), "enable bits cleared: fifoLow false again");
}

// GBATEK SOUNDCNT_H bits 11/15 (W?): FIFO A/B reset -- modelled as rising-edge
// pulses so a game holding the bit high (SpongeBob: 0xda06) does not block
// the FIFO forever.
static void test_sndcnth_fifo_reset_pulse() {
    Harness h;
    h.bus.write16(CNT_X, 0x0080, 0);
    h.bus.write16(CNT_H, 0x0800, 0);           // bit 11 rising edge (A empty)
    h.bus.write16(FIFO_A, 111, 0);
    h.bus.write16(FIFO_A, 222, 0);
    CHECK(h.apu.fifoLevel(0) == 2, "pushed 2 samples into A");
    h.bus.write16(CNT_H, 0x0000, 0);           // bit falls
    h.bus.write16(CNT_H, 0x0800, 0);           // rising edge -> reset A
    CHECK(h.apu.fifoLevel(0) == 0, "bit-11 rising edge resets FIFO A");
    h.bus.write16(FIFO_A, 333, 0);
    h.bus.write16(CNT_H, 0x0800, 0);           // same value: NO edge
    CHECK(h.apu.fifoLevel(0) == 1, "bit held high: no repeated reset");
    h.bus.write16(FIFO_B, 444, 0);
    h.bus.write16(CNT_H, 0x8000, 0);           // bit 15 rising edge -> reset B
    CHECK(h.apu.fifoLevel(1) == 0, "bit-15 rising edge resets FIFO B");
}

static void test_playback_and_consume() {
    Harness h;
    h.bus.write16(CNT_X, 0x0080, 0);
    h.bus.write16(FIFO_A, 1234, 0);
    h.bus.write16(FIFO_A, 5678, 0);
    CHECK(h.apu.sampleTick() == 1234, "sampleTick emits FIFO A sample 0");
    CHECK(h.apu.fifoLevel(0) == 1, "FIFO A consumed one");
    CHECK(h.apu.sampleTick() == 5678, "sampleTick emits FIFO A sample 1");
    CHECK(h.apu.sampleTick() == 0, "empty FIFO -> silence");
}

static void test_fifo_ab_mix() {
    Harness h;
    h.bus.write16(CNT_X, 0x0080, 0);
    h.bus.write16(FIFO_A, 100, 0);
    h.bus.write16(FIFO_B,  50, 0);
    CHECK(h.apu.sampleTick() == 150, "FIFO A + B samples are summed");
}

static void test_master_off_resets_fifo() {
    Harness h;
    h.bus.write16(CNT_X, 0x0080, 0);
    h.bus.write16(FIFO_A, 999, 0);
    CHECK(h.apu.fifoLevel(0) == 1, "FIFO holds the sample");
    h.bus.write16(CNT_X, 0x0000, 0);   // master off -> FIFO reset
    CHECK(h.apu.fifoLevel(0) == 0, "master-off resets the FIFO");
    CHECK(h.apu.sampleTick() == 0, "master-off is silent");
}

static void test_fifo_overflow_caps() {
    Harness h;
    h.bus.write16(CNT_X, 0x0080, 0);
    for (int i = 0; i < 20; i++) h.bus.write16(FIFO_A, (uint16_t)i, 0);
    CHECK(h.apu.fifoLevel(0) == 16, "FIFO caps at 16 (drops when full)");
}

static void test_fifo_write32_two_samples() {
    Harness h;
    h.bus.write16(CNT_X, 0x0080, 0);
    h.bus.write32(FIFO_A, 0x006400C8u, 0);   // low=0x00C8=200, high=0x0064=100
    CHECK(h.apu.fifoLevel(0) == 2, "32-bit FIFO write pushes two samples");
    CHECK(h.apu.sampleTick() == 200, "32-bit write: low lane first");
    CHECK(h.apu.sampleTick() == 100, "32-bit write: high lane second");
}

static void test_dma_to_fifo_playback() {
    // The SpongeBob path: software-mixed samples in EWRAM -> DMA3 (16-bit,
    // immediate) -> FIFO_A -> direct-sound playback.
    Harness h;
    for (int i = 0; i < 4; i++)
        h.bus.write16(0x02000000u + 2u * i, (uint16_t)(100 + i), 0);
    h.bus.write16(CNT_X, 0x0080, 0);                 // master on
    h.bus.write32(SAD3, 0x02000000u, 0);             // source: EWRAM
    h.bus.write32(DAD3, FIFO_A, 0);                  // dest:   FIFO_A
    h.bus.write16(CNTL3, 3, 0);                      // 4 transfers
    // enable, 16-bit, immediate, DEST-FIXED (CNT_H bits 5-6 = 2) so every
    // transfer hits the FIFO push port 0x4000630 (sound-FIFO DMA convention;
    // increment mode would scatter samples across 0x630/632/634/636).
    h.bus.write16(CNTH3, 0x8000 | (2u << 5), 0);
    CHECK(h.apu.fifoLevel(0) == 4, "DMA wrote 4 samples into FIFO_A");
    CHECK(h.apu.sampleTick() == 100, "DMA->FIFO->playback: first sample");
    CHECK(h.apu.fifoLevel(0) == 3, "one sample consumed by playback");
}

int main() {
    test_master_off_silence();
    test_control_reg_echo();
    test_fifo_push_level();
    test_fifo_low_gating();
    test_sndcnth_fifo_reset_pulse();
    test_playback_and_consume();
    test_fifo_ab_mix();
    test_master_off_resets_fifo();
    test_fifo_overflow_caps();
    test_fifo_write32_two_samples();
    test_dma_to_fifo_playback();
    std::printf("apu_tests: %d checks, %d failures\n", g_checks, g_failures);
    return g_failures != 0;
}
