#pragma once
#include <cstdint>
#include <vector>
#include <string>
#include <functional>
#include "mmio.hpp"
#include "dma.hpp"
#include "timers.hpp"
#include "cart_save.hpp"

namespace gba {
    class Writer;
    class Reader;

class Ppu;  // Step 06: PPU hooks into the IO window (DISPSTAT/VCOUNT).
class Apu;  // Step 10: APU serves the sound MMIO window 0x4000600-0x400063F.

// MMIO/trace callback: (addr, value, size, pc)
using MemTraceFn = std::function<void(uint32_t addr, uint32_t val, int size, uint32_t pc, bool isWrite)>;

class Bus {
public:
    Bus() : dma_(this), timers_(this) {}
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
    // Step 06: HALT mode. A write to HALTCNT (0x04000301, bit0=0) latches a
    // halt request; the CPU consumes it at its next instruction boundary
    // (Cpu::step) and pauses until (IE & IF) != 0. GBATEK "Low Power Mode".
    void requestHalt() { haltReq_ = true; }
    bool consumeHalt() { bool b = haltReq_; haltReq_ = false; return b; }
    uint16_t* palette() { return palette_; }     // 0x05000000
    uint8_t* vram()  { return vram_; }           // 0x06000000, 96K (flat, no mirror)
    uint8_t* oam()   { return oam_; }            // 0x07000000
    uint8_t* romPtr() { return rom_.data(); }    // 0x08000000 (mirrored to 32M)
    size_t romSize() const { return rom_.size(); }

    void setMemTrace(MemTraceFn fn) { traceFn_ = std::move(fn); }
    // Step 06: attach the PPU so the Bus can serve live DISPSTAT flags and
    // VCOUNT. Null -> the MMIO registry answers those addresses directly.
    void attachPpu(Ppu* p) { ppu_ = p; }
    // Step 10: attach the APU so the Bus routes the sound MMIO window to it
    // (takes precedence over the generic registry, whose sound entries are at
    // wrong addresses).  Null -> sound writes fall through to the registry.
    void attachApu(Apu* a) { apu_ = a; }
    // Step 11: cartridge backup media (SRAM/Flash/EEPROM + .sav persistence).
    CartSave& cartSave() { return cartSave_; }
    // Step 06: DMA engine (pulled forward from Step 09 -- see dma.hpp).
    Dma& dma() { return dma_; }
    // Step 06: timer block (pulled forward from Step 08 -- see timers.hpp).
    // The frame loop must call stepTimers() with every CPU cycle slice.
    Timers& timers() { return timers_; }
    void stepTimers(uint64_t cycles) { timers_.step(cycles); }
    // Step 10: sound-timer overflow -> APU FIFO replay (one signed-8-bit
    // sample per overflow of the FIFO's selected timer; GBATEK "DMA-Sound
    // Playback Procedure").  which = timer index (0=TM0, 1=TM1 matter).
    void soundTimerOverflow(int which);
    // Step 14: live KEYINPUT (GBATEK 0x04000130, halfword R, 0=pressed).
    // keyMask uses the GBA_KEY_* bits from gba.h. Transient input -- NOT
    // part of savestates (held keys are not machine state). Idle (nothing
    // pressed) reproduces the historical 0x03FF readback exactly.
    void setKey(uint16_t keyMask, bool pressed) {
        if (pressed) keys_ |= keyMask;
        else keys_ = (uint16_t)(keys_ & (uint16_t)~keyMask);
        mmio_.setKeysRaw(keys_);
    }
    uint16_t keys() const { return keys_; }

    // Step 12: savestates (memory + MMIO + DMA + timers + cart + halt).
    void saveState(Writer& w) const;
    bool loadState(Reader& rd);

private:
    uint8_t ewram_[0x40000] = {};
    uint8_t iwram_[0x8000]  = {};
    Mmio mmio_;
    uint8_t reserved_[0x3C00] = {};               // 0x04000400..0x04003FFF
    uint16_t palette_[0x200] = {};
    uint8_t vram_[0x18000]  = {};           // 0x06000000, 96K (Step 06: OBJ tiles + bitmaps)
    uint8_t oam_[0x400]     = {};
    std::vector<uint8_t> rom_;
    MemTraceFn traceFn_;
    Ppu* ppu_ = nullptr;                    // Step 06 (optional)
    Apu* apu_ = nullptr;                       // Step 10 (optional)
    CartSave cartSave_;                        // Step 11: SRAM/Flash/EEPROM + .sav
    bool haltReq_ = false;                  // Step 06: HALTCNT write latch
    uint16_t keys_ = 0;                     // Step 14: raw pressed KEYINPUT bits
    Dma dma_;                               // Step 06 (owns Bus* backref)
    Timers timers_;                         // Step 06 (owns Bus* backref)

    void traceMem(uint32_t a, uint32_t v, int s, uint32_t pc, bool isWrite);
    bool inMmio(uint32_t a) const { return a >= 0x04000000 && a < 0x06000000; }
};

} // namespace gba
