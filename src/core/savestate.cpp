// Step 12: savestate member implementations + orchestrator.
//
// The saveState/loadState member functions are defined HERE (not in each
// module's .cpp) so the whole (de)serialization lives in one auditable place.
// They are still class members, so they may touch private state.  Every field
// is written explicitly (little-endian, fixed width) -- no struct memcpy -- so
// the blob has no host padding / endianness surprises and a round-trip is a
// byte-for-byte identity on the machine state.
#include "savestate.hpp"
#include "bus.hpp"
#include "cpu.hpp"
#include "ppu.hpp"
#include "apu.hpp"
#include <cstring>
#include <cstdio>

namespace gba {

// ============================ Cpu =========================================
void Cpu::saveState(Writer& w) const {
    for (int i = 0; i < 16; i++) w.u32(r[i]);
    w.u32(cpsr);
    w.u8(thumb ? 1 : 0);
    w.u64(cycles);
    for (int i = 0; i < 6; i++) w.u32(spsrBank[i]);
    for (int i = 0; i < 6; i++) w.u32(r14Bank[i]);
    for (int i = 0; i < 6; i++) w.u32(spBank[i]);   // Step 14b: per-mode SP bank
    w.u8((ime ? 1 : 0) | (eiPending ? 2 : 0) | (halted ? 4 : 0));
    w.u32(vectorBase);
}
bool Cpu::loadState(Reader& rd) {
    for (int i = 0; i < 16; i++) r[i] = rd.u32();
    cpsr = rd.u32();
    thumb = (rd.u8() & 1) != 0;
    cycles = rd.u64();
    for (int i = 0; i < 6; i++) spsrBank[i] = rd.u32();
    for (int i = 0; i < 6; i++) r14Bank[i] = rd.u32();
    for (int i = 0; i < 6; i++) spBank[i] = rd.u32();   // Step 14b
    uint8_t f = rd.u8();
    ime = (f & 1) != 0; eiPending = (f & 2) != 0; halted = (f & 4) != 0;
    vectorBase = rd.u32();
    return rd.ok;
}

// ============================ Mmio ========================================
void Mmio::saveState(Writer& w) const { w.bytes(regs_, kSize); }
bool Mmio::loadState(Reader& rd) {
    rd.bytes(regs_, kSize);   // covered_ is rebuilt from the table in the ctor
    return rd.ok;
}

// ============================ Dma =========================================
void Dma::saveState(Writer& w) const {
    for (int i = 0; i < 4; i++) {
        const DmaChannel& c = ch_[i];
        w.u32(c.sad); w.u32(c.dad); w.u16(c.cntL); w.u16(c.cntH);
        w.u8(c.queued ? 1 : 0);
    }
}
bool Dma::loadState(Reader& rd) {
    for (int i = 0; i < 4; i++) {
        DmaChannel& c = ch_[i];
        c.sad = rd.u32(); c.dad = rd.u32(); c.cntL = rd.u16(); c.cntH = rd.u16();
        c.queued = (rd.u8() & 1) != 0;
    }
    return rd.ok;
}

// ============================ Timers ======================================
void Timers::saveState(Writer& w) const {
    for (int i = 0; i < 4; i++) w.u64(ovfTotal[i]);
    for (int i = 0; i < 4; i++) {
        const Timer& t = t_[i];
        w.u16(t.reload); w.u16(t.ctrl); w.u16(t.counter);
        w.u64(t.acc); w.u64(t.overflows);
    }
}
bool Timers::loadState(Reader& rd) {
    for (int i = 0; i < 4; i++) ovfTotal[i] = rd.u64();
    for (int i = 0; i < 4; i++) {
        Timer& t = t_[i];
        t.reload = rd.u16(); t.ctrl = rd.u16(); t.counter = rd.u16();
        t.acc = rd.u64(); t.overflows = rd.u64();
    }
    return rd.ok;
}

// ============================ CartSave ====================================
void CartSave::saveState(Writer& w) const {
    w.u8((uint8_t)media_);
    w.u32(size_);
    w.u8((forced_ ? 1 : 0) | (detected_ ? 2 : 0) | (loaded_ ? 4 : 0) | (dirty_ ? 8 : 0));
    w.u8(cartCnt_);
    w.u8(bank_);
    w.u8((idMode_ ? 1 : 0) | (writeMode_ ? 2 : 0) | (eraseMode_ ? 4 : 0) | (bankMode_ ? 8 : 0));
    w.i32(flashState_);
    w.u8(eepCmd_); w.u32(eepAddr_); w.u8(eepAddrGot_); w.u64(eepData_); w.u8(eepDataGot_);
    w.i32(eepState_);
    w.u64((uint64_t)eepRespPos_);
    w.u8(eepReady_ ? 1 : 0);
    auto vec = [&w](const std::vector<uint8_t>& v) {
        w.u32((uint32_t)v.size());
        w.bytes(v.data(), v.size());
    };
    vec(sram_); vec(flash_); vec(eeprom_); vec(eepResp_);
}
bool CartSave::loadState(Reader& rd) {
    media_ = (CartMedia)rd.u8();
    size_ = rd.u32();
    uint8_t f = rd.u8();
    forced_ = (f & 1) != 0; detected_ = (f & 2) != 0; loaded_ = (f & 4) != 0; dirty_ = (f & 8) != 0;
    cartCnt_ = rd.u8();
    bank_ = rd.u8();
    f = rd.u8();
    idMode_ = (f & 1) != 0; writeMode_ = (f & 2) != 0; eraseMode_ = (f & 4) != 0; bankMode_ = (f & 8) != 0;
    flashState_ = rd.i32();
    eepCmd_ = rd.u8(); eepAddr_ = rd.u32(); eepAddrGot_ = rd.u8();
    eepData_ = rd.u64(); eepDataGot_ = rd.u8();
    eepState_ = rd.i32();
    eepRespPos_ = (size_t)rd.u64();
    eepReady_ = (rd.u8() & 1) != 0;
    auto vec = [&rd](std::vector<uint8_t>& v) {
        uint32_t n = rd.u32();
        if (!rd.ok) { v.clear(); return; }
        if (rd.p + n > rd.n) { rd.fail("cart vector overruns buffer"); v.clear(); return; }
        v.assign(n, 0);
        rd.bytes(v.data(), n);
    };
    vec(sram_); vec(flash_); vec(eeprom_); vec(eepResp_);
    return rd.ok;
}

// ============================ Bus =========================================
void Bus::saveState(Writer& w) const {
    w.bytes(ewram_, sizeof(ewram_));
    w.bytes(iwram_, sizeof(iwram_));
    w.bytes(reserved_, sizeof(reserved_));
    w.bytes(palette_, sizeof(palette_));
    w.bytes(vram_, sizeof(vram_));
    w.bytes(oam_, sizeof(oam_));
    mmio_.saveState(w);
    w.u8(haltReq_ ? 1 : 0);
    dma_.saveState(w);
    timers_.saveState(w);
    cartSave_.saveState(w);
    // rom_ is intentionally NOT serialized (reloaded from --rom; immutable).
}
bool Bus::loadState(Reader& rd) {
    rd.bytes(ewram_, sizeof(ewram_));
    rd.bytes(iwram_, sizeof(iwram_));
    rd.bytes(reserved_, sizeof(reserved_));
    rd.bytes(palette_, sizeof(palette_));
    rd.bytes(vram_, sizeof(vram_));
    rd.bytes(oam_, sizeof(oam_));
    if (!mmio_.loadState(rd)) return false;
    haltReq_ = (rd.u8() & 1) != 0;
    if (!dma_.loadState(rd)) return false;
    if (!timers_.loadState(rd)) return false;
    if (!cartSave_.loadState(rd)) return false;
    return rd.ok;
}

// ============================ Ppu =========================================
void Ppu::saveState(Writer& w) const {
    w.bytes(fb_, sizeof(fb_));
    w.i32(line_); w.i32(cyc_); w.u32(total_); w.u16(flags_);
    w.u8((irqDone_ ? 1 : 0) | (flagDone_ ? 2 : 0));
}
bool Ppu::loadState(Reader& rd) {
    rd.bytes(fb_, sizeof(fb_));
    line_ = rd.i32(); cyc_ = rd.i32(); total_ = rd.u32(); flags_ = rd.u16();
    uint8_t f = rd.u8();
    irqDone_ = (f & 1) != 0; flagDone_ = (f & 2) != 0;
    return rd.ok;
}

// ============================ Apu =========================================
void Apu::saveState(Writer& w) const {
    w.u16(sndCntL_); w.u16(sndCntH_); w.u16(sndCntX_); w.u16(sndBias_);
    w.u8(masterEn_ ? 1 : 0); w.u8(onFlags_);
    for (int i = 0; i < 16; i++) w.u16(chCnt_[i]);
    auto fifo = [&w](const SoundFifo& f) {
        w.bytes(f.data.data(), f.data.size());
        w.u32(f.head); w.u32(f.tail); w.u32(f.count);
    };
    fifo(fifoA_); fifo(fifoB_);
    w.i16(fifoCurA_); w.i16(fifoCurB_);
    w.u64(sampleCount_);
    auto env = [&w](const PsgEnv& e) {
        w.u8(e.period); w.u8(e.dir); w.u8(e.init); w.u8(e.vol); w.u32(e.acc);
    };
    auto len = [&w](const PsgLen& l) {
        w.u8(l.value); w.u8(l.flag ? 1 : 0); w.u32(l.acc);
    };
    auto tone = [&w, env, len](const PsgTone& t) {
        w.u16(t.freq); w.u8(t.duty);
        env(t.env); len(t.len);
        w.u8((t.started ? 1 : 0) | (t.off ? 2 : 0));
        w.u32(t.phase); w.u32(t.toneInc);
        w.u8(t.sweepShift); w.u8(t.sweepTime); w.u8(t.sweepDir); w.u32(t.sweepAcc);
    };
    tone(ch1_); tone(ch2_);
    {   // CH3
        const PsgCh3& c = ch3_;
        w.u8((c.enabled ? 1 : 0) | (c.twoBanks ? 2 : 0) | (c.lengthFlag ? 4 : 0) | (c.forceVol ? 8 : 0));
        w.u8(c.bank); w.u8(c.length); w.u8(c.volSel); w.u16(c.rate);
        w.u8((c.started ? 1 : 0) | (c.off ? 2 : 0));
        len(c.len);
        w.u32(c.lengthAcc); w.u32(c.digitAcc); w.u32(c.digitInc);
        w.u64(c.shLo); w.u64(c.shHi);
        w.u8(c.curBank); w.u32(c.digitsPlayed);
        w.bytes(c.waveRam_, sizeof(c.waveRam_));
    }
    {   // CH4
        const PsgCh4& c = ch4_;
        w.u8(c.divR);
        w.u8((c.width7 ? 1 : 0) | (c.started ? 2 : 0) | (c.off ? 4 : 0));
        w.u8(c.shiftS);
        env(c.env); len(c.len);
        w.u32(c.lengthAcc); w.u32(c.noiseAcc); w.u32(c.noiseInc);
        w.u16(c.lfsr); w.u8(c.noiseOut);
    }
}
bool Apu::loadState(Reader& rd) {
    sndCntL_ = rd.u16(); sndCntH_ = rd.u16(); sndCntX_ = rd.u16(); sndBias_ = rd.u16();
    masterEn_ = (rd.u8() & 1) != 0; onFlags_ = rd.u8();
    for (int i = 0; i < 16; i++) chCnt_[i] = rd.u16();
    auto fifo = [&rd](SoundFifo& f) {
        rd.bytes(f.data.data(), f.data.size());
        f.head = rd.u32(); f.tail = rd.u32(); f.count = rd.u32();
    };
    fifo(fifoA_); fifo(fifoB_);
    fifoCurA_ = rd.i16(); fifoCurB_ = rd.i16();
    sampleCount_ = rd.u64();
    auto env = [&rd](PsgEnv& e) {
        e.period = rd.u8(); e.dir = rd.u8(); e.init = rd.u8(); e.vol = rd.u8(); e.acc = rd.u32();
    };
    auto len = [&rd](PsgLen& l) {
        l.value = rd.u8(); l.flag = (rd.u8() & 1) != 0; l.acc = rd.u32();
    };
    auto tone = [&rd, env, len](PsgTone& t) {
        t.freq = rd.u16(); t.duty = rd.u8();
        env(t.env); len(t.len);
        uint8_t f = rd.u8(); t.started = (f & 1) != 0; t.off = (f & 2) != 0;
        t.phase = rd.u32(); t.toneInc = rd.u32();
        t.sweepShift = rd.u8(); t.sweepTime = rd.u8(); t.sweepDir = rd.u8(); t.sweepAcc = rd.u32();
    };
    tone(ch1_); tone(ch2_);
    {   // CH3
        PsgCh3& c = ch3_;
        uint8_t f = rd.u8();
        c.enabled = (f & 1) != 0; c.twoBanks = (f & 2) != 0;
        c.lengthFlag = (f & 4) != 0; c.forceVol = (f & 8) != 0;
        c.bank = rd.u8(); c.length = rd.u8(); c.volSel = rd.u8(); c.rate = rd.u16();
        f = rd.u8(); c.started = (f & 1) != 0; c.off = (f & 2) != 0;
        len(c.len);
        c.lengthAcc = rd.u32(); c.digitAcc = rd.u32(); c.digitInc = rd.u32();
        c.shLo = rd.u64(); c.shHi = rd.u64();
        c.curBank = rd.u8(); c.digitsPlayed = rd.u32();
        rd.bytes(c.waveRam_, sizeof(c.waveRam_));
    }
    {   // CH4
        PsgCh4& c = ch4_;
        c.divR = rd.u8();
        uint8_t f = rd.u8();
        c.width7 = (f & 1) != 0; c.started = (f & 2) != 0; c.off = (f & 4) != 0;
        c.shiftS = rd.u8();
        env(c.env); len(c.len);
        c.lengthAcc = rd.u32(); c.noiseAcc = rd.u32(); c.noiseInc = rd.u32();
        c.lfsr = rd.u16(); c.noiseOut = rd.u8();
    }
    return rd.ok;
}

// ============================ orchestrator ================================
namespace savestate {

static const char kMagic[8] = { 'G','B','A','S','T','A','T','E' };

void save(Bus& bus, Cpu& cpu, Ppu& ppu, Apu& apu, Writer& w) {
    w.bytes(kMagic, 8);
    w.u32(kVersion);
    auto emit = [&w](const std::vector<uint8_t>& payload) {
        w.u32((uint32_t)payload.size());
        w.bytes(payload.data(), payload.size());
    };
    { Writer s; cpu.saveState(s); emit(s.buf); }
    { Writer s; bus.saveState(s); emit(s.buf); }
    { Writer s; ppu.saveState(s); emit(s.buf); }
    { Writer s; apu.saveState(s); emit(s.buf); }
}

bool load(Bus& bus, Cpu& cpu, Ppu& ppu, Apu& apu,
          const std::vector<uint8_t>& in, std::string* err) {
    auto fail = [&](const std::string& m) -> bool { if (err) *err = m; return false; };
    if (in.size() < 12) return fail("savestate: header truncated");
    Reader r(in.data(), in.size());
    char magic[8];
    r.bytes(magic, 8);
    if (memcmp(magic, kMagic, 8) != 0)
        return fail("savestate: bad magic -- not a GBA savestate");
    uint32_t ver = r.u32();
    if (!r.ok) return fail("savestate: truncated version field");
    if (ver != kVersion)
        return fail("savestate: version mismatch (file=" + std::to_string(ver) +
                    ", expected=" + std::to_string(kVersion) + ") -- refusing to load");
    auto readSection = [&](const char* name, auto&& fn) -> bool {
        uint32_t len = r.u32();
        if (!r.ok)
            return fail(std::string("savestate: truncated section length (") + name + ")");
        if (r.p + len > r.n)
            return fail(std::string("savestate: section '") + name + "' overruns buffer");
        Reader sub(r.d + r.p, len);
        r.p += len;
        if (!fn(sub)) {
            std::string m = sub.ok
                ? (std::string("savestate: module rejected section '") + name + "'")
                : (std::string("savestate: section '") + name + "': " + sub.err);
            return fail(m);
        }
        if (!sub.ok)
            return fail(std::string("savestate: section '") + name + "' incomplete: " + sub.err);
        return true;
    };
    if (!readSection("cpu", [&](Reader& s) { return cpu.loadState(s); })) return false;
    if (!readSection("bus", [&](Reader& s) { return bus.loadState(s); })) return false;
    if (!readSection("ppu", [&](Reader& s) { return ppu.loadState(s); })) return false;
    if (!readSection("apu", [&](Reader& s) { return apu.loadState(s); })) return false;
    return true;
}

bool saveFile(const std::string& path, Bus& bus, Cpu& cpu, Ppu& ppu, Apu& apu,
              std::string* err) {
    Writer w;
    save(bus, cpu, ppu, apu, w);
    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) { if (err) *err = "savestate: cannot open '" + path + "' for write"; return false; }
    size_t wn = std::fwrite(w.buf.data(), 1, w.buf.size(), f);
    std::fclose(f);
    if (wn != w.buf.size()) { if (err) *err = "savestate: short write to '" + path + "'"; return false; }
    return true;
}

bool loadFile(const std::string& path, Bus& bus, Cpu& cpu, Ppu& ppu, Apu& apu,
              std::string* err) {
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) { if (err) *err = "savestate: cannot open '" + path + "' for read"; return false; }
    std::vector<uint8_t> buf;
    uint8_t chunk[65536];
    size_t n;
    while ((n = std::fread(chunk, 1, sizeof(chunk), f)) > 0)
        buf.insert(buf.end(), chunk, chunk + n);
    std::fclose(f);
    return load(bus, cpu, ppu, apu, buf, err);
}

} // namespace savestate
} // namespace gba
