// bios_hle.cpp -- high-level emulation of the GBA BIOS SWI services.
//
// The emulator boots without a BIOS image: bios_shim.inc only provides the
// exception vectors (SWI vector 0x08 = `movs pc, lr`) and the standard IRQ
// dispatcher at 0x140. The SWI's *work* is done here, natively, at trap time
// (after enterException switched to SVC, before the shim returns). Results in
// r0-r3 therefore survive the shim's return.
//
// Before this file only SWI 6 (Div) existed; every other call silently did
// nothing. Retail games rely on many of them -- e.g. the m4a sound engine
// copies its mixer into IWRAM with CpuSet/CpuFastSet during init; without the
// copy the first sound IRQ jumped into zero-filled IWRAM (SpongeBob crash).
//
// Semantics follow GBATEK "BIOS Functions". Not emulated: SoftReset (0x00),
// the BIOS sound-driver calls (0x1A-0x1E, 0x20-0x2A; games ship their own
// m4a copy), MultiBoot (0x25) and HardReset (0x26) -- those stay no-ops.

#include "cpu.hpp"
#include "bus.hpp"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstdint>
#include <vector>

namespace gba {

namespace {
constexpr uint32_t BIOS_IF = 0x03007FF8u;    // BIOS interrupt-check flags (IntrWait)

inline int32_t s16(uint32_t v) { return (int32_t)(int16_t)(uint16_t)v; }

// BIOS ArcTan polynomial (GBATEK "ArcTan"): input tan in 1.14 fixed point,
// output angle 0..0x4000 for 0..pi/2 (signed for negative input).
int32_t biosArcTan(int32_t i) {
    int32_t a = -((i * i) >> 14);
    int32_t b = ((0xA9 * a) >> 14) + 0x390;
    b = ((b * a) >> 14) + 0x91C;
    b = ((b * a) >> 14) + 0xFB6;
    b = ((b * a) >> 14) + 0x16AA;
    b = ((b * a) >> 14) + 0x2081;
    b = ((b * a) >> 14) + 0x3651;
    b = ((b * a) >> 14) + 0xA2F9;
    return (i * b) >> 16;
}

// ArcTan2(x, y) -> 0..0xFFFF full-circle angle (GBATEK "ArcTan2").
uint32_t biosArcTan2(int32_t x, int32_t y) {
    if (y == 0) return x >= 0 ? 0u : 0x8000u;
    if (x == 0) return y >= 0 ? 0x4000u : 0xC000u;
    int32_t res;
    if (y >= 0) {
        if (x >= 0) {
            if (x >= y) res = biosArcTan((y << 14) / x);
            else        res = 0x4000 - biosArcTan((x << 14) / y);
        } else {
            if (-x >= y) res = biosArcTan((y << 14) / x) + 0x8000;
            else         res = 0x4000 - biosArcTan((x << 14) / y);
        }
    } else {
        if (x <= 0) {
            if (-x > -y) res = biosArcTan((y << 14) / x) + 0x8000;
            else         res = 0xC000 - biosArcTan((x << 14) / y);
        } else {
            if (x >= -y) res = biosArcTan((y << 14) / x) + 0x10000;
            else         res = 0xC000 - biosArcTan((x << 14) / y);
        }
    }
    return (uint32_t)res & 0xFFFFu;
}

// BIOS angles use the upper 8 bits of a 16-bit value (256 steps per circle).
inline double biosAngle(uint32_t theta) {
    return (double)((theta >> 8) & 0xFF) * (2.0 * 3.14159265358979323846 / 256.0);
}
} // namespace

// Write a decompressed byte stream to dst. VRAM variants must use 16-bit
// stores (8-bit VRAM writes behave differently on hardware).
static void storeOut(Bus& bus, uint32_t dst, const std::vector<uint8_t>& out,
                     bool vram, uint32_t pc) {
    if (!vram) {
        for (size_t i = 0; i < out.size(); i++) bus.write8(dst + (uint32_t)i, out[i], pc);
    } else {
        for (size_t i = 0; i < out.size(); i += 2) {
            uint16_t lo = out[i];
            uint16_t hi = (i + 1 < out.size()) ? out[i + 1] : 0;
            bus.write16((dst & ~1u) + (uint32_t)i, (uint16_t)(lo | (hi << 8)), pc);
        }
    }
}

void Cpu::hleSwi(uint32_t n, uint32_t swiAddr) {
    Bus& b = *bus;
    const uint32_t pc = swiAddr;
    // Diagnostic (env-gated, golden-safe): GBA_SWI_LOG=1 logs every call.
    static int swiLog = -1;
    if (swiLog < 0) { const char* e = std::getenv("GBA_SWI_LOG"); swiLog = (e && *e) ? 1 : 0; }
    if (swiLog && (n & 0xFF) != 0x05 && hleWaitAddr != swiAddr)
        std::fprintf(stderr, "[swi] %02x at %08x r0=%08x r1=%08x r2=%08x r3=%08x\n",
                     (unsigned)(n & 0xFF), swiAddr, r[0], r[1], r[2], r[3]);
    switch (n & 0xFF) {
    case 0x01: {   // RegisterRamReset(r0 flags)
        uint32_t f = r[0];
        auto clr = [&](uint32_t base, uint32_t len) {
            for (uint32_t a = 0; a < len; a += 4) b.write32(base + a, 0, pc);
        };
        if (f & 0x01) clr(0x02000000u, 0x40000u);
        if (f & 0x02) clr(0x03000000u, 0x7E00u);        // keeps the top 0x200 bytes
        if (f & 0x04) clr(0x05000000u, 0x400u);
        if (f & 0x08) clr(0x06000000u, 0x18000u);
        if (f & 0x10) clr(0x07000000u, 0x400u);
        break;
    }
    case 0x02:     // Halt
    case 0x03:     // Stop (approximated as Halt)
        halted = true;
        break;
    case 0x04:     // IntrWait(r0 discard, r1 mask)
    case 0x05: {   // VBlankIntrWait == IntrWait(1, 1)
        // A retry (this SWI re-executed after a halted wait) must not discard:
        // the flag that ended the wait was raised after the original call.
        const bool retry = (hleWaitAddr == swiAddr);
        hleWaitAddr = 0xFFFFFFFFu;
        if ((n & 0xFF) == 0x05) { r[0] = 1; r[1] = 1; }
        if (retry) r[0] = 0;
        // The BIOS forces IME=1 for the wait.
        b.write16(0x04000208u, 1, pc);
        uint16_t flags = b.read16(BIOS_IF, pc, false);
        if (r[0] & 1) {                     // discard flags raised before the call
            flags = (uint16_t)(flags & ~r[1]);
            b.write16(BIOS_IF, flags, pc);
        }
        if (flags & r[1]) {                 // already satisfied: acknowledge + return
            b.write16(BIOS_IF, (uint16_t)(flags & ~r[1]), pc);
            break;
        }
        // Not yet: halt, and re-execute this SWI after the IRQ was serviced
        // (the shim's movs pc,lr returns to the caller with its own CPSR.I, so
        // the pending IRQ is taken there and the user handler sets BIOS_IF).
        hleWaitAddr = swiAddr;              // marks the re-execution as a retry
        r[14] = swiAddr;                    // LR_svc -> the SWI instruction itself
        halted = true;
        break;
    }
    case 0x06: svcDiv(); break;            // Div
    case 0x07: {                           // DivArm: r0 = r1 / r0
        uint32_t t = r[0]; r[0] = r[1]; r[1] = t;
        svcDiv();
        break;
    }
    case 0x08: {   // Sqrt(r0) -> r0 (u16)
        uint32_t v = r[0], res = 0, bit = 1u << 30;
        while (bit > v) bit >>= 2;
        while (bit) {
            if (v >= res + bit) { v -= res + bit; res = (res >> 1) + bit; }
            else res >>= 1;
            bit >>= 2;
        }
        r[0] = res;
        break;
    }
    case 0x09: r[0] = (uint32_t)biosArcTan(s16(r[0])); break;            // ArcTan
    case 0x0A: r[0] = biosArcTan2(s16(r[0]), s16(r[1])); break;          // ArcTan2
    case 0x0B: {   // CpuSet(r0 src, r1 dst, r2 len|mode)
        uint32_t src = r[0], dst = r[1], cnt = r[2] & 0x1FFFFF;
        bool fill = (r[2] >> 24) & 1, word = (r[2] >> 26) & 1;
        if (word) {
            src &= ~3u; dst &= ~3u;
            uint32_t v = b.read32(src, pc, false);
            for (uint32_t i = 0; i < cnt; i++) {
                if (!fill) v = b.read32(src + i * 4, pc, false);
                b.write32(dst + i * 4, v, pc);
            }
        } else {
            src &= ~1u; dst &= ~1u;
            uint16_t v = b.read16(src, pc, false);
            for (uint32_t i = 0; i < cnt; i++) {
                if (!fill) v = b.read16(src + i * 2, pc, false);
                b.write16(dst + i * 2, v, pc);
            }
        }
        break;
    }
    case 0x0C: {   // CpuFastSet(r0 src, r1 dst, r2 len|mode): words, 8-word blocks
        uint32_t src = r[0] & ~3u, dst = r[1] & ~3u;
        uint32_t cnt = ((r[2] & 0x1FFFFF) + 7) & ~7u;
        bool fill = (r[2] >> 24) & 1;
        uint32_t v = b.read32(src, pc, false);
        for (uint32_t i = 0; i < cnt; i++) {
            if (!fill) v = b.read32(src + i * 4, pc, false);
            b.write32(dst + i * 4, v, pc);
        }
        break;
    }
    case 0x0D: r[0] = 0xBAAE187Fu; break;  // GetBiosChecksum (GBA retail BIOS)
    case 0x0E: {   // BgAffineSet(r0 src, r1 dst, r2 count)
        uint32_t src = r[0], dst = r[1];
        for (uint32_t i = 0; i < r[2]; i++, src += 20, dst += 16) {
            double ox = (int32_t)b.read32(src, pc, false) / 256.0;
            double oy = (int32_t)b.read32(src + 4, pc, false) / 256.0;
            double cx = s16(b.read16(src + 8, pc, false));
            double cy = s16(b.read16(src + 10, pc, false));
            double sx = s16(b.read16(src + 12, pc, false)) / 256.0;
            double sy = s16(b.read16(src + 14, pc, false)) / 256.0;
            double th = biosAngle(b.read16(src + 16, pc, false));
            double pa = std::cos(th) * sx, pb = -std::sin(th) * sx;
            double pc_ = std::sin(th) * sy, pd = std::cos(th) * sy;
            double dx = ox - (pa * cx + pb * cy), dy = oy - (pc_ * cx + pd * cy);
            b.write16(dst,      (uint16_t)(int16_t)(pa * 256), pc);
            b.write16(dst + 2,  (uint16_t)(int16_t)(pb * 256), pc);
            b.write16(dst + 4,  (uint16_t)(int16_t)(pc_ * 256), pc);
            b.write16(dst + 6,  (uint16_t)(int16_t)(pd * 256), pc);
            b.write32(dst + 8,  (uint32_t)(int32_t)(dx * 256), pc);
            b.write32(dst + 12, (uint32_t)(int32_t)(dy * 256), pc);
        }
        break;
    }
    case 0x0F: {   // ObjAffineSet(r0 src, r1 dst, r2 count, r3 dst stride)
        uint32_t src = r[0], dst = r[1], st = r[3];
        for (uint32_t i = 0; i < r[2]; i++, src += 8, dst += st * 4) {
            double sx = s16(b.read16(src, pc, false)) / 256.0;
            double sy = s16(b.read16(src + 2, pc, false)) / 256.0;
            double th = biosAngle(b.read16(src + 4, pc, false));
            b.write16(dst,          (uint16_t)(int16_t)(std::cos(th) * sx * 256), pc);
            b.write16(dst + st,     (uint16_t)(int16_t)(-std::sin(th) * sx * 256), pc);
            b.write16(dst + st * 2, (uint16_t)(int16_t)(std::sin(th) * sy * 256), pc);
            b.write16(dst + st * 3, (uint16_t)(int16_t)(std::cos(th) * sy * 256), pc);
        }
        break;
    }
    case 0x10: {   // BitUnPack(r0 src, r1 dst, r2 info)
        uint32_t src = r[0], dst = r[1] & ~3u, info = r[2];
        uint32_t len = b.read16(info, pc, false);
        uint32_t sw = b.read8(info + 2, pc, false), dw = b.read8(info + 3, pc, false);
        uint32_t off = b.read32(info + 4, pc, false);
        bool zeroFlag = (off >> 31) & 1; off &= 0x7FFFFFFFu;
        if (!sw || !dw || sw > 8 || dw > 32) break;
        uint32_t outWord = 0, outBits = 0, smask = (1u << sw) - 1;
        for (uint32_t i = 0; i < len; i++) {
            uint8_t byte = b.read8(src + i, pc, false);
            for (uint32_t bit = 0; bit < 8; bit += sw) {
                uint32_t v = (byte >> bit) & smask;
                if (v || zeroFlag) v += off;
                outWord |= (dw == 32 ? v : (v & ((1u << dw) - 1))) << outBits;
                outBits += dw;
                if (outBits >= 32) { b.write32(dst, outWord, pc); dst += 4; outWord = 0; outBits = 0; }
            }
        }
        break;
    }
    case 0x11:     // LZ77UnCompWram
    case 0x12: {   // LZ77UnCompVram
        uint32_t src = r[0];
        uint32_t hdr = b.read32(src & ~3u, pc, false);
        uint32_t size = hdr >> 8; src = (src & ~3u) + 4;
        std::vector<uint8_t> out; out.reserve(size);
        while (out.size() < size) {
            uint8_t flags = b.read8(src++, pc, false);
            for (int k = 0; k < 8 && out.size() < size; k++, flags <<= 1) {
                if (flags & 0x80) {
                    uint8_t b0 = b.read8(src++, pc, false), b1 = b.read8(src++, pc, false);
                    uint32_t len = (b0 >> 4) + 3, disp = (((b0 & 0xF) << 8) | b1) + 1;
                    for (uint32_t j = 0; j < len && out.size() < size; j++)
                        out.push_back(disp <= out.size() ? out[out.size() - disp] : 0);
                } else {
                    out.push_back(b.read8(src++, pc, false));
                }
            }
        }
        storeOut(b, r[1], out, (n & 0xFF) == 0x12, pc);
        break;
    }
    case 0x13: {   // HuffUnComp(r0 src, r1 dst)
        uint32_t src = r[0] & ~3u;
        uint32_t hdr = b.read32(src, pc, false);
        uint32_t bits = hdr & 0xF, size = hdr >> 8;
        if (bits != 4 && bits != 8) break;
        uint32_t treeSize = (b.read8(src + 4, pc, false) + 1) * 2;
        uint32_t root = src + 5, stream = src + 4 + treeSize;
        uint32_t dst = r[1] & ~3u, outWord = 0, outBits = 0, written = 0;
        uint32_t node = root; uint8_t nodeVal = b.read8(root, pc, false);
        while (written < size) {
            uint32_t word = b.read32(stream, pc, false); stream += 4;
            for (int k = 31; k >= 0 && written < size; k--) {
                uint32_t dir = (word >> k) & 1;
                uint32_t childBase = (node & ~1u) + ((nodeVal & 0x3F) + 1) * 2;
                uint32_t child = childBase + dir;
                bool leaf = dir ? (nodeVal & 0x40) : (nodeVal & 0x80);
                uint8_t cv = b.read8(child, pc, false);
                if (leaf) {
                    outWord |= (uint32_t)(cv & ((1u << bits) - 1)) << outBits;
                    outBits += bits;
                    if (outBits == 32) {
                        b.write32(dst, outWord, pc); dst += 4; written += 4;
                        outWord = 0; outBits = 0;
                    }
                    node = root; nodeVal = b.read8(root, pc, false);
                } else {
                    node = child; nodeVal = cv;
                }
            }
        }
        break;
    }
    case 0x14:     // RLUnCompWram
    case 0x15: {   // RLUnCompVram
        uint32_t src = r[0] & ~3u;
        uint32_t size = b.read32(src, pc, false) >> 8; src += 4;
        std::vector<uint8_t> out; out.reserve(size);
        while (out.size() < size) {
            uint8_t f = b.read8(src++, pc, false);
            if (f & 0x80) {
                uint32_t len = (f & 0x7F) + 3; uint8_t v = b.read8(src++, pc, false);
                for (uint32_t j = 0; j < len && out.size() < size; j++) out.push_back(v);
            } else {
                uint32_t len = (f & 0x7F) + 1;
                for (uint32_t j = 0; j < len && out.size() < size; j++)
                    out.push_back(b.read8(src++, pc, false));
            }
        }
        storeOut(b, r[1], out, (n & 0xFF) == 0x15, pc);
        break;
    }
    case 0x16:     // Diff8bitUnFilterWram
    case 0x17: {   // Diff8bitUnFilterVram
        uint32_t src = r[0] & ~3u;
        uint32_t size = b.read32(src, pc, false) >> 8; src += 4;
        std::vector<uint8_t> out(size);
        uint8_t acc = 0;
        for (uint32_t i = 0; i < size; i++) { acc = (uint8_t)(acc + b.read8(src + i, pc, false)); out[i] = acc; }
        storeOut(b, r[1], out, (n & 0xFF) == 0x17, pc);
        break;
    }
    case 0x18: {   // Diff16bitUnFilter
        uint32_t src = r[0] & ~3u, dst = r[1] & ~1u;
        uint32_t size = b.read32(src, pc, false) >> 8; src += 4;
        uint16_t acc = 0;
        for (uint32_t i = 0; i < size; i += 2) {
            acc = (uint16_t)(acc + b.read16(src + i, pc, false));
            b.write16(dst + i, acc, pc);
        }
        break;
    }
    case 0x19: {   // SoundBias(r0: 0 = level 0, else level 0x200) -- applied at once
        uint16_t cur = b.read16(0x04000088u, pc, false);
        b.write16(0x04000088u, (uint16_t)((cur & ~0x3FFu) | (r[0] ? 0x200u : 0u)), pc);
        break;
    }
    case 0x1F: {   // MidiKey2Freq(r0 WaveData*, r1 key, r2 fine) -> r0
        double base = (double)b.read32(r[0] + 4, pc, false);
        double e = (180.0 - (double)r[1] - (double)r[2] / 256.0) / 12.0;
        r[0] = (uint32_t)(base / std::pow(2.0, e));
        break;
    }
    default:
        break;     // not emulated: returns without effect
    }
}

} // namespace gba
