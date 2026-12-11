#include "mmio.hpp"
#include <cstring>

namespace gba {

// Table lives in the generated include (one entry per GBATEK register).
#include "mmio_table.inc"

size_t Mmio::regCount() { return sizeof(kTable) / sizeof(kTable[0]); }

Mmio::Mmio() {
    // 1) zero storage, 2) mark coverage, 3) apply reset values.
    memset(regs_, 0, sizeof(regs_));
    memset(covered_, 0, sizeof(covered_));
    for (const MmioReg& r : kTable) {
        uint32_t off = r.addr - kBase;
        for (uint8_t i = 0; i < r.size; i++) {
            covered_[off + i] = true;
            regs_[off + i] = (uint8_t)(r.reset >> (8 * i));   // little-endian
        }
    }
}

const MmioReg* Mmio::find(uint32_t addr) const {
    if (!inWindow(addr)) return nullptr;
    for (const MmioReg& r : kTable) {
        if (addr >= r.addr && addr < r.addr + r.size) return &r;
    }
    return nullptr;
}

// KEYINPUT idle state (GBATEK: 0=Pressed, 1=Released, bits 10-15 unused):
// byte0 = 0xFF (A,B,Select,Start,Right,Left,Up,Down released),
// byte1 = 0x03 (R,L released; bits 10-15 read as 0).
static bool keyInputByte(uint32_t off, uint8_t* v) {
    if (off == 0x130) { *v = 0xFF; return true; }
    if (off == 0x131) { *v = 0x03; return true; }
    return false;
}

uint8_t Mmio::readByte(uint32_t off) const {
    uint8_t v;
    if (keyInputByte(off, &v)) return v;
    // Undeclared IO byte: 0xFF-ish default, never crash (Step 03 plan notes).
    if (!covered_[off]) return 0xFFu;
    return regs_[off];
}

bool Mmio::read(uint32_t addr, uint8_t size, uint32_t* out) const {
    if (!inWindow(addr)) return false;
    uint32_t v = 0;
    for (uint8_t i = 0; i < size; i++) {
        uint32_t a = addr + i;
        uint8_t b = inWindow(a) ? readByte(a - kBase) : 0xFFu;
        v |= (uint32_t)b << (8 * i);
    }
    *out = v;
    return true;
}

void Mmio::writeByte(uint32_t off, uint8_t v) {
    // IF (0x04000202): write-1-to-clear (GBATEK).
    if (off >= 0x202 && off < 0x204) {
        regs_[off] &= (uint8_t)~v;
        return;
    }
    const MmioReg* r = find(kBase + off);
    if (r && r->access == MmioAccess::RO) return;   // RO: ignore writes
    regs_[off] = v;
}

bool Mmio::write(uint32_t addr, uint8_t size, uint32_t val) {
    if (!inWindow(addr)) return false;
    for (uint8_t i = 0; i < size; i++) {
        uint32_t a = addr + i;
        if (!inWindow(a)) continue;
        uint32_t off = a - kBase;
        if (!covered_[off]) continue;               // unknown IO: drop write
        writeByte(off, (uint8_t)(val >> (8 * i)));
    }
    return true;
}

void Mmio::raiseIrq(uint16_t mask) {
    regs_[0x202] |= (uint8_t)(mask & 0xFF);
    regs_[0x203] |= (uint8_t)(mask >> 8);
}

} // namespace gba
