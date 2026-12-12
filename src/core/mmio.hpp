#pragma once
// Step 03: table-driven MMIO registry.
//
// Every GBA I/O register (0x04000000..0x040003FF) is declared exactly once
// in mmio_table.inc (generated from the GBATEK "GBA I/O Map" section) with
// (address, size, access type, name, reset value). The Bus routes all IO
// accesses through this registry; unknown IO bytes read as 0xFF and writes
// are ignored (never crash, never assert — per plan Step 03 notes).
//
// Access semantics implemented here (device behaviour comes in Steps 06+):
//   RW — read/write storage (initialized with the reset value)
//   RO — writes ignored (e.g. VCOUNT, KEYINPUT)
//   WO — writes stored; reads return the stored value (stub: real hardware
//        gives open-bus garbage; documented deviation)
// Special cases documented by GBATEK:
//   KEYINPUT (0x04000130, R): live key state since Step 14 -- Bus::setKey
//          feeds setKeysRaw() (raw pressed bits, GBATEK "0=Pressed,
//          1=Released"); idle reproduces the historical 0x03FF readback.
//   IF (0x04000202): write-1-to-clear ("Write a 1 bit to reset (acknowledge)
//          the respective bit"). raiseIrq() lets devices (PPU, Step 06) set
//          flags; the CPU/Bus clears them by writing 1.
#include <cstdint>
#include <cstddef>

namespace gba {
    class Writer;
    class Reader;

enum class MmioAccess : uint8_t { RW = 0, RO = 1, WO = 2 };

struct MmioReg {
    uint32_t addr;        // absolute address (0x0400_0000 base)
    uint8_t  size;        // declared width in bytes: 1, 2 or 4
    MmioAccess access;
    const char* name;     // GBATEK name; "" for undocumented registers
    uint16_t reset;       // reset value (GBATEK-documented where available)
};

class Mmio {
public:
    static constexpr uint32_t kBase = 0x04000000u;
    static constexpr uint32_t kSize = 0x00000400u;

    Mmio();

    // Read `size` bytes (1..4) at `addr`. Returns false when the address is
    // outside the IO window (caller must not call this for those).
    bool read(uint32_t addr, uint8_t size, uint32_t* out) const;
    // Write `size` bytes (1..4). Per-byte access enforcement + IF write-1-to-
    // clear. Returns false only for addresses outside the IO window.
    bool write(uint32_t addr, uint8_t size, uint32_t val);

    // Device hook: set IF flag bits (OR). Used by the PPU from Step 06 on.
    void raiseIrq(uint16_t mask);

    // Step 14: live KEYINPUT state (raw pressed bits; Bus::setKey feeds it).
    void setKeysRaw(uint16_t raw) { keysRaw_ = raw; }

    const MmioReg* find(uint32_t addr) const;      // entry covering addr, or null
    const uint8_t* storage() const { return regs_; }
    static size_t regCount();                      // defined in mmio.cpp (table lives there)
    // Step 12: savestates (register storage; covered_ is rebuilt from the table).
    void saveState(Writer& w) const;
    bool loadState(Reader& rd);

private:
    uint8_t regs_[kSize];
    bool covered_[kSize];   // byte covered by a declared register
    uint16_t keysRaw_ = 0;  // Step 14: raw pressed KEYINPUT bits (0 = idle)
    static const MmioReg kTable[];

    bool inWindow(uint32_t a) const { return a >= kBase && a < kBase + kSize; }
    uint8_t readByte(uint32_t off) const;   // off = addr - kBase
    bool keyInputByte(uint32_t off, uint8_t* v) const;  // Step 14: live keys
    void writeByte(uint32_t off, uint8_t v);
};

} // namespace gba
