#include "bus.hpp"
#include <cstdio>
#include <cstring>
#include <fstream>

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
#define IS_EWRAM   (a >= 0x02000000u && a < 0x02800000u)
#define IS_IWRAM   (a >= 0x03000000u && a < 0x03008000u)
#define IS_IO      (a >= 0x04000000u && a < 0x04000400u)
#define IS_PALETTE (a >= 0x05000000u && a < 0x05000400u)
#define IS_VRAM    (a >= 0x06000000u && a < 0x06010000u)
#define IS_OAM     (a >= 0x07000000u && a < 0x07000400u)
#define IS_ROM     (a >= 0x08000000u && a < 0x0A000000u)
#define ROM_IDX    ((a - 0x08000000u) % (uint32_t)(romSize() ? romSize() : 1))

uint32_t Bus::read32(uint32_t a, uint32_t pc, bool trace) {
    uint32_t v = OPEN_BUS;
    if (IS_EWRAM) {            // EWRAM (256K)
        memcpy(&v, ewram_ + (a & 0x3FFFF), 4);
    } else if (IS_IWRAM) {      // IWRAM (32K, mirrored to 0x03008000+)
        memcpy(&v, iwram_ + (a & 0x7FFF), 4);
    } else if (IS_IO) {         // IO regs: table-driven MMIO registry (Step 03)
        mmio_.read(a, 4, &v);
    } else if (IS_PALETTE) {
        v = palette_[(a & 0x3FE) >> 1];
    } else if (IS_VRAM) {
        memcpy(&v, vram_ + (a & 0xFFFF), 4);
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
    }
    // BIOS 0x00000000 / open bus regions: 0 for now.
    // trace==false: instruction-fetch path (CPU) must not flood the MEM trace.
    if (trace) traceMem(a, v, 4, pc, false);
    return v;
}

uint16_t Bus::read16(uint32_t a, uint32_t pc, bool trace) {
    uint16_t v = 0;
    if (IS_EWRAM) {
        memcpy(&v, ewram_ + (a & 0x3FFFF), 2);
    } else if (IS_IWRAM) {
        memcpy(&v, iwram_ + (a & 0x7FFF), 2);
    } else if (IS_IO) {
        uint32_t t = 0; mmio_.read(a, 2, &t); v = (uint16_t)t;
    } else if (IS_PALETTE) {
        v = palette_[(a & 0x3FE) >> 1];
    } else if (IS_VRAM) {
        memcpy(&v, vram_ + (a & 0xFFFF), 2);
    } else if (IS_OAM) {
        memcpy(&v, oam_ + (a & 0x3FF), 2);
    } else if (IS_ROM) {
        uint32_t idx = ROM_IDX;
        v = (uint16_t)(romPtr()[idx] | (romPtr()[(idx + 1) % (uint32_t)(romSize() ? romSize() : 1)] << 8));
    }
    if (trace) traceMem(a, v, 2, pc, false);
    return v;
}

uint8_t Bus::read8(uint32_t a, uint32_t pc, bool trace) {
    uint8_t v = 0;
    if (IS_EWRAM) {
        v = ewram_[a & 0x3FFFF];
    } else if (IS_IWRAM) {
        v = iwram_[a & 0x7FFF];
    } else if (IS_IO) {
        uint32_t t = 0; mmio_.read(a, 1, &t); v = (uint8_t)t;
    } else if (IS_PALETTE) {
        v = (uint8_t)(palette_[(a & 0x3FE) >> 1] & 0xFF);
    } else if (IS_VRAM) {
        v = vram_[a & 0xFFFF];
    } else if (IS_OAM) {
        v = oam_[a & 0x3FF];
    } else if (IS_ROM) {
        v = romPtr()[ROM_IDX];
    }
    if (trace) traceMem(a, v, 1, pc, false);
    return v;
}

void Bus::write32(uint32_t a, uint32_t v, uint32_t pc) {
    if (IS_EWRAM) {
        memcpy(ewram_ + (a & 0x3FFFF), &v, 4);
    } else if (IS_IWRAM) {
        memcpy(iwram_ + (a & 0x7FFF), &v, 4);
    } else if (IS_IO) {
        mmio_.write(a, 4, v);
    } else if (IS_PALETTE) {
        palette_[(a & 0x3FE) >> 1] = (uint16_t)v;
    } else if (IS_VRAM) {
        memcpy(vram_ + (a & 0xFFFF), &v, 4);
    } else if (IS_OAM) {
        memcpy(oam_ + (a & 0x3FF), &v, 4);
    }
    // ROM writes: ignored (no flash logic yet, Step 11).
    traceMem(a, v, 4, pc, true);
}

void Bus::write16(uint32_t a, uint16_t v, uint32_t pc) {
    if (IS_EWRAM) {
        memcpy(ewram_ + (a & 0x3FFFF), &v, 2);
    } else if (IS_IWRAM) {
        memcpy(iwram_ + (a & 0x7FFF), &v, 2);
    } else if (IS_IO) {
        mmio_.write(a, 2, v);
    } else if (IS_PALETTE) {
        palette_[(a & 0x3FE) >> 1] = v;
    } else if (IS_VRAM) {
        memcpy(vram_ + (a & 0xFFFF), &v, 2);
    } else if (IS_OAM) {
        memcpy(oam_ + (a & 0x3FF), &v, 2);
    }
    traceMem(a, v, 2, pc, true);
}

void Bus::write8(uint32_t a, uint8_t v, uint32_t pc) {
    if (IS_EWRAM) {
        ewram_[a & 0x3FFFF] = v;
    } else if (IS_IWRAM) {
        iwram_[a & 0x7FFF] = v;
    } else if (IS_IO) {
        mmio_.write(a, 1, v);
    } else if (IS_PALETTE) {
        uint16_t* p = &palette_[(a & 0x3FE) >> 1];
        if (a & 1) *p = (uint16_t)((*p & 0xFF) | (v << 8));
        else       *p = (uint16_t)((*p & 0xFF00) | v);
    } else if (IS_VRAM) {
        vram_[a & 0xFFFF] = v;
    } else if (IS_OAM) {
        oam_[a & 0x3FF] = v;
    }
    traceMem(a, v, 1, pc, true);
}

} // namespace gba
