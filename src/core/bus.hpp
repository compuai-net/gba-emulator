#pragma once
#include <cstdint>
#include <vector>
#include <string>
#include <functional>
#include "mmio.hpp"

namespace gba {

// MMIO/trace callback: (addr, value, size, pc)
using MemTraceFn = std::function<void(uint32_t addr, uint32_t val, int size, uint32_t pc, bool isWrite)>;

class Bus {
public:
    bool loadRom(const std::string& path);
    uint32_t read32(uint32_t addr, uint32_t pc, bool trace = true);
    uint16_t read16(uint32_t addr, uint32_t pc, bool trace = true);
    uint8_t  read8(uint32_t addr, uint32_t pc, bool trace = true);
    void write32(uint32_t addr, uint32_t val, uint32_t pc);
    void write16(uint32_t addr, uint16_t val, uint32_t pc);
    void write8(uint32_t addr, uint8_t val, uint32_t pc);

    uint8_t* ewram() { return ewram_; }          // 0x02000000, 256K
    uint8_t* iwram() { return iwram_; }          // 0x03000000, 32K
    const uint8_t* io() const { return mmio_.storage(); }  // 0x04000000 (Step 03: Mmio registry)
    // Device hook (Step 05 tests, PPU from Step 06): set IF flag bits (OR).
    // Direct IF writes are write-1-to-clear, so a device cannot raise an IRQ
    // by writing the register; it must go through Mmio::raiseIrq().
    void raiseIrq(uint16_t mask) { mmio_.raiseIrq(mask); }
    uint16_t* palette() { return palette_; }     // 0x05000000
    uint8_t* vram()  { return vram_; }           // 0x06000000, 64K
    uint8_t* oam()   { return oam_; }            // 0x07000000
    uint8_t* romPtr() { return rom_.data(); }    // 0x08000000 (mirrored to 32M)
    size_t romSize() const { return rom_.size(); }

    void setMemTrace(MemTraceFn fn) { traceFn_ = std::move(fn); }

private:
    uint8_t ewram_[0x40000] = {};
    uint8_t iwram_[0x8000]  = {};
    Mmio mmio_;
    uint8_t reserved_[0x3C00] = {};               // 0x04000400..0x04003FFF
    uint16_t palette_[0x200] = {};
    uint8_t vram_[0x10000]  = {};
    uint8_t oam_[0x400]     = {};
    std::vector<uint8_t> rom_;
    MemTraceFn traceFn_;

    void traceMem(uint32_t a, uint32_t v, int s, uint32_t pc, bool isWrite);
    bool inMmio(uint32_t a) const { return a >= 0x04000000 && a < 0x06000000; }
};

} // namespace gba
