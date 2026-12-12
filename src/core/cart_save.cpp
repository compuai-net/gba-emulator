// Step 11: cartridge backup media implementation (see cart_save.hpp).
#include "cart_save.hpp"
#include <algorithm>
#include <cstdio>
#include <cstring>

namespace gba {

const char* cartMediaName(CartMedia m) {
    switch (m) {
    case CartMedia::None:      return "none";
    case CartMedia::Sram:      return "sram";
    case CartMedia::Flash:     return "flash";
    case CartMedia::Eeprom4K:  return "eeprom4k";
    case CartMedia::Eeprom8K:  return "eeprom8k";
    }
    return "?";
}

CartMedia cartMediaParse(const std::string& s) {
    if (s == "sram")     return CartMedia::Sram;
    if (s == "flash")    return CartMedia::Flash;
    if (s == "eeprom" || s == "eeprom4k" || s == "4k") return CartMedia::Eeprom4K;
    if (s == "eeprom8k" || s == "8k")                  return CartMedia::Eeprom8K;
    return CartMedia::None;   // "" / "auto" / "none" / unknown
}

// CFI command-sequence states.
enum FlashState {
    FS_IDLE = 0,      // no command in progress
    FS_AA1,           // AA @ 0x5555 seen; awaiting 55 @ 0x2AAA
    FS_READY,         // AA/55 seen; next write @ 0x5555 is a command
    FS_ERASE_AA,      // after 0x80: awaiting AA @ 0x5555
    FS_ERASE_AA1,     // erase: AA @ 0x5555 seen; awaiting 55 @ 0x2AAA
    FS_ERASE_CMD,     // erase: AA/55 seen; next: 10 @ 0x5555 or 30 @ sector
};

// EEPROM bitstream states.
enum EepState {
    EE_IDLE = 0,      // expecting the first bit of a 2-bit command
    EE_CMD1,          // first command bit collected
    EE_ADDR,          // collecting address bits (MSB first)
    EE_DATA,          // write: collecting 64 data bits (MSB first)
    EE_RD_TERM,       // read request: consume the trailing "0"
};

void CartSave::forceMedia(CartMedia m, uint32_t sizeHint) {
    media_ = m;
    forced_ = true;
    detected_ = true;
    bank_ = 0; idMode_ = false; flashState_ = FS_IDLE;
    writeMode_ = eraseMode_ = bankMode_ = false;
    eepState_ = EE_IDLE; eepReady_ = false;
    switch (m) {
    case CartMedia::Sram:     size_ = sizeHint ? sizeHint : kSramDefault;  break;
    case CartMedia::Flash:    size_ = sizeHint ? sizeHint : kFlashDefault; break;
    case CartMedia::Eeprom4K: size_ = 512;  break;
    case CartMedia::Eeprom8K: size_ = 8192; break;
    default:                  size_ = 0;    break;
    }
    ensureStore();
}

void CartSave::sniff(uint32_t addr) {
    if (detected_ || loaded_ || forced_) return;
    detected_ = true;
    if (addr >= 0x0DFFFF00u && addr < 0x0E000000u) {
        // DMA3 bitstream window: the chip is an EEPROM.  4K vs 8K cannot be
        // told apart from a window access (GBATEK: no autodection) -> 4Kbit.
        forceMedia(CartMedia::Eeprom4K);
        return;
    }
    const uint32_t off = addr & 0xFFFFu;
    if (off == 0x5555u || off == 0x2AAAu) forceMedia(CartMedia::Flash);
    else                                  forceMedia(CartMedia::Sram);
}

void CartSave::ensureStore() {
    switch (media_) {
    case CartMedia::Sram:
        if (sram_.empty()) sram_.assign(size_ ? size_ : kSramDefault, 0xFF);
        break;
    case CartMedia::Flash:
        if (flash_.empty()) flash_.assign(size_ ? size_ : kFlashDefault, 0xFF);
        break;
    case CartMedia::Eeprom4K:
        if (eeprom_.empty()) eeprom_.assign(512, 0x00);
        break;
    case CartMedia::Eeprom8K:
        if (eeprom_.empty()) eeprom_.assign(8192, 0x00);
        break;
    default:
        break;
    }
}

uint32_t CartSave::flashIdx(uint32_t addr) const {
    uint32_t off = addr & 0xFFFFu;
    if (flash_.size() > 0x10000u) off |= (uint32_t)bank_ << 16;
    return off;
}

void CartSave::feedFlashCmd(uint32_t addr, uint8_t v) {
    const uint32_t off = addr & 0xFFFFu;
    if (writeMode_) {
        // Byte program (NOR semantics: bits may only go 1 -> 0).
        flash_[flashIdx(addr)] &= v;
        dirty_ = true;
        writeMode_ = false;
        flashState_ = FS_IDLE;
        return;
    }
    if (eraseMode_) {
        if (off == 0x5555u && v == 0xAAu) { flashState_ = FS_ERASE_AA1; return; }
        if (off == 0x2AAAu && v == 0x55u && flashState_ == FS_ERASE_AA1) {
            flashState_ = FS_ERASE_CMD; return;
        }
        if (flashState_ == FS_ERASE_CMD && off == 0x5555u && v == 0x10u) {
            std::fill(flash_.begin(), flash_.end(), 0xFF);   // chip erase
            dirty_ = true; eraseMode_ = false; flashState_ = FS_IDLE;
            return;
        }
        if (flashState_ == FS_ERASE_CMD && v == 0x30u) {
            uint32_t base = flashIdx(addr) & ~0xFFFu;        // 4K sector erase
            for (uint32_t i = 0; i < 0x1000u; i++) flash_[base + i] = 0xFF;
            dirty_ = true; eraseMode_ = false; flashState_ = FS_IDLE;
            return;
        }
        eraseMode_ = false; flashState_ = FS_IDLE;           // broken sequence
        return;
    }
    if (bankMode_) {
        if (off == 0) bank_ = (uint8_t)(v & 1u);
        bankMode_ = false; flashState_ = FS_IDLE;
        return;
    }
    switch (flashState_) {
    case FS_IDLE:
        if (off == 0x5555u && v == 0xAAu) flashState_ = FS_AA1;
        else if (off == 0x5555u && v == 0xF0u) idMode_ = false;  // terminate ID
        break;
    case FS_AA1:
        if (off == 0x2AAAu && v == 0x55u) flashState_ = FS_READY;
        else if (!(off == 0x5555u && v == 0xAAu)) flashState_ = FS_IDLE;
        break;
    case FS_READY:
        if (off == 0x5555u) {
            switch (v) {
            case 0x90u: idMode_ = true;  flashState_ = FS_IDLE; break;
            case 0xF0u: idMode_ = false; flashState_ = FS_IDLE; break;
            case 0x80u: eraseMode_ = true; flashState_ = FS_ERASE_AA; break;
            case 0xA0u: writeMode_ = true; flashState_ = FS_IDLE; break;
            case 0xB0u: bankMode_ = true;  flashState_ = FS_IDLE; break;
            default:    flashState_ = FS_IDLE; break;
            }
        } else {
            flashState_ = FS_IDLE;   // anything else breaks the sequence
        }
        break;
    default:
        flashState_ = FS_IDLE;
        break;
    }
}

uint8_t CartSave::read8(uint32_t addr) const {
    switch (media_) {
    case CartMedia::Sram:
        if (sram_.empty()) return 0x00;
        return sram_[addr % size_];
    case CartMedia::Flash: {
        if (flash_.empty()) return 0x00;
        const uint32_t off = addr & 0xFFFFu;
        if (idMode_) {
            if (off == 0) return kFlashMan;
            if (off == 1) return kFlashDev;
        }
        return flash_[flashIdx(addr)];
    }
    default:
        return 0x00;   // None / EEPROM: open-bus style (see header)
    }
}

void CartSave::write8(uint32_t addr, uint8_t v) {
    switch (media_) {
    case CartMedia::Sram:
        if (!(cartCnt_ & 1u)) return;          // CARTCNT protect (plan Step 11)
        if (sram_.empty()) ensureStore();
        sram_[addr % size_] = v;
        dirty_ = true;
        break;
    case CartMedia::Flash:
        if (idMode_) {
            // GBATEK "Terminate ID mode": [E005555h]=F0h is the only write
            // accepted while ID mode is active; everything else is ignored.
            if ((addr & 0xFFFFu) == 0x5555u && v == 0xF0u) idMode_ = false;
            return;
        }
        if (flash_.empty()) ensureStore();
        feedFlashCmd(addr, v);
        break;
    default:
        break;   // None / EEPROM window: ignored (EEPROM lives in the 0x0D window)
    }
}

uint16_t CartSave::read16(uint32_t addr) const {
    return (uint16_t)(read8(addr) | ((uint16_t)read8(addr + 1) << 8));
}

uint32_t CartSave::read32(uint32_t addr) const {
    uint32_t v = 0;
    for (int i = 0; i < 4; i++) v |= ((uint32_t)read8(addr + i)) << (8 * i);
    return v;
}

void CartSave::write16(uint32_t addr, uint16_t v) {
    write8(addr, (uint8_t)(v & 0xFF));
    write8(addr + 1, (uint8_t)(v >> 8));
}

void CartSave::write32(uint32_t addr, uint32_t v) {
    for (int i = 0; i < 4; i++) write8(addr + i, (uint8_t)(v >> (8 * i)));
}

// --- EEPROM bitstream (DMA3 @ 0x0DFFFF00) ------------------------------------

void CartSave::eepromDmaWrite(uint16_t hw) {
    if (media_ != CartMedia::Eeprom4K && media_ != CartMedia::Eeprom8K) return;
    eepromFeedBit((uint8_t)(hw & 1u));
}

void CartSave::eepromFeedBit(uint8_t b) {
    const uint8_t aw = eepromAddrWidth();
    switch (eepState_) {
    case EE_IDLE:
        eepCmd_ = b; eepState_ = EE_CMD1;
        break;
    case EE_CMD1:
        eepCmd_ = (uint8_t)((eepCmd_ << 1) | b);
        if (eepCmd_ == 3u || eepCmd_ == 2u) {   // "11" read / "10" write
            eepAddr_ = 0; eepAddrGot_ = 0; eepState_ = EE_ADDR;
        } else {
            eepCmd_ = 0; eepState_ = EE_IDLE;   // invalid command: drop
        }
        break;
    case EE_ADDR:
        eepAddr_ = (eepAddr_ << 1) | b;
        eepAddrGot_++;
        if (eepAddrGot_ == aw) {
            const uint32_t row = eepAddr_ & (eepromRows() - 1);
            if (eepCmd_ == 3u) {                 // read request
                eepromBuildResponse(row);
                eepState_ = EE_RD_TERM;
            } else {                             // write request
                eepData_ = 0; eepDataGot_ = 0; eepState_ = EE_DATA;
            }
        }
        break;
    case EE_DATA:
        if (eepDataGot_ < 64) {
            eepData_ = (eepData_ << 1) | b;
            eepDataGot_++;
        } else {
            // The bit after the 64th data bit is the trailing "0": it ends
            // the write and programs the row right away (GBATEK: writing
            // auto-erases the old 64 bits; this emulator programs with no
            // timing simulation).
            const uint32_t row = eepAddr_ & (eepromRows() - 1);
            for (int i = 0; i < 8; i++)
                eeprom_[(size_t)row * 8 + i] = (uint8_t)(eepData_ >> (56 - 8 * i));
            dirty_ = true;
            eepState_ = EE_IDLE;
        }
        break;
    case EE_RD_TERM:
        eepState_ = EE_IDLE;                     // trailing "0" consumed
        break;
    default:
        eepState_ = EE_IDLE;
        break;
    }
}

void CartSave::eepromBuildResponse(uint32_t row) {
    eepResp_.clear();
    eepResp_.reserve(68);
    for (int i = 0; i < 4; i++) eepResp_.push_back(0);   // ignore bits
    for (int k = 0; k < 8; k++) {
        const uint8_t byte = eeprom_[(size_t)row * 8 + k];
        for (int j = 7; j >= 0; j--) eepResp_.push_back((uint8_t)((byte >> j) & 1u));
    }
    eepRespPos_ = 0;
    eepReady_ = true;
}

uint16_t CartSave::eepromDmaRead() {
    if (media_ != CartMedia::Eeprom4K && media_ != CartMedia::Eeprom8K) return 1;
    if (eepReady_ && eepRespPos_ < eepResp_.size()) {
        const uint8_t b = eepResp_[eepRespPos_++];
        if (eepRespPos_ == eepResp_.size()) eepReady_ = false;
        return b;
    }
    return 1;   // ready / idle (GBATEK poll: bit0 = 1)
}

// --- persistence ---------------------------------------------------------------

namespace {
const char kMagic[8] = {'G','B','A','S','A','V','v','1'};
}

bool CartSave::loadFile(const std::string& path) {
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return false;
    uint8_t hdr[16];
    bool ok = std::fread(hdr, 1, 16, f) == 16 &&
              std::memcmp(hdr, kMagic, 8) == 0;
    CartMedia m = CartMedia::None;
    uint32_t sz = 0;
    if (ok) {
        m = static_cast<CartMedia>(hdr[8]);
        sz = (uint32_t)hdr[9] | ((uint32_t)hdr[10] << 8) |
             ((uint32_t)hdr[11] << 16) | ((uint32_t)hdr[12] << 24);
        ok = (m == CartMedia::Sram || m == CartMedia::Flash ||
              m == CartMedia::Eeprom4K || m == CartMedia::Eeprom8K) &&
             sz > 0 && sz <= 0x100000u;
    }
    if (!ok) { std::fclose(f); return false; }
    std::vector<uint8_t> data(sz);
    ok = std::fread(data.data(), 1, sz, f) == sz;
    std::fclose(f);
    if (!ok) return false;
    // The file is authoritative: it overrides any forced media.
    media_ = m;
    size_ = sz;
    loaded_ = true;
    detected_ = true;
    dirty_ = false;
    bank_ = 0; idMode_ = false; flashState_ = FS_IDLE;
    writeMode_ = eraseMode_ = bankMode_ = false;
    eepState_ = EE_IDLE; eepReady_ = false;
    switch (m) {
    case CartMedia::Sram:   sram_ = std::move(data);   flash_.clear(); eeprom_.clear(); break;
    case CartMedia::Flash:  flash_ = std::move(data); sram_.clear();  eeprom_.clear();  break;
    default:                eeprom_ = std::move(data); sram_.clear(); flash_.clear();   break;
    }
    return true;
}

bool CartSave::saveFile(const std::string& path) const {
    if (media_ == CartMedia::None) return false;
    const std::vector<uint8_t>* data = nullptr;
    switch (media_) {
    case CartMedia::Sram:   data = &sram_;   break;
    case CartMedia::Flash:  data = &flash_;  break;
    default:                data = &eeprom_; break;
    }
    if (data->empty()) return false;
    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) return false;
    uint8_t hdr[16];
    std::memcpy(hdr, kMagic, 8);
    hdr[8] = (uint8_t)media_;
    hdr[9]  = (uint8_t)(size_ & 0xFF);
    hdr[10] = (uint8_t)((size_ >> 8) & 0xFF);
    hdr[11] = (uint8_t)((size_ >> 16) & 0xFF);
    hdr[12] = (uint8_t)((size_ >> 24) & 0xFF);
    std::memset(hdr + 13, 0, 3);
    bool ok = std::fwrite(hdr, 1, 16, f) == 16 &&
              std::fwrite(data->data(), 1, data->size(), f) == data->size();
    std::fclose(f);
    return ok;
}

} // namespace gba
