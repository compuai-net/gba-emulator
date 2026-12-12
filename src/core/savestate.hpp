#pragma once
// Step 12: versioned savestates -- serialize/restore the ENTIRE machine state.
//
// Format (little-endian, field-by-field; no struct memcpy, so no host padding
// or endianness portability concerns):
//
//   magic[8]   "GBASTATE"
//   u32         version          (kVersion == 2)
//   per module: u32 payloadLen | payload bytes   (CPU, BUS, PPU, APU)
//
// The length-prefixed sections let a future version add/skip modules without
// mis-parsing; the version field is the hard compatibility gate.  Loading a
// file with a wrong magic, wrong version, a truncated section, or a malformed
// field FAILS LOUDLY (load() returns false and sets *err) -- it never silently
// corrupts state (plan Step 12 acceptance).
//
// What is NOT serialized:
//   * the cartridge ROM -- reloaded from --rom before the run (immutable);
//   * runtime pointers / callbacks -- Cpu::bus, Ppu::bus_, Apu::bus_,
//     Dma::bus_, Timers::bus_, Bus::traceFn_, Cpu::traceInstr.  These are
//     re-wired at construction and survive a load into the same machine.
//
// Each module exposes saveState(Writer&) / loadState(Reader&); the member
// implementations live in savestate.cpp (they are still class members, so they
// may touch private state).  The orchestrator save()/load() below drives them.
#include <cstdint>
#include <cstddef>
#include <string>
#include <vector>

namespace gba {

class Bus;
class Cpu;
class Ppu;
class Apu;

// --- minimal binary (de)serialization helpers -----------------------------
class Writer {
public:
    std::vector<uint8_t> buf;
    void u8 (uint8_t  v) { buf.push_back(v); }
    void i8 (int8_t   v) { buf.push_back((uint8_t)v); }
    void u16(uint16_t v) { buf.push_back(v & 0xFF); buf.push_back((v >> 8) & 0xFF); }
    void i16(int16_t  v) { u16((uint16_t)v); }
    void u32(uint32_t v) { for (int i = 0; i < 4; i++) buf.push_back((v >> (8 * i)) & 0xFF); }
    void i32(int32_t  v) { u32((uint32_t)v); }
    void u64(uint64_t v) { for (int i = 0; i < 8; i++) buf.push_back((v >> (8 * i)) & 0xFF); }
    void i64(int64_t  v) { u64((uint64_t)v); }
    void bytes(const void* p, size_t n) {
        const uint8_t* b = (const uint8_t*)p;
        for (size_t i = 0; i < n; i++) buf.push_back(b[i]);
    }
};

class Reader {
public:
    const uint8_t* d;
    size_t n;
    size_t p = 0;
    bool ok = true;
    std::string err;
    Reader(const uint8_t* d_, size_t n_) : d(d_), n(n_) {}
    void fail(const std::string& m) { if (ok) { ok = false; err = m; } }
    bool good() const { return ok && p <= n; }
    uint8_t u8() {
        if (p + 1 > n) { fail("truncated u8"); return 0; }
        return d[p++];
    }
    int8_t i8() { return (int8_t)u8(); }
    uint16_t u16() {
        if (p + 2 > n) { fail("truncated u16"); return 0; }
        uint16_t v = (uint16_t)d[p] | ((uint16_t)d[p + 1] << 8); p += 2; return v;
    }
    int16_t i16() { return (int16_t)u16(); }
    uint32_t u32() {
        if (p + 4 > n) { fail("truncated u32"); return 0; }
        uint32_t v = 0; for (int i = 0; i < 4; i++) v |= (uint32_t)d[p + i] << (8 * i);
        p += 4; return v;
    }
    int32_t i32() { return (int32_t)u32(); }
    uint64_t u64() {
        if (p + 8 > n) { fail("truncated u64"); return 0; }
        uint64_t v = 0; for (int i = 0; i < 8; i++) v |= (uint64_t)d[p + i] << (8 * i);
        p += 8; return v;
    }
    int64_t i64() { return (int64_t)u64(); }
    void bytes(void* out, size_t len) {
        if (p + len > n) { fail("truncated bytes"); p = n; return; }
        uint8_t* o = (uint8_t*)out;
        for (size_t i = 0; i < len; i++) o[i] = d[p + i];
        p += len;
    }
};

namespace savestate {

constexpr uint32_t kVersion = 2;   // v2: Cpu spBank[] (Step 14b SP banking)

// Serialize the full machine state into a versioned blob.
void save(Bus& bus, Cpu& cpu, Ppu& ppu, Apu& apu, Writer& w);

// Load from a blob.  Returns false (and sets *err) on bad magic, wrong
// version, truncation, or any malformed field -- never silent.
bool load(Bus& bus, Cpu& cpu, Ppu& ppu, Apu& apu,
          const std::vector<uint8_t>& in, std::string* err);

// File helpers.
bool saveFile(const std::string& path, Bus& bus, Cpu& cpu, Ppu& ppu, Apu& apu,
              std::string* err);
bool loadFile(const std::string& path, Bus& bus, Cpu& cpu, Ppu& ppu, Apu& apu,
              std::string* err);

} // namespace savestate
} // namespace gba
