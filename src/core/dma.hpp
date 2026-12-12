#pragma once
// Step 06: minimal GBA DMA engine (pulled forward from Step 09).
//
// Why: the SpongeBob acceptance ROM's boot stub (0x08000000 -> b 0x087FB200)
// clears the palette, then DMA3-copies its real boot code (211 words, 32-bit,
// immediate timing) from cart ROM 0x087FB2CC to IWRAM 0x03000000 and jumps
// there.  Without DMA the CPU executes zeroed IWRAM forever -> white screen.
// Step 06's acceptance criterion ("commercial Mode-0 title renders a sane
// title screen") therefore cannot be met without at least this engine.
//
// Modeled (GBATEK "DMA Transfer Channels"):
//   - 4 channels: SAD/DAD word regs, CNT_L unit count (0 = maximum: 0x4000
//     for DMA0-2, 0x10000 for DMA3; GBATEK -- it used to be CNT_L+1),
//     CNT_H control: dest ctrl (5-6), src ctrl (7-8), repeat (9), 32-bit (10),
//     start timing (12-13: immediate/VBlank/HBlank/special), IRQ-on-end (14),
//     enable (15).
//   - Immediate transfers run synchronously on the 0->1 enable edge.
//   - VBlank/HBlank transfers are queued and pumped by the Ppu (signal*).
//   - Repeat: re-armed for the next timing event; enable stays set.
//   - IRQ on end: IF bit 8+ch (GBATEK IE/IF table).
//   - drain(): a CPU access inside a queued transfer's destination runs it
//     first (the observable GBA drain behaviour, Step 09 will refine).
//
// NOT modeled (Step 09/10 scope): audio FIFO sound DMA (DMA1/2 special
// timing), Game Pak DRQ (bit 11), video-capture mode, per-transfer cycle-cost
// accounting (transfers are currently free -- documented deviation),
// FIFO_A/B endpoints.
#include <cstdint>

namespace gba {
    class Writer;
    class Reader;

class Bus;

struct DmaChannel {
    uint32_t sad = 0;      // source address (word reg)
    uint32_t dad = 0;      // dest address (word reg)
    uint16_t cntL = 0;     // unit count (0 = channel maximum)
    uint16_t cntH = 0;     // control
    bool     queued = false;  // waiting for a VBlank/HBlank event

    bool     enabled()    const { return (cntH >> 15) & 1; }
    bool     irqOnEnd()   const { return (cntH >> 14) & 1; }
    int      timing()     const { return (cntH >> 12) & 3; }  // 0 imm,1 VBl,2 HBl,3 spec
    bool     repeat()     const { return (cntH >> 9) & 1; }
    bool     word32()     const { return (cntH >> 10) & 1; }
    int      destCtrl()   const { return (cntH >> 5) & 3; }   // 0 inc,1 dec,2 fixed,3 inc+reload
    int      srcCtrl()    const { return (cntH >> 7) & 3; }   // 0 inc,1 dec,2 fixed,3 prohibited
    uint32_t unitSize()   const { return word32() ? 4 : 2; }
    // GBATEK: CNT_L is the number of units (14 bits on DMA0-2, 16 on DMA3);
    // 0 means the maximum. The former `cntL + 1` copied one unit too many
    // (e.g. a 0x100-word OAM upload spilled into OAM entry 0 via the mirror).
    uint32_t transfers(int ch) const {
        uint32_t n = (ch == 3) ? cntL : (cntL & 0x3FFFu);
        return n ? n : ((ch == 3) ? 0x10000u : 0x4000u);
    }
};

class Dma {
public:
    explicit Dma(Bus* bus) : bus_(bus) {}
    // Route a Bus MMIO write inside 0x40000B0..0x40000DF (the registry has
    // already stored the bytes; this decodes the register and arms/runs).
    void onWrite(uint32_t addr, uint32_t val, uint8_t size);
    // Route a Bus MMIO read inside 0x40000B0..0x40000DF.  Returns the LIVE
    // register state: runChannel clears the enable (busy) bit in the channel
    // struct when a deferred transfer completes, and a read-back of CNT_H
    // must show that (GBATEK).  The MMIO registry copy is stale by design
    // (it only ever holds the last written bytes), so polling the busy bit
    // -- the classic "wait for DMA done" loop -- requires this path.
    // Step 10c: the FIFO-stress ROM's poll loop depends on it.
    uint32_t onRead(uint32_t addr, uint8_t size);
    // Ppu events for deferred transfers.
    void signalVBlank();
    void signalHBlank();
    // Flush queued transfers whose destination range covers `addr`.
    void drain(uint32_t addr);
    // Sound-FIFO refill: run queued special-timing (sound) transfers.  The
    // run loop calls this when the APU FIFO drops below the refill threshold
    // (Step 10: sound DMA uses timing==3, which no VBlank/HBlank signal covers).
    void triggerSpecial();
    const DmaChannel& channel(int c) const { return ch_[c]; }
    // Step 12: savestates (4 channels).
    void saveState(Writer& w) const;
    bool loadState(Reader& rd);

private:
    void runChannel(int c);
    DmaChannel ch_[4];
    Bus*       bus_;
};

}  // namespace gba
