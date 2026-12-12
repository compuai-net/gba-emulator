#include "bus.hpp"
#include "ppu.hpp"   // Step 06: full Ppu for DISPSTAT/VCOUNT hooks
#include "apu.hpp"    // Step 10: full Apu for the sound MMIO window
#include <cstdio>
#include <cstring>
#include <fstream>
#include "bios_shim.inc"   // Step 06: fake BIOS vectors + GBATEK IRQ handler

namespace gba {

bool Bus::loadRom(const std::string& path) {
    std::ifstream f(path, std::ios::binary | std::ios::ate);
    if (!f) return false;
    auto size = f.tellg();
    f.seekg(0);
    rom_.resize((size_t)size);
    if (!f.read((char*)rom_.data(), (std::streamsize)size)) return false;
    return size > 0;
}

void Bus::traceMem(uint32_t a, uint32_t v, int s, uint32_t pc, bool isWrite) {
    if (traceFn_) traceFn_(a, v, s, pc, isWrite);
}

// Open-bus value: what floating/unimplemented reads typically return.
static constexpr uint32_t OPEN_BUS = 0x00000000u;

// Explicit region ranges (mirrors included where the GBA mirrors them).
#define IS_BIOS    (a < 0x00004000u)
// GBATEK mirroring: EWRAM (256K) repeats through 02000000-02FFFFFF, IWRAM
// (32K) through 03000000-03FFFFFF -- which also gives the 03FFFFxx alias of
// 03007Fxx the BIOS IRQ dispatcher reads the user handler from.
#define IS_EWRAM   (a >= 0x02000000u && a < 0x03000000u)
#define IS_IWRAM   (a >= 0x03000000u && a < 0x04000000u)
// Step 10: the APU serves the real GBA sound block 0x04000060-0x040000AF
// (routed to the APU below). The IO window upper bound (0x04000640) is a
// vestigial Step-10 extension from when the APU was (incorrectly) placed at
// 0x04000600-0x0400063F; it is harmless (unused region) and left in place.
// instead of falling through to the open-bus gap.  0x04000400-0x040005FF
// is unused on hardware; it now drops writes / reads 0 via the registry.
#define IS_IO      (a >= 0x04000000u && a < 0x04000640u)
// Palette and OAM (1K each) mirror through their 16 MB regions; VRAM (96K)
// mirrors every 128K with 06018000-0601FFFF aliasing 06010000-06017FFF.
#define IS_PALETTE (a >= 0x05000000u && a < 0x06000000u)
#define IS_VRAM    (a >= 0x06000000u && a < 0x07000000u)
#define IS_OAM     (a >= 0x07000000u && a < 0x08000000u)
#define PAL_IDX    ((a & 0x3FEu) >> 1)
static inline uint32_t vramIdx(uint32_t a) {
    uint32_t o = a & 0x1FFFFu;
    return (o >= 0x18000u) ? (o - 0x8000u) : o;
}
#define IS_ROM     (a >= 0x08000000u && a < 0x0A000000u)
#define IS_CART_SRAM (a >= 0x0E000000u && a < 0x0E010000u)  // Step 11: SRAM/Flash window
#define IS_CART_EEP  (a >= 0x0DFFFF00u && a < 0x0E000000u)  // Step 11: EEPROM DMA3 window
#define ROM_IDX    ((a - 0x08000000u) % (uint32_t)(romSize() ? romSize() : 1))

uint32_t Bus::read32(uint32_t a, uint32_t pc, bool trace) {
    a &= ~3u;          // the bus transfers aligned words (CPU rotates, cpu.cpp)
    dma_.drain(a);  // Step 06: pending DMA to this region runs first
    uint32_t v = OPEN_BUS;
    if (IS_BIOS) {              // Fake BIOS shim (Step 06): vectors at 0x000..0x1FF;
        v = (a < 0x200u) ? kBiosShim[a >> 2] : 0u;  // 0x200..0x3FFF unused -> 0
    } else if (IS_EWRAM) {      // EWRAM (256K)
        memcpy(&v, ewram_ + (a & 0x3FFFF), 4);
    } else if (IS_IWRAM) {      // IWRAM (32K)
        memcpy(&v, iwram_ + (a & 0x7FFF), 4);
    } else if (IS_IO) {         // IO regs: table-driven MMIO registry (Step 03)
        // Step 06: the timer window is owned by the Timers block (live counters).
        if (a >= 0x04000100u && a < 0x04000110u) v = timers_.onRead(a, 4);
        else if (apu_ && a >= 0x04000060u && a < 0x040000B0u) v = apu_->onRead(a, 4);  // Step 10
        else if (a >= 0x040000B0u && a < 0x040000E0u) v = dma_.onRead(a, 4);  // Step 10c: live DMA regs (busy bit)
        else if (a == 0x040000F8u) v = cartSave_.cartCnt();                   // Step 11: CARTCNT
        else mmio_.read(a, 4, &v);
    } else if (IS_PALETTE) {    // two 16-bit entries (was: only the low one)
        v = (uint32_t)palette_[PAL_IDX] | ((uint32_t)palette_[PAL_IDX + 1] << 16);
    } else if (IS_VRAM) {
        memcpy(&v, vram_ + vramIdx(a), 4);
    } else if (IS_OAM) {
        memcpy(&v, oam_ + (a & 0x3FF), 4);
    } else if (IS_ROM) {
        // Word read from cartridge ROM: 4 bytes little-endian, mirrored by
        // romSize. (Step 01 left this reading a single byte -- fixed in Step 04
        // so the CPU can fetch instructions from 0x08000000.)
        uint32_t sz = (uint32_t)romSize();
        if (sz == 0) {
            v = 0;
        } else {
            uint32_t idx = ROM_IDX;
            v = 0;
            for (int i = 0; i < 4; i++)
                v |= ((uint32_t)romPtr()[(idx + i) % sz]) << (8 * i);
        }
    } else if (IS_CART_SRAM) {
        v = cartSave_.read32(a);                    // Step 11
    } else if (IS_CART_EEP) {
        v = (uint32_t)cartSave_.eepromDmaRead() | ((uint32_t)cartSave_.eepromDmaRead() << 16);
    }
    // Open-bus regions: 0. (BIOS 0x00000000 is served by the shim above.)
    // trace==false: instruction-fetch path (CPU) must not flood the MEM trace.
    if (trace) traceMem(a, v, 4, pc, false);
    return v;
}

uint16_t Bus::read16(uint32_t a, uint32_t pc, bool trace) {
    a &= ~1u;          // aligned halfword transfer
    dma_.drain(a);
    uint16_t v = 0;
    if (IS_BIOS) {
        uint32_t w = (a < 0x200u) ? kBiosShim[a >> 2] : 0u;
        v = (uint16_t)((a & 2u) ? (w >> 16) : (w & 0xFFFFu));
    } else if (IS_EWRAM) {
        memcpy(&v, ewram_ + (a & 0x3FFFF), 2);
    } else if (IS_IWRAM) {
        memcpy(&v, iwram_ + (a & 0x7FFF), 2);
    } else if (IS_IO) {
        // Step 06: live PPU state for DISPSTAT (flags) and VCOUNT (line).
        if (ppu_ && a == 0x04000004u) {
            uint32_t t = 0; mmio_.read(a, 2, &t);
            v = (uint16_t)((t & 0xFFF8u) | ppu_->dispstatFlags());
        } else if (ppu_ && a == 0x04000006u) {
            v = (uint16_t)ppu_->line();
        } else if (a >= 0x04000100u && a < 0x04000110u) {
            v = (uint16_t)timers_.onRead(a, 2);           // Step 06: live counters
        } else if (apu_ && a >= 0x04000060u && a < 0x040000B0u) {
            v = (uint16_t)apu_->onRead(a, 2);             // Step 10: sound MMIO
        } else if (a >= 0x040000B0u && a < 0x040000E0u) {
            v = (uint16_t)dma_.onRead(a, 2);              // Step 10c: live DMA regs
        } else if (a == 0x040000F8u) {
            v = (uint16_t)cartSave_.cartCnt();            // Step 11: CARTCNT
        } else {
            uint32_t t = 0; mmio_.read(a, 2, &t); v = (uint16_t)t;
        }
    } else if (IS_PALETTE) {
        v = palette_[PAL_IDX];
    } else if (IS_VRAM) {
        memcpy(&v, vram_ + vramIdx(a), 2);
    } else if (IS_OAM) {
        memcpy(&v, oam_ + (a & 0x3FF), 2);
    } else if (IS_ROM) {
        uint32_t idx = ROM_IDX;
        v = (uint16_t)(romPtr()[idx] | (romPtr()[(idx + 1) % (uint32_t)(romSize() ? romSize() : 1)] << 8));
    } else if (IS_CART_SRAM) {
        v = cartSave_.read16(a);                    // Step 11
    } else if (IS_CART_EEP) {
        v = cartSave_.eepromDmaRead();
    }
    if (trace) traceMem(a, v, 2, pc, false);
    return v;
}

uint8_t Bus::read8(uint32_t a, uint32_t pc, bool trace) {
    dma_.drain(a);
    uint8_t v = 0;
    if (IS_BIOS) {
        uint32_t w = (a < 0x200u) ? kBiosShim[a >> 2] : 0u;
        v = (uint8_t)(w >> ((a & 3u) * 8));
    } else if (IS_EWRAM) {
        v = ewram_[a & 0x3FFFF];
    } else if (IS_IWRAM) {
        v = iwram_[a & 0x7FFF];
    } else if (IS_IO) {
        // Step 06: live PPU state for byte reads of DISPSTAT/VCOUNT.
        if (ppu_ && a == 0x04000004u) {
            uint32_t t = 0; mmio_.read(a, 1, &t);
            v = (uint8_t)((t & 0xF8u) | ppu_->dispstatFlags());
        } else if (ppu_ && a == 0x04000006u) {
            v = (uint8_t)(ppu_->line() & 0xFF);
        } else if (a >= 0x04000100u && a < 0x04000110u) {
            v = (uint8_t)timers_.onRead(a, 1);            // Step 06: live counters
        } else if (apu_ && a >= 0x04000060u && a < 0x040000B0u) {
            v = (uint8_t)apu_->onRead(a, 1);              // Step 10: sound MMIO
        } else if (a >= 0x040000B0u && a < 0x040000E0u) {
            v = (uint8_t)dma_.onRead(a, 1);               // Step 10c: live DMA regs
        } else if (a == 0x040000F8u) {
            v = cartSave_.cartCnt();                      // Step 11: CARTCNT
        } else {
            uint32_t t = 0; mmio_.read(a, 1, &t); v = (uint8_t)t;
        }
    } else if (IS_PALETTE) {
        v = (uint8_t)(palette_[PAL_IDX] >> ((a & 1u) * 8));   // was: always low byte
    } else if (IS_VRAM) {
        v = vram_[vramIdx(a)];
    } else if (IS_OAM) {
        v = oam_[a & 0x3FF];
    } else if (IS_ROM) {
        v = romPtr()[ROM_IDX];
    } else if (IS_CART_SRAM) {
        v = cartSave_.read8(a);                     // Step 11
    } else if (IS_CART_EEP) {
        v = cartSave_.eepromDmaRead();
    }
    if (trace) traceMem(a, v, 1, pc, false);
    return v;
}

void Bus::write32(uint32_t a, uint32_t v, uint32_t pc) {
    a &= ~3u;          // aligned word transfer (STR ignores the low bits)
    dma_.drain(a);
    if (IS_BIOS) {
        // BIOS is read-only (shim); writes ignored.
    } else if (IS_EWRAM) {
        memcpy(ewram_ + (a & 0x3FFFF), &v, 4);
    } else if (IS_IWRAM) {
        memcpy(iwram_ + (a & 0x7FFF), &v, 4);
    } else if (IS_IO) {
        if (a >= 0x04000100u && a < 0x04000110u) timers_.onWrite(a, v, 4);  // Step 06
        else if (apu_ && a >= 0x04000060u && a < 0x040000B0u) apu_->onWrite(a, v, 4);  // Step 10
        else if (a == 0x040000F8u) cartSave_.setCartCnt((uint8_t)v);  // Step 11: CARTCNT
        else mmio_.write(a, 4, v);
        if (a == 0x4000301u && (v & 1u) == 0) requestHalt();   // HALTCNT bit0=0
        if (a >= 0x40000B0u && a < 0x40000E0u) dma_.onWrite(a, v, 4);
    } else if (IS_PALETTE) {    // two 16-bit entries (was: high half dropped)
        palette_[PAL_IDX]     = (uint16_t)v;
        palette_[PAL_IDX + 1] = (uint16_t)(v >> 16);
    } else if (IS_VRAM) {
        memcpy(vram_ + vramIdx(a), &v, 4);
    } else if (IS_OAM) {
        memcpy(oam_ + (a & 0x3FF), &v, 4);
    } else if (IS_CART_SRAM) {
        cartSave_.sniff(a);                           // Step 11: media sniff (writes only)
        cartSave_.write32(a, v);
    } else if (IS_CART_EEP) {
        cartSave_.sniff(a);
        cartSave_.eepromDmaWrite((uint16_t)(v & 0xFFFFu));
        cartSave_.eepromDmaWrite((uint16_t)(v >> 16));
    }
    // ROM writes: ignored.
    traceMem(a, v, 4, pc, true);
}

void Bus::write16(uint32_t a, uint16_t v, uint32_t pc) {
    a &= ~1u;          // aligned halfword transfer
    dma_.drain(a);
    if (IS_BIOS) {
        // BIOS is read-only (shim); writes ignored.
    } else if (IS_EWRAM) {
        memcpy(ewram_ + (a & 0x3FFFF), &v, 2);
    } else if (IS_IWRAM) {
        memcpy(iwram_ + (a & 0x7FFF), &v, 2);
    } else if (IS_IO) {
        // Step 06: DISPSTAT flag bits 0-2 are RO (PPU-owned); software may
        // only write enables/LYC (bits 3-15). VCOUNT is RO.
        if (ppu_ && a == 0x04000004u) mmio_.write(a, 2, (uint16_t)(v & 0xFFF8u));
        else if (ppu_ && a == 0x04000006u) { /* RO */ }
        else if (a >= 0x04000100u && a < 0x04000110u) timers_.onWrite(a, v, 2);  // Step 06
        else if (apu_ && a >= 0x04000060u && a < 0x040000B0u) apu_->onWrite(a, v, 2);  // Step 10
        else if (a == 0x040000F8u) cartSave_.setCartCnt((uint8_t)v);  // Step 11: CARTCNT
        else mmio_.write(a, 2, v);
        if (a == 0x4000301u && (v & 1u) == 0) requestHalt();   // HALTCNT bit0=0
        if (a >= 0x40000B0u && a < 0x40000E0u) dma_.onWrite(a, v, 2);
    } else if (IS_PALETTE) {
        palette_[PAL_IDX] = v;
    } else if (IS_VRAM) {
        memcpy(vram_ + vramIdx(a), &v, 2);
    } else if (IS_OAM) {
        memcpy(oam_ + (a & 0x3FF), &v, 2);
    } else if (IS_CART_SRAM) {
        cartSave_.sniff(a);                           // Step 11
        cartSave_.write16(a, v);
    } else if (IS_CART_EEP) {
        cartSave_.sniff(a);
        cartSave_.eepromDmaWrite(v);
    }
    traceMem(a, v, 2, pc, true);
}

void Bus::write8(uint32_t a, uint8_t v, uint32_t pc) {
    dma_.drain(a);
    if (IS_BIOS) {
        // BIOS is read-only (shim); writes ignored.
    } else if (IS_EWRAM) {
        ewram_[a & 0x3FFFF] = v;
    } else if (IS_IWRAM) {
        iwram_[a & 0x7FFF] = v;
    } else if (IS_IO) {
        if (a >= 0x04000100u && a < 0x04000110u) timers_.onWrite(a, v, 1);  // Step 06
        else if (apu_ && a >= 0x04000060u && a < 0x040000B0u) apu_->onWrite(a, v, 1);  // Step 10
        else if (a == 0x040000F8u) cartSave_.setCartCnt(v);  // Step 11: CARTCNT
        else mmio_.write(a, 1, v);
        if (a == 0x4000301u && (v & 1u) == 0) requestHalt();   // HALTCNT=0 -> halt
        if (a >= 0x40000B0u && a < 0x40000E0u) dma_.onWrite(a, v, 1);
    } else if (IS_PALETTE) {
        // GBATEK: 8-bit palette writes store the byte to BOTH halves.
        palette_[PAL_IDX] = (uint16_t)(v | (v << 8));
    } else if (IS_VRAM) {
        // GBATEK: 8-bit VRAM writes to the BG area store the byte to both
        // halves of the halfword; writes to the OBJ area are ignored. The BG
        // area ends at 0x10000 (tile modes) or 0x14000 (bitmap modes 3-5).
        uint32_t o = vramIdx(a);
        uint32_t dispcnt = 0; mmio_.read(0x04000000u, 2, &dispcnt);
        uint32_t bgEnd = ((dispcnt & 7u) >= 3u) ? 0x14000u : 0x10000u;
        if (o < bgEnd) {
            vram_[o & ~1u] = v;
            vram_[o | 1u]  = v;
        }
    } else if (IS_OAM) {
        // GBATEK: 8-bit OAM writes are ignored.
    } else if (IS_CART_SRAM) {
        cartSave_.sniff(a);                           // Step 11
        cartSave_.write8(a, v);
    } else if (IS_CART_EEP) {
        cartSave_.sniff(a);
        cartSave_.eepromDmaWrite(v);
    }
    traceMem(a, v, 1, pc, true);
}

void Bus::soundTimerOverflow(int which) {
    if (apu_) apu_->onTimerOverflow(which);
}

} // namespace gba
