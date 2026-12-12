// Step 06 DMA engine -- see dma.hpp for the modeled subset and deviations.
#include "dma.hpp"

#include "bus.hpp"

namespace gba {

// Channel register layout: 12-byte blocks at 0x40000B0 + 12*ch (GBATEK):
//   +0 SAD (word)  +4 DAD (word)  +8 CNT_L (half)  +10 CNT_H (half)
//   ch0: B0..BB  ch1: BC..C7  ch2: C8..D3  ch3: D4..DF
static const uint32_t kDmaBase = 0x40000B0u;
static const uint32_t kDmaSpan = 48u;  // 4 channels * 12 bytes

void Dma::onWrite(uint32_t a, uint32_t val, uint8_t size) {
    if (a < kDmaBase || a >= kDmaBase + kDmaSpan) return;
    const int ch = (int)((a - kDmaBase) / 12u);
    const uint32_t base = kDmaBase + (uint32_t)ch * 12u;
    DmaChannel& d = ch_[ch];
    const uint16_t oldH = d.cntH;

    for (uint8_t i = 0; i < size; i++) {
        const uint32_t off = (a + i) - base;  // 0..15
        const uint32_t byte = (val >> (8 * i)) & 0xFFu;
        if (off < 4) {
            d.sad = (d.sad & ~(0xFFu << (8 * off))) | (byte << (8 * off));
        } else if (off < 8) {
            const uint32_t o = off - 4;
            d.dad = (d.dad & ~(0xFFu << (8 * o))) | (byte << (8 * o));
        } else if (off < 10) {
            const uint32_t o = off - 8;
            d.cntL = (uint16_t)((d.cntL & ~(0xFFu << (8 * o))) | (byte << (8 * o)));
        } else {
            const uint32_t o = off - 10;
            d.cntH = (uint16_t)((d.cntH & ~(0xFFu << (8 * o))) | (byte << (8 * o)));
        }
    }

    const bool wasEnabled = (oldH >> 15) & 1;
    const bool nowEnabled = (d.cntH >> 15) & 1;
    if (nowEnabled) {
        if (d.timing() == 0) {
            // Immediate: run on the 0->1 enable edge.  (Immediate+repeat is
            // unusual; repeat is honored by the VBlank/HBlank signals.)
            if (!wasEnabled) runChannel(ch);
        } else {
            d.queued = true;  // VBlank(1)/HBlank(2)/special(3): wait for event
        }
    } else {
        d.queued = false;
    }
}

void Dma::runChannel(int c) {
    DmaChannel& d = ch_[c];
    if (!d.enabled()) return;
    d.queued = false;  // before the copy: re-entrancy guard for drain()

    // Sound FIFO DMA (DMA1/2, special timing): hardware ignores CNT_L and the
    // width/dest-control bits -- every request moves exactly 4 words into the
    // fixed FIFO port.
    const bool fifo = (c == 1 || c == 2) && d.timing() == 3;
    const uint32_t n = fifo ? 4u : d.transfers(c);
    const bool w32 = fifo || d.word32();
    const uint32_t step = w32 ? 4 : 2;
    const int sc = d.srcCtrl(), dc = fifo ? 2 : d.destCtrl();
    uint32_t src = d.sad, dst = d.dad;

    for (uint32_t i = 0; i < n; i++) {
        const uint32_t unit = w32 ? bus_->read32(src, 0, false)
                                  : (uint32_t)bus_->read16(src, 0, false);
        if (w32) bus_->write32(dst, unit, 0);
        else     bus_->write16(dst, (uint16_t)unit, 0);
        if (sc == 0) src += step;
        else if (sc == 1) src -= step;
        if (dc == 0) dst += step;
        else if (dc == 1) dst -= step;
        else if (dc == 3) dst = d.dad;  // increment + reload
    }

    if (d.irqOnEnd()) bus_->raiseIrq((uint16_t)(1u << (8 + c)));
    if (d.repeat()) {
        d.queued = true;   // re-arm for the next timing event (enable stays set)
    } else {
        d.cntH &= (uint16_t)~0x8000u;  // enable auto-clears
    }
    // NOTE: the MMIO registry copy of CNT_H is not synced here (deviation):
    // immediate transfers complete synchronously so the busy bit is never
    // observable for them; deferred transfers keep enable set until the event.
}

void Dma::signalVBlank() {
    for (int c = 0; c < 4; c++)
        if (ch_[c].queued && ch_[c].enabled() && ch_[c].timing() == 1)
            runChannel(c);
}

void Dma::signalHBlank() {
    for (int c = 0; c < 4; c++)
        if (ch_[c].queued && ch_[c].enabled() && ch_[c].timing() == 2)
            runChannel(c);
}

void Dma::triggerSpecial() {
    for (int c = 0; c < 4; c++)
        if (ch_[c].queued && ch_[c].enabled() && ch_[c].timing() == 3)
            runChannel(c);
}

uint32_t Dma::onRead(uint32_t a, uint8_t size) {
    if (a < kDmaBase || a >= kDmaBase + kDmaSpan) return 0;
    uint32_t v = 0;
    for (uint8_t i = 0; i < size; i++) {
        const uint32_t ai = a + i;
        if (ai >= kDmaBase + kDmaSpan) break;   // straddle past the window
        const int ch = (int)((ai - kDmaBase) / 12u);
        const uint32_t off = (ai - kDmaBase) - (uint32_t)ch * 12u;
        const DmaChannel& d = ch_[ch];
        uint32_t byte;
        if (off < 4)       byte = (d.sad  >> (8 * off)) & 0xFFu;
        else if (off < 8)  byte = (d.dad  >> (8 * (off - 4))) & 0xFFu;
        else if (off < 10) byte = (d.cntL >> (8 * (off - 8))) & 0xFFu;
        else               byte = (d.cntH >> (8 * (off - 10))) & 0xFFu;
        v |= byte << (8 * i);
    }
    return v;
}

void Dma::drain(uint32_t addr) {
    for (int c = 0; c < 4; c++) {
        const DmaChannel& d = ch_[c];
        if (!d.queued || !d.enabled()) continue;
        const uint32_t lo = d.dad;
        const uint32_t hi = d.dad + d.transfers(c) * d.unitSize();
        if (addr >= lo && addr < hi) runChannel(c);
    }
}

}  // namespace gba
