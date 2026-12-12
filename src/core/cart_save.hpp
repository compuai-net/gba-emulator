#pragma once
// Step 11: cartridge backup media (SRAM/FRAM, CFI Flash, EEPROM) + .sav files.
//
// GBATEK "GBA Cart Backup":
//   SRAM/FRAM  0x0E000000-0x0E00FFFF, 8-bit bus only, CPU only (no DMA).
//              No hardware write-protect exists (GBATEK); the plan's Step 11
//              asks for an unlock/protect control -> emulator-only CARTCNT
//              register at 0x040000F8 (bit0 = SRAM write enable, default 1).
//   Flash      CFI-style command interface on the same window (GBATEK device
//              table, SST-style 64K): ID mode AA@5555/55@2AAA/90@5555 ->
//              [0]=manufacturer [1]=device, F0 exits; chip erase AA/55/80 +
//              AA/55/10; sector erase AA/55/80 + AA/55/30@sector; byte write
//              AA/55/A0 + data (NOR: bits may only go 1->0); bank switch
//              AA/55/B0 + bank@0 for 128K parts.  Erase/program are immediate
//              (no timing simulation -- the "wait until FF" poll succeeds at
//              once; documented deviation).
//   EEPROM     9853 (4Kbit/512B, 6-bit row address) / 9854 (64Kbit/8KB,
//              10-bit row address).  Bitstream over DMA3 to the
//              0x0DFFFF00-0x0DFFFFFF window (GBATEK: NOT the serial/cable
//              port, and -- contrary to the plan's note -- not a SPIM
//              register block either; DMA3 + this window is the real path):
//              read  = "11"+addr+"0" then a 68-bit response (4 ignore + 64
//              data, MSB first); write = "10"+addr+64 data bits (MSB first)
//              +"0"; polling reads return bit0=1 when ready.  GBATEK: the
//              chip has no autodection mechanism.
//
// Media selection (no destructive probing -- documented deviation from the
// plan's "detection" wording; GBATEK documents no detection mechanism for
// EEPROM and probing a real SRAM cart would corrupt saves):
//   1. an existing .sav file is authoritative (loaded before the run loop),
//   2. --save <media> forces it,
//   3. otherwise the first WRITE to a cart window sniffs the media:
//      0x0DFFFF00 window -> Eeprom4K; write to 0x5555/0x2AAA -> Flash;
//      any other 0x0E-window write -> Sram.  Reads with unknown media do
//      not sniff and answer with the open-bus values (0x00 / ready=1), so
//      ROMs that never write the cart keep the pre-Step-11 behaviour.
#include <cstdint>
#include <cstddef>
#include <string>
#include <vector>

namespace gba {
    class Writer;
    class Reader;

enum class CartMedia : uint8_t {
    None = 0,
    Sram,
    Flash,
    Eeprom4K,
    Eeprom8K,
};

const char* cartMediaName(CartMedia m);
// "" / "auto" / unknown -> None (caller treats empty-or-"auto" as "sniff").
CartMedia cartMediaParse(const std::string& s);

class CartSave {
public:
    CartSave() = default;

    // --- media configuration ------------------------------------------------
    void forceMedia(CartMedia m, uint32_t sizeHint = 0);
    CartMedia media() const { return media_; }
    uint32_t size() const { return size_; }   // backing-store bytes (0 = None)
    bool loaded() const { return loaded_; }   // a .sav file was loaded
    bool detected() const { return detected_; }

    // Lazy sniff-based selection on the first cart WRITE (see header notes).
    void sniff(uint32_t addr);

    // --- persistence ----------------------------------------------------------
    // File format: "GBASAVv1" (8B) | media u8 | size u32 LE | rsvd u32 | data.
    bool loadFile(const std::string& path);
    bool saveFile(const std::string& path) const;
    bool dirty() const { return dirty_; }
    void clearDirty() { dirty_ = false; }

    // --- 0x0E000000 window: byte bus (GBATEK).  Wide accesses are decomposed
    // little-endian (documented emulator deviation; real HW is 8-bit only).
    uint8_t  read8(uint32_t addr) const;
    void     write8(uint32_t addr, uint8_t v);
    uint16_t read16(uint32_t addr) const;
    uint32_t read32(uint32_t addr) const;
    void     write16(uint32_t addr, uint16_t v);
    void     write32(uint32_t addr, uint32_t v);

    // --- 0x0DFFFF00 window: one halfword = one bit (bit0), GBATEK EEPROM.
    void     eepromDmaWrite(uint16_t hw);
    uint16_t eepromDmaRead();

    // --- CARTCNT (0x040000F8): bit0 = SRAM write enable (default 1).
    void     setCartCnt(uint8_t v) { cartCnt_ = v; }
    uint8_t  cartCnt() const { return cartCnt_; }
    // Step 12: savestates (media + backing store + CFI/EEPROM machine state).
    void saveState(Writer& w) const;
    bool loadState(Reader& rd);

private:
    static constexpr uint32_t kSramDefault  = 0x8000;   // GBATEK: SRAM 32 KBytes
    static constexpr uint32_t kFlashDefault = 0x10000;  // 64 KBytes
    // ID-mode bytes (SST-style 64K per the GBATEK device table, ID 0xD4BF).
    static constexpr uint8_t kFlashMan = 0xBF;
    static constexpr uint8_t kFlashDev = 0xD4;

    void ensureStore();
    uint32_t flashIdx(uint32_t addr) const;
    void feedFlashCmd(uint32_t addr, uint8_t v);   // CFI command machine
    void eepromFeedBit(uint8_t b);
    void eepromBuildResponse(uint32_t row);
    uint32_t eepromRows() const { return size_ / 8; }
    uint8_t  eepromAddrWidth() const { return media_ == CartMedia::Eeprom4K ? 6 : 10; }

    CartMedia media_ = CartMedia::None;
    uint32_t size_ = 0;
    bool forced_ = false;
    bool detected_ = false;
    bool loaded_ = false;
    bool dirty_ = false;
    uint8_t cartCnt_ = 1;            // default unlocked (no HW protect exists)

    std::vector<uint8_t> sram_;      // media Sram
    std::vector<uint8_t> flash_;     // media Flash (0x10000 or 0x20000)
    uint8_t bank_ = 0;               // Flash bank latch (128K parts)
    bool idMode_ = false;
    int  flashState_ = 0;            // CFI sequence tracker (enum in .cpp)
    bool writeMode_ = false;
    bool eraseMode_ = false;
    bool bankMode_ = false;

    std::vector<uint8_t> eeprom_;    // media Eeprom4K/Eeprom8K
    int  eepState_ = 0;              // bitstream state (enum in .cpp)
    uint8_t eepCmd_ = 0;             // bits collected of the 2-bit command
    uint32_t eepAddr_ = 0;
    uint8_t eepAddrGot_ = 0;
    uint64_t eepData_ = 0;           // MSB-first assembled write data
    uint8_t eepDataGot_ = 0;
    std::vector<uint8_t> eepResp_;   // pending read response (68 bits)
    size_t eepRespPos_ = 0;
    bool eepReady_ = false;          // a read response is available
};

} // namespace gba
