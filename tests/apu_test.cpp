// Step 10 acceptance tests: APU sound FIFO (GBATEK: 32-byte rings of signed
// 8-bit samples) + timer-driven replay + direct-sound mixing.
//
// Run via scripts/run-tests.sh (build/gba_apu_tests). Exit code = failures.
// Self-checking: control-register echo (incl. SOUNDBIAS @ 0x4000088),
// master-enable gating (FIFO + PSG-register reset), FIFO byte push order,
// 32-byte capacity, timer-overflow-driven consumption (SOUNDCNT_H select +
// enable bits), the Bus<->Timers<->APU wiring, refill threshold (<= 16
// bytes), FIFO A/B mixing at the GBATEK relative-level domain, and the
// DMA->FIFO->playback path that gates the commercial validation ROM
// (SpongeBob streams packed 8-bit samples, e.g. 0xfcfcfcfc = 4x -4).
#include "core/bus.hpp"
#include "core/apu.hpp"
#include <cstdio>
#include <cstdint>
#include <array>

static int g_checks = 0, g_failures = 0;
#define CHECK(cond, msg) do { g_checks++; if (!(cond)) { g_failures++; \
    std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, msg); } } while (0)

using namespace gba;

// Sound MMIO (GBATEK).
static const uint32_t CNT_L  = 0x4000080u;  // PSG master volume / stereo enable
static const uint32_t CNT_H  = 0x4000082u;  // FIFO volume/enable/timer/reset
static const uint32_t CNT_X  = 0x4000084u;  // bit 7 = master enable
static const uint32_t BIAS   = 0x4000088u;  // sound bias (GBATEK: 0x88)
static const uint32_t FIFO_A = 0x40000A0u;
static const uint32_t FIFO_B = 0x40000A4u;

// SOUNDCNT_H bits used by these tests.
static const uint16_t H_A_VOL100 = 0x0004;  // bit 2:  DMA A volume 100%
static const uint16_t H_B_VOL100 = 0x0008;  // bit 3:  DMA B volume 100%
static const uint16_t H_A_EN_R   = 0x0100;  // bit 8:  A enable RIGHT
static const uint16_t H_A_EN_L   = 0x0200;  // bit 9:  A enable LEFT
static const uint16_t H_A_TM1    = 0x0400;  // bit 10: A timer select TM1
static const uint16_t H_A_RST    = 0x0800;  // bit 11: A FIFO reset (edge)
static const uint16_t H_B_EN_R   = 0x1000;  // bit 12: B enable RIGHT
static const uint16_t H_B_EN_L   = 0x2000;  // bit 13: B enable LEFT
static const uint16_t H_B_TM1    = 0x4000;  // bit 14: B timer select TM1
static const uint16_t H_B_RST    = 0x8000;  // bit 15: B FIFO reset (edge)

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
    CHECK(h.bus.read16(BIAS, 0) == 0x0200, "SOUNDBIAS echo @ 0x4000088");
    CHECK(h.apu.masterEnabled(), "SOUNDCNT_X bit7 enables the master");
    // ch1 CNT slot stores + echoes.
    h.bus.write16(0x4000060u, 0x00FF, 0);
    CHECK(h.bus.read16(0x4000060u, 0) == 0x00FF, "SOUND1CNT_L echo");
    // FIFOs are write-only.
    CHECK(h.bus.read16(FIFO_A, 0) == 0, "FIFO_A reads as 0 (WO)");
}

// GBATEK: FIFO samples are signed 8-bit; a write pushes its bytes
// low-to-high ("Data 0 ... least significant byte ... replayed first").
// Verified against SpongeBob's packed 8-bit DMA stream.
static void test_fifo_byte_order() {
    Harness h;
    h.bus.write16(CNT_X, 0x0080, 0);              // master on
    h.bus.write16(CNT_H, H_A_TM1, 0);             // A -> TM1 (not enabled yet)
    h.bus.write32(FIFO_A, 0x08060402u, 0);        // bytes 02,04,06,08 (LSB first)
    CHECK(h.apu.fifoLevel(0) == 4, "32-bit FIFO write pushes 4 BYTES");
    h.bus.write16(CNT_H, H_A_TM1 | H_A_EN_R, 0);  // + A enable RIGHT
    h.apu.onTimerOverflow(1);                     // TM1 overflow pops one byte
    CHECK(h.apu.fifoCur(0) == 0x02, "replay order: LSB (0x02) first");
    h.apu.onTimerOverflow(1);
    CHECK(h.apu.fifoCur(0) == 0x04, "then 0x04");
    h.apu.onTimerOverflow(1);
    CHECK(h.apu.fifoCur(0) == 0x06, "then 0x06");
    h.apu.onTimerOverflow(1);
    CHECK(h.apu.fifoCur(0) == 0x08, "then 0x08 (MSB)");
    // 16-bit write: low byte first; signed interpretation.
    h.bus.write16(FIFO_A, 0x019C, 0);             // bytes 0x9C (-100), 0x01
    h.apu.onTimerOverflow(1);
    CHECK(h.apu.fifoCur(0) == -100, "16-bit write: low byte (0x9C = -100) first");
    h.apu.onTimerOverflow(1);
    CHECK(h.apu.fifoCur(0) == 1, "16-bit write: high byte (0x01) second");
}

static void test_fifo_push_level() {
    Harness h;
    h.bus.write16(CNT_X, 0x0080, 0);
    h.bus.write16(CNT_H, H_A_EN_L, 0);   // bit 9 = DMA A enable LEFT
    h.bus.write8(FIFO_A, 100, 0);
    h.bus.write8(FIFO_A, 156, 0);        // -100
    CHECK(h.apu.fifoLevel(0) == 2, "FIFO A level=2 bytes after two 8-bit pushes");
    CHECK(h.apu.fifoLevel(1) == 0, "FIFO B level=0");
    CHECK(h.apu.fifoLow(), "FIFO low at level 2 (<= 16 bytes), DMA A enabled");
}

// Step 09 fix: fifoLow() must only consider the FIFOs whose SOUNDCNT_H
// DMA-enable bits are set.  A game streaming only FIFO B must not have
// triggerSpecial() re-fired every run-loop iteration because the never-fed
// FIFO A reads level 0 forever.
static void test_fifo_low_gating() {
    Harness h;
    h.bus.write16(CNT_X, 0x0080, 0);           // master on
    for (int i = 0; i < 16; i++) h.bus.write16(FIFO_B, 100 + i, 0);  // B full (32 B)
    CHECK(!h.apu.fifoLow(), "no DMA-enable bits: fifoLow false (empty A ignored)");
    h.bus.write16(CNT_H, H_A_EN_L, 0);         // bit 9 = DMA A enable LEFT
    CHECK(h.apu.fifoLow(), "A enabled + A empty -> low (B full irrelevant)");
    h.bus.write16(CNT_H, H_B_EN_R, 0);         // bit 12 = DMA B enable RIGHT
    CHECK(!h.apu.fifoLow(), "B enabled + B full (32 B > 16) -> not low");
    h.bus.write16(CNT_H, H_A_EN_R, 0);         // bit 8 = DMA A enable RIGHT
    CHECK(h.apu.fifoLow(), "A-RIGHT enable also counts");
    h.bus.write16(CNT_H, H_B_EN_L, 0);         // bit 13 = DMA B enable LEFT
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
    h.bus.write16(CNT_H, H_A_RST, 0);           // bit 11 rising edge (A empty)
    h.bus.write8(FIFO_A, 111, 0);
    h.bus.write8(FIFO_A, 222, 0);
    CHECK(h.apu.fifoLevel(0) == 2, "pushed 2 bytes into A");
    h.bus.write16(CNT_H, 0x0000, 0);            // bit falls
    h.bus.write16(CNT_H, H_A_RST, 0);           // rising edge -> reset A
    CHECK(h.apu.fifoLevel(0) == 0, "bit-11 rising edge resets FIFO A");
    h.bus.write8(FIFO_A, 0x4D, 0);
    h.bus.write16(CNT_H, H_A_RST, 0);           // same value: NO edge
    CHECK(h.apu.fifoLevel(0) == 1, "bit held high: no repeated reset");
    h.bus.write8(FIFO_B, 0xBC, 0);
    h.bus.write16(CNT_H, H_B_RST, 0);           // bit 15 rising edge -> reset B
    CHECK(h.apu.fifoLevel(1) == 0, "bit-15 rising edge resets FIFO B");
}

// GBATEK "DMA-Sound Playback Procedure": each overflow of the FIFO's selected
// sound timer moves ONE 8-bit sample.  The Bus feeds this via
// soundTimerOverflow(); here the APU is called directly.
static void test_timer_driven_consumption() {
    Harness h;
    h.bus.write16(CNT_X, 0x0080, 0);            // master on
    h.bus.write16(CNT_H, H_A_TM1, 0);           // A selects TM1, NOT enabled
    h.bus.write8(FIFO_A, 0x41, 0);              // 'A' = +65
    h.apu.onTimerOverflow(0);                   // TM0 overflow: A selects TM1
    CHECK(h.apu.fifoLevel(0) == 1, "TM0 overflow: A (selects TM1) untouched");
    h.bus.write16(CNT_H, H_A_TM1 | H_A_EN_R, 0);  // + A enable
    h.apu.onTimerOverflow(1);                   // TM1 overflow -> pops one byte
    CHECK(h.apu.fifoLevel(0) == 0, "TM1 overflow + A enabled: byte consumed");
    CHECK(h.apu.fifoCur(0) == 0x41, "latched 0x41");
    // FIFO B on TM0 (bit 14 = 0), disabled -> untouched by a TM0 overflow.
    h.bus.write16(CNT_H, 0x0000, 0);
    h.bus.write8(FIFO_B, 0x5F, 0);              // '_' = +95
    h.apu.onTimerOverflow(0);
    CHECK(h.apu.fifoLevel(1) == 1, "disabled B: timer overflow does not consume");
    h.bus.write16(CNT_H, H_B_EN_R, 0);          // B enable RIGHT (timer still TM0)
    h.apu.onTimerOverflow(0);
    CHECK(h.apu.fifoLevel(1) == 0, "B enabled + TM0 select: TM0 overflow consumes");
    CHECK(h.apu.fifoCur(1) == 0x5F, "B latched 0x5F");
    // Master off -> FIFOs reset, no consumption.
    h.bus.write8(FIFO_A, 0x7F, 0);
    h.bus.write16(CNT_X, 0x0000, 0);
    CHECK(h.apu.fifoLevel(0) == 0, "master-off resets FIFO A");
    // Re-enable: consumption works again (no stale state).
    h.bus.write16(CNT_X, 0x0080, 0);
    h.bus.write16(CNT_H, H_A_TM1 | H_A_EN_R, 0);
    h.bus.write8(FIFO_A, 0x7F, 0);
    h.apu.onTimerOverflow(1);
    CHECK(h.apu.fifoCur(0) == 0x7F, "consumption works after master re-enable");
}

// Integration: a running TM1 (reload 0xfffe, F/256 -> overflow every 512
// cycles, the SpongeBob sound rate) must drive FIFO_A consumption through
// Bus::stepTimers -> Bus::soundTimerOverflow -> Apu::onTimerOverflow.
static void test_timer_block_drives_fifo() {
    Harness h;
    h.bus.write16(CNT_X, 0x0080, 0);
    h.bus.write16(CNT_H, H_A_TM1 | H_A_EN_R, 0);   // A on TM1
    h.bus.write8(FIFO_A, 0x41, 0);
    // TM1: reload 0xfffe, prescaler F/256, enable (TMxH = 0x82).
    h.bus.write32(0x4000104u, 0x0082FFFEu, 0);     // TM1L=0xfffe, TM1H=0x82
    // 600 cycles / 256 = 2 ticks: counter 0xfffe -> 0xffff -> 0x0000 = 1 overflow.
    h.bus.stepTimers(600);
    CHECK(h.apu.fifoLevel(0) == 0, "TM1 overflow popped one byte via Bus");
    CHECK(h.apu.fifoCur(0) == 0x41, "Bus-driven replay latched 0x41");
}

// Mixer (GBATEK "Max Output Levels"): FIFO samples x4 -> +/-512 full-range
// domain; the sum is mapped onto 16-bit (x32768/1536).  A=+127 @100%:
// 127*4 = 508 -> 508*32768/1536 = 10837.
static void test_playback_mix_level() {
    Harness h;
    h.bus.write16(CNT_X, 0x0080, 0);
    h.bus.write16(CNT_H, H_A_TM1 | H_A_EN_R | H_A_VOL100, 0);
    h.bus.write8(FIFO_A, 0x7F, 0);              // +127
    h.apu.onTimerOverflow(1);
    CHECK(h.apu.fifoCur(0) == 127, "latched +127");
    CHECK(h.apu.sampleTick() == 10837, "FIFO-only full-scale: 508/1536 -> 10837");
    h.bus.write8(FIFO_A, 0x80, 0);              // -128
    h.apu.onTimerOverflow(1);
    CHECK(h.apu.sampleTick() == -10922, "FIFO-only negative full-scale: -512 -> -10922");
    // 50% volume (bit 2 clear): x2 gain -> -128*2 = -256 -> -5461.
    h.bus.write16(CNT_H, H_A_TM1 | H_A_EN_R, 0);   // A volume 50%
    h.bus.write8(FIFO_A, 0x80, 0);
    h.apu.onTimerOverflow(1);
    CHECK(h.apu.sampleTick() == -5461, "FIFO A at 50% volume: -256 -> -5461");
}

// A @100% (x4) + B @50% (x2): 64*4 + (-64)*2 = 128 -> 128*32768/1536 = 2730.
static void test_fifo_ab_mix() {
    Harness h;
    h.bus.write16(CNT_X, 0x0080, 0);
    // A: timer TM0 (bit10=0), enable R, 100%  |  B: timer TM1 (bit14=1), enable R, 50%
    h.bus.write16(CNT_H, H_B_TM1 | H_B_EN_R | H_A_EN_R | H_A_VOL100, 0);
    h.bus.write8(FIFO_A, 0x40, 0);              // +64
    h.bus.write8(FIFO_B, 0xC0, 0);              // -64
    h.apu.onTimerOverflow(0);                   // A consumed (TM0)
    h.apu.onTimerOverflow(1);                   // B consumed (TM1)
    CHECK(h.apu.fifoCur(0) == 64, "A latched +64");
    CHECK(h.apu.fifoCur(1) == -64, "B latched -64");
    CHECK(h.apu.sampleTick() == 2730, "A(+256) + B(-128) = 128 -> 2730");
}

static void test_master_off_resets_fifo() {
    Harness h;
    h.bus.write16(CNT_X, 0x0080, 0);
    h.bus.write8(FIFO_A, 99, 0);
    CHECK(h.apu.fifoLevel(0) == 1, "FIFO holds the byte");
    h.bus.write16(CNT_X, 0x0000, 0);   // master off -> FIFO reset
    CHECK(h.apu.fifoLevel(0) == 0, "master-off resets the FIFO");
    CHECK(h.apu.sampleTick() == 0, "master-off is silent");
}

// GBATEK: while the master enable is cleared, "all PSG registers at
// 4000060h..4000081h are reset to zero".
static void test_master_off_resets_psg_regs() {
    Harness h;
    h.bus.write16(CNT_X, 0x0080, 0);
    h.bus.write16(0x4000060u, 0x00FF, 0);
    h.bus.write16(0x4000064u, 0xABCD, 0);
    CHECK(h.bus.read16(0x4000060u, 0) == 0x00FF, "PSG reg stored while on");
    h.bus.write16(CNT_X, 0x0000, 0);
    CHECK(h.bus.read16(0x4000060u, 0) == 0, "master-off resets PSG regs (0x60)");
    CHECK(h.bus.read16(0x4000064u, 0) == 0, "master-off resets PSG regs (0x64)");
}

static void test_fifo_overflow_caps() {
    Harness h;
    h.bus.write16(CNT_X, 0x0080, 0);
    for (int i = 0; i < 20; i++) h.bus.write16(FIFO_A, (uint16_t)i, 0);
    CHECK(h.apu.fifoLevel(0) == 32, "FIFO caps at 32 bytes (drops when full)");
}

// The SpongeBob path: software-mixed packed 8-bit samples in EWRAM -> DMA
// (16-bit units here; the real cart uses 32-bit words = 4 samples each) ->
// FIFO_A -> timer-driven replay.
static void test_dma_to_fifo_playback() {
    Harness h;
    for (int i = 0; i < 4; i++)
        h.bus.write16(0x02000000u + 2u * i, (uint16_t)(100 + i), 0);
    h.bus.write16(CNT_X, 0x0080, 0);                 // master on
    h.bus.write32(SAD3, 0x02000000u, 0);             // source: EWRAM
    h.bus.write32(DAD3, FIFO_A, 0);                  // dest:   FIFO_A
    h.bus.write16(CNTL3, 3, 0);                      // 4 transfers
    // enable, 16-bit, immediate, DEST-FIXED (CNT_H bits 5-6 = 2) so every
    // transfer hits the FIFO push port (increment mode would scatter samples
    // across the FIFO_A/B register pair).
    h.bus.write16(CNTH3, 0x8000 | (2u << 5), 0);
    CHECK(h.apu.fifoLevel(0) == 8, "4 x 16-bit DMA transfers -> 8 bytes into FIFO_A");
    // replay: A on TM1 + enable; first byte = 100 (low byte of the first word)
    h.bus.write16(CNT_H, H_A_TM1 | H_A_EN_R, 0);
    h.apu.onTimerOverflow(1);
    CHECK(h.apu.fifoCur(0) == 100, "first DMA byte (100) replayed");
    CHECK(h.apu.fifoLevel(0) == 7, "one byte consumed");
}


// ============================ Step 10b: PSG channels =======================
// GBATEK "GBA Sound Channel 1-4".  Mixer domain: each PSG channel spans
// +/-80h of the +/-600h sum -> level 15 @ 100% PSG vol @ master vol 7 maps to
// 128*32768/1536 = 2730 in the 16-bit WAV domain.

static const uint32_t CH1_L = 0x4000060u, CH1_H = 0x4000062u, CH1_X = 0x4000064u;
static const uint32_t CH2_L = 0x4000068u, CH2_X = 0x400006Cu;
static const uint32_t CH3_L = 0x4000070u, CH3_H = 0x4000072u, CH3_X = 0x4000074u;
static const uint32_t CH4_L = 0x4000078u, CH4_X = 0x400007Cu;
static const uint32_t WAVE0  = 0x4000090u;

// Master on + PSG 100% volume (SOUNDCNT_H bits 0-1 = 2) + the given
// SOUNDCNT_L (master volume / pan).
static void psgSetup(Harness& h, uint16_t cntL) {
    h.bus.write16(CNT_X, 0x0080, 0);   // master on
    h.bus.write16(CNT_L, cntL, 0);
    h.bus.write16(CNT_H, 0x0002, 0);   // PSG volume 100%
}

// CH1: 50% duty, initial volume 15, no envelope/length.  CNT_H = (15<<12)|
// (2<<6)|0 = 0xF080.
static void ch1Setup50(Harness& h, uint16_t freqIdx) {
    h.bus.write16(CH1_L, 0, 0);                          // sweep off
    h.bus.write16(CH1_H, 0xF080, 0);                     // duty 50%, init vol 15
    h.bus.write16(CH1_X, freqIdx, 0);                    // start (lenient model)
}

// CH1 tone: freq index 1024 -> 131072/(2048-1024) = 128 Hz -> 375 ticks per
// period at 48 kHz.  Over 3750 ticks (10 periods) the 50%-duty square must
// toggle ~10 times and sit high ~50% of the time, at exactly 2730 when high.
static void test_psg_ch1_tone_duty() {
    Harness h;
    psgSetup(h, (7 << 4) | (1 << 12));   // master vol L=7, CH1 enabled LEFT
    ch1Setup50(h, 1024);
    int highs = 0, edges = 0;
    int prev = -1;
    for (int i = 0; i < 3750; i++) {
        int v = h.apu.sampleTick();
        CHECK(v == 0 || v == 2730, "CH1 50% duty @ vol 15: output is 0 or 2730");
        if (v == 2730) { highs++; if (prev == 0) edges++; }
        prev = v;
    }
    CHECK(highs > 3750 * 4 / 10 && highs < 3750 * 6 / 10,
          "CH1 128 Hz 50% duty: ~50% high (got a fraction of 3750 ticks)");
    CHECK(edges >= 8 && edges <= 12, "CH1 128 Hz: ~10 rising edges in 3750 ticks");
}

// Duty 25% (CNT_H duty field = 1): high window = 2/8 of the phase.
static void test_psg_ch1_duty_25() {
    Harness h;
    psgSetup(h, (7 << 4) | (1 << 12));
    h.bus.write16(CH1_L, 0, 0);
    h.bus.write16(CH1_H, (15 << 12) | (1 << 6), 0);   // duty 25%, init vol 15
    h.bus.write16(CH1_X, 1024, 0);
    int highs = 0;
    for (int i = 0; i < 3750; i++)
        if (h.apu.sampleTick() == 2730) highs++;
    CHECK(highs > 3750 / 8 && highs < 3750 * 2 / 5,
          "CH1 25% duty: high fraction ~25% of 3750 ticks");
}

// CH2 tone: freq index 512 -> 131072/1536 = 85.33 Hz -> ~562 ticks/period.
static void test_psg_ch2_tone() {
    Harness h;
    psgSetup(h, (7 << 4) | (2 << 12));   // CH2 enabled LEFT (bit 13)
    h.bus.write16(CH2_L, (15 << 12) | (2 << 6), 0);   // duty 50%, init vol 15
    h.bus.write16(CH2_X, 512, 0);
    int highs = 0, edges = 0, prev = -1;
    for (int i = 0; i < 5625; i++) {   // ~10 periods
        int v = h.apu.sampleTick();
        CHECK(v == 0 || v == 2730, "CH2: output is 0 or 2730");
        if (v == 2730) { highs++; if (prev == 0) edges++; }
        prev = v;
    }
    CHECK(highs > 5625 * 4 / 10 && highs < 5625 * 6 / 10, "CH2 85 Hz: ~50% high");
    CHECK(edges >= 8 && edges <= 12, "CH2: ~10 rising edges in 5625 ticks");
}

// Envelope (GBATEK NRx2): step time n/64 s, direction 0=decrease.  Period 1
// -> 64 steps/s -> a step every ~750 ticks; initial volume 15 reaches 0 after
// 15 steps (~11.3k ticks) and the channel then falls silent.
static void test_psg_envelope_down() {
    Harness h;
    psgSetup(h, (7 << 4) | (1 << 12));
    h.bus.write16(CH1_L, 0, 0);
    // CNT_H: init vol 15, envelope period 1, direction bit 11 = 0 (GBATEK:
    // 0=Decrease), duty 50%
    h.bus.write16(CH1_H, (15 << 12) | (1 << 8) | (2 << 6), 0);
    h.bus.write16(CH1_X, 1024, 0);
    CHECK(h.apu.sampleTick() == 2730, "envelope start: first tick high at vol 15");
    for (int i = 0; i < 12500; i++) h.apu.sampleTick();
    bool anySound = false;
    for (int i = 0; i < 1000; i++)
        if (h.apu.sampleTick() != 0) anySound = true;
    CHECK(!anySound, "envelope (period 1, decrease, init 15) reaches silence");
}

// Length counter (GBATEK: CH1 units of (64-n)/256 s, active when the NR14
// length flag is set).  Length 0 -> target 64 -> 64/256 s = 12000 ticks; the
// ON flag (SOUNDCNT_X bit 0) clears when the length expires.
static void test_psg_length_expiry() {
    Harness h;
    psgSetup(h, (7 << 4) | (1 << 12));
    h.bus.write16(CH1_L, 0, 0);
    h.bus.write16(CH1_H, (15 << 12) | (2 << 6), 0);   // duty 50%, vol 15, len 0
    h.bus.write16(CH1_X, 0x4000 | 1024, 0);           // length flag + freq
    CHECK((h.bus.read16(CNT_X, 0) & 1) != 0, "CH1 ON flag set while playing");
    bool anySound = false;
    for (int i = 0; i < 100; i++)
        if (h.apu.sampleTick() != 0) anySound = true;
    CHECK(anySound, "CH1 sounds before length expiry");
    for (int i = 0; i < 12100; i++) h.apu.sampleTick();
    bool anyAfter = false;
    for (int i = 0; i < 200; i++)
        if (h.apu.sampleTick() != 0) anyAfter = true;
    CHECK(!anyAfter, "CH1 silent after length expiry (64/256 s)");
    CHECK((h.bus.read16(CNT_X, 0) & 1) == 0, "CH1 ON flag cleared by length expiry");
}

// Frequency sweep (GBATEK NR10): X(t) = X(t-1) - X(t-1)/2^n every time x
// 7.8 ms.  Time 1, shift 3, decrease: ~10 halvings in 3745 ticks.
static void test_psg_ch1_sweep() {
    Harness h;
    psgSetup(h, (7 << 4) | (1 << 12));
    // NR10: bits 0-2 = shift count (3), bit 3 = direction (1=decrease),
    // bits 4-6 = sweep time (1 -> 7.8 ms period) -> 0b0001_1011 = 0x1B.
    h.bus.write16(CH1_L, 0x1B, 0);
    h.bus.write16(CH1_H, 0xF080, 0);
    h.bus.write16(CH1_X, 1024, 0);
    CHECK(h.apu.psgToneFreq(0) == 1024, "sweep start: frequency = written index");
    for (int i = 0; i < 3745; i++) h.apu.sampleTick();   // ~10 sweep periods
    const uint16_t f = h.apu.psgToneFreq(0);
    CHECK(f < 512 && f > 0, "sweep decrease: frequency dropped below half");
    // time=0 disables the sweep: frequency stays put.
    Harness h2;
    psgSetup(h2, (7 << 4) | (1 << 12));
    h2.bus.write16(CH1_L, 0, 0);   // sweep time 0 = disabled
    h2.bus.write16(CH1_H, 0xF080, 0);
    h2.bus.write16(CH1_X, 1024, 0);
    for (int i = 0; i < 3745; i++) h2.apu.sampleTick();
    CHECK(h2.apu.psgToneFreq(0) == 1024, "sweep time 0: frequency unchanged");
}

// CH3 wave: Wave RAM (GBATEK 0x90-0x9F) holds 32 x 4-bit digits per bank;
// MMIO addresses the bank that is NOT playing (NR30 bit 6).  Fill bank 0 via
// MMIO while bank 1 is selected, then select bank 0 for playback: the F0
// pattern (digits 15,0,15,0...) is a 512 Hz square at rate index 0
// (2097152/2048 = 1024 digits/s).
static void test_psg_ch3_wave() {
    Harness h;
    psgSetup(h, (7 << 4) | (4 << 12));   // CH3 enabled LEFT (bit 14)
    // NR30: bank select = 1 (bit 6) -> MMIO writes bank 0; not playing yet.
    h.bus.write16(CH3_L, 1 << 6, 0);
    for (int i = 0; i < 16; i++)
        h.bus.write8(WAVE0 + i, 0xF0, 0);          // digits: F,0,F,0,...
    CHECK(h.bus.read8(WAVE0, 0) == 0xF0, "wave RAM readback via non-playing bank");
    // NR30: play (bit 7), bank 0 (bit 6 = 0), one bank (bit 5 = 0).
    h.bus.write16(CH3_L, 0x80, 0);
    // NR31/NR32: volume 100% (bits 13-14 = 1), no length flag involved.
    h.bus.write16(CH3_H, 1 << 13, 0);
    // NR33/NR34: rate index 0 -> 1024 digits/s.
    h.bus.write16(CH3_X, 0, 0);
    int highs = 0, edges = 0, prev = -1;
    for (int i = 0; i < 4690; i++) {   // 0.0977 s = 100 digits = 25 wave periods
        int v = h.apu.sampleTick();
        CHECK(v == 0 || v == 2730, "CH3 F0 wave: output is 0 or 2730");
        if (v == 2730) { highs++; if (prev == 0) edges++; }
        prev = v;
    }
    CHECK(highs > 4690 * 35 / 100 && highs < 4690 * 65 / 100,
          "CH3 F0 wave: ~50% high (512 Hz square)");
    // Frequency pin: 1024 digits/s with the F0 pattern (digits 15,0,15,0...)
    // = a 512 Hz square -> ~50 periods -> ~50 rising edges in 4690 ticks.
    // (Catches digit-packing errors: a mis-packed pattern would shift the
    // wave frequency even when the high fraction stays ~50%.)
    CHECK(edges >= 40 && edges <= 60,
          "CH3 F0 wave: ~50 rising edges (512 Hz) in 4690 ticks");
    // Mute (NR32 volume bits 13-14 = 0) silences the channel.
    h.bus.write16(CH3_H, 0, 0);
    bool any = false;
    for (int i = 0; i < 500; i++)
        if (h.apu.sampleTick() != 0) any = true;
    CHECK(!any, "CH3 volume 0 (mute): silent");
}

// CH4 noise: 15-bit polynomial counter (GBATEK: X >>= 1; if carry: Out=HIGH,
// X ^= 0x6000), initial X = 0x4000.  divR=0 (r=0.5), s=0 -> 524288 Hz ->
// ~10.9 LFSR steps per output tick.  The stream must be deterministic and
// must contain both levels.
static void test_psg_ch4_noise() {
    Harness h;
    psgSetup(h, (7 << 4) | (8 << 12));   // CH4 enabled LEFT (bit 15)
    h.bus.write16(CH4_L, 0xF000, 0);     // init vol 15, no envelope
    h.bus.write16(CH4_X, 0, 0);          // 15-bit, r=0.5, s=0
    int highs = 0, lows = 0;
    std::array<int, 300> first{};
    for (int i = 0; i < 1000; i++) {
        int v = h.apu.sampleTick();
        CHECK(v == 0 || v == 2730, "CH4 noise: output is 0 or 2730");
        if (v == 2730) highs++; else lows++;
        if (i < 300) first[i] = v;
    }
    CHECK(highs > 0 && lows > 0, "CH4 noise: both levels appear");
    // Determinism: an identical setup reproduces the identical stream.
    Harness h2;
    psgSetup(h2, (7 << 4) | (8 << 12));
    h2.bus.write16(CH4_L, 0xF000, 0);
    h2.bus.write16(CH4_X, 0, 0);
    bool same = true;
    for (int i = 0; i < 300; i++)
        if (h2.apu.sampleTick() != first[i]) same = false;
    CHECK(same, "CH4 noise: deterministic LFSR stream");
    // 7-bit mode (NR43 bit 3 = 1) also produces noise (different tap).
    Harness h3;
    psgSetup(h3, (7 << 4) | (8 << 12));
    h3.bus.write16(CH4_L, 0xF000, 0);
    h3.bus.write16(CH4_X, 1 << 3, 0);    // width = 7 bits
    int h7 = 0, l7 = 0;
    for (int i = 0; i < 1000; i++) {
        int v = h3.apu.sampleTick();
        if (v == 2730) h7++; else l7++;
    }
    CHECK(h7 > 0 && l7 > 0, "CH4 noise 7-bit mode: both levels appear");
}

// SOUNDCNT_L master volume + pan (GBATEK NR50/NR51): CH1 enabled RIGHT with
// master volume 3 -> level 128*3/7 = 54 -> 54*32768/1536 = 1152.  Enabled
// LEFT at volume 7 -> 2730.  Disabled -> silence.
static void test_psg_master_volume_pan() {
    Harness h;
    psgSetup(h, 7);                       // master vol R=7; no pan yet
    ch1Setup50(h, 1024);
    h.bus.write16(CNT_L, 7 | (1 << 8), 0);   // CH1 RIGHT, master R vol 7
    CHECK(h.apu.sampleTick() == 2730 || h.apu.sampleTick() == 0,
          "CH1 pan-R full: high=2730 (or low=0 this tick)");
    h.bus.write16(CNT_L, 3 | (1 << 8), 0);   // master R vol 3
    int v3 = 0;
    for (int i = 0; i < 400; i++) { int v = h.apu.sampleTick(); if (v) { v3 = v; break; } }
    CHECK(v3 == 1152, "CH1 master vol 3: 128*3/7 -> 1152");
    h.bus.write16(CNT_L, (7 << 4) | (1 << 12), 0);  // CH1 LEFT, master L vol 7
    int vl = 0;
    for (int i = 0; i < 400; i++) { int v = h.apu.sampleTick(); if (v) { vl = v; break; } }
    CHECK(vl == 2730, "CH1 master L vol 7: 2730");
    h.bus.write16(CNT_L, 0, 0);            // nothing enabled
    bool any = false;
    for (int i = 0; i < 400; i++)
        if (h.apu.sampleTick() != 0) any = true;
    CHECK(!any, "CH1 pan disabled: silent");
}

// SOUNDCNT_X bits 0-3 are the read-only ON flags (GBATEK NR52): set when a
// channel's Frequency/Control register is written, cleared on length expiry.
static void test_psg_on_flags() {
    Harness h;
    psgSetup(h, 0x77);                    // all four channels R, master vol 7
    h.bus.write16(CH1_H, 0xF0BF, 0);      // duty 50%, vol 15, length 63
    h.bus.write16(CH1_X, 0x4000 | 1024, 0);   // length flag + start
    h.bus.write16(CH2_L, 0xF080, 0);
    h.bus.write16(CH2_X, 512, 0);
    h.bus.write16(CH3_L, 0x80, 0);
    h.bus.write16(CH3_H, 1 << 13, 0);
    h.bus.write16(CH3_X, 0, 0);
    h.bus.write16(CH4_L, 0xF000, 0);
    h.bus.write16(CH4_X, 0, 0);
    CHECK((h.bus.read16(CNT_X, 0) & 0xF) == 0xF, "all four ON flags set");
    CHECK((h.bus.read16(CNT_X, 0) & 0x80) != 0, "master enable bit echoed");
    for (int i = 0; i < 400; i++) h.apu.sampleTick();   // CH1 length (63) expires
    CHECK((h.bus.read16(CNT_X, 0) & 0x1) == 0, "CH1 ON flag cleared by length");
    CHECK((h.bus.read16(CNT_X, 0) & 0xE) == 0xE, "CH2-4 ON flags stay set");
}

// Master-off (Step 10a semantics extended to the PSG): registers zeroed,
// channel state + ON flags reset, output silent until re-triggered.
static void test_psg_master_off_resets_state() {
    Harness h;
    psgSetup(h, (7 << 4) | (1 << 12));
    ch1Setup50(h, 1024);
    bool sounding = false;
    for (int i = 0; i < 100; i++)
        if (h.apu.sampleTick() != 0) sounding = true;
    CHECK(sounding, "CH1 sounding before master-off");
    h.bus.write16(CNT_X, 0x0000, 0);      // master off
    CHECK(h.bus.read16(CH1_X, 0) == 0, "PSG regs zeroed on master-off");
    CHECK((h.bus.read16(CNT_X, 0) & 0xF) == 0, "ON flags cleared on master-off");
    bool any = false;
    for (int i = 0; i < 200; i++)
        if (h.apu.sampleTick() != 0) any = true;
    CHECK(!any, "master-off: PSG silent");
    h.bus.write16(CNT_X, 0x0080, 0);      // re-enable
    any = false;
    for (int i = 0; i < 200; i++)
        if (h.apu.sampleTick() != 0) any = true;
    CHECK(!any, "after re-enable: still silent until the channel re-triggers");
}

int main() {
    test_master_off_silence();
    test_control_reg_echo();
    test_fifo_byte_order();
    test_fifo_push_level();
    test_fifo_low_gating();
    test_sndcnth_fifo_reset_pulse();
    test_timer_driven_consumption();
    test_timer_block_drives_fifo();
    test_playback_mix_level();
    test_fifo_ab_mix();
    test_master_off_resets_fifo();
    test_master_off_resets_psg_regs();
    test_fifo_overflow_caps();
    test_dma_to_fifo_playback();
    test_psg_ch1_tone_duty();
    test_psg_ch1_duty_25();
    test_psg_ch2_tone();
    test_psg_envelope_down();
    test_psg_length_expiry();
    test_psg_ch1_sweep();
    test_psg_ch3_wave();
    test_psg_ch4_noise();
    test_psg_master_volume_pan();
    test_psg_on_flags();
    test_psg_master_off_resets_state();
    std::printf("apu_tests: %d checks, %d failures\n", g_checks, g_failures);
    return g_failures != 0;
}
