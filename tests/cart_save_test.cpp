// Step 11 acceptance tests: cartridge backup media.
//
// Run via scripts/run-tests.sh (build/gba_cart_tests). Exit code = failures.
// Self-checking against GBATEK "GBA Cart Backup": SRAM byte bus + CARTCNT
// unlock/protect, CFI Flash (ID mode, chip/sector erase, byte program with
// NOR 1->0 semantics, bank switching), EEPROM bitstream over the DMA3 window
// (write/read request, 68-bit response, ready polling), .sav load/save
// round-trip, and Bus/DMA3 integration.
#include "core/bus.hpp"
#include "core/cart_save.hpp"
#include <cstdio>
#include <cstdint>
#include <cstring>
#include <vector>

static int g_checks = 0, g_failures = 0;
#define CHECK(cond, msg) do { g_checks++; if (!(cond)) { g_failures++; \
    std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, msg); } } while (0)

using namespace gba;

static const uint32_t CART   = 0x0E000000u;   // SRAM/Flash window
static const uint32_t EEPWIN = 0x0DFFFF00u;   // EEPROM DMA3 window
static const uint32_t CARTCNT = 0x040000F8u;

// --- EEPROM bitstream helpers (GBATEK protocol) -----------------------------

static std::vector<uint16_t> eepWriteStream(int addrBits, uint32_t addr, uint64_t data) {
    std::vector<uint16_t> s;
    s.push_back(1); s.push_back(0);                       // "10" write request
    for (int i = addrBits - 1; i >= 0; i--) s.push_back((addr >> i) & 1);
    for (int i = 63; i >= 0; i--) s.push_back((data >> i) & 1);   // MSB first
    s.push_back(0);                                        // trailing "0"
    return s;
}

static std::vector<uint16_t> eepReadStream(int addrBits, uint32_t addr) {
    std::vector<uint16_t> s;
    s.push_back(1); s.push_back(1);                       // "11" read request
    for (int i = addrBits - 1; i >= 0; i--) s.push_back((addr >> i) & 1);
    s.push_back(0);                                        // trailing "0"
    return s;
}

// Pull a 68-bit read response from the cart; returns the 64 data bits.
static uint64_t eepReadResponse(CartSave& cs) {
    uint64_t d = 0;
    for (int i = 0; i < 68; i++) {
        uint8_t b = (uint8_t)(cs.eepromDmaRead() & 1);
        if (i >= 4) d = (d << 1) | b;
        else CHECK(b == 0, "EEPROM response ignore-bits must be 0");
    }
    return d;
}

static void eepPushStream(CartSave& cs, const std::vector<uint16_t>& s) {
    for (uint16_t hw : s) cs.eepromDmaWrite(hw);
}

// --- CFI Flash helpers -------------------------------------------------------

static void cfiUnlock(Bus& bus) {
    bus.write8(CART + 0x5555, 0xAA, 0);
    bus.write8(CART + 0x2AAA, 0x55, 0);
}

// --- SRAM --------------------------------------------------------------------

static void testSram() {
    CartSave cs;
    cs.forceMedia(CartMedia::Sram);
    CHECK(cs.media() == CartMedia::Sram && cs.size() == 0x8000, "SRAM default 32K");
    cs.write8(CART + 0x100, 0xA5);
    CHECK(cs.read8(CART + 0x100) == 0xA5, "SRAM write/read8");
    // modulo mirroring (small forced size)
    CartSave cs2;
    cs2.forceMedia(CartMedia::Sram, 0x100);
    cs2.write8(CART + 0x100, 0x77);
    CHECK(cs2.read8(CART) == 0x77, "SRAM modulo mirror");
    // wide access decomposition (little-endian)
    CartSave cs3;
    cs3.forceMedia(CartMedia::Sram);
    cs3.write32(CART + 0x40, 0x12345678u);
    CHECK(cs3.read8(CART + 0x40) == 0x78 && cs3.read8(CART + 0x43) == 0x12,
          "SRAM write32 LE decomposition");
    CHECK(cs3.read16(CART + 0x40) == 0x5678 && cs3.read32(CART + 0x40) == 0x12345678u,
          "SRAM read16/read32");
    // CARTCNT protect/unlock (plan Step 11: unlock/protect control)
    cs3.setCartCnt(0);
    cs3.write8(CART + 0x40, 0x00);
    CHECK(cs3.read8(CART + 0x40) == 0x78, "SRAM locked: write ignored");
    cs3.setCartCnt(1);
    cs3.write8(CART + 0x40, 0x99);
    CHECK(cs3.read8(CART + 0x40) == 0x99, "SRAM unlocked: write works");
    CHECK(cs3.dirty(), "SRAM write marks dirty");
    // fresh SRAM reads 0xFF (erased state)
    CartSave cs4;
    cs4.forceMedia(CartMedia::Sram);
    CHECK(cs4.read8(CART + 0x7777) == 0xFF, "fresh SRAM = 0xFF");
}

// --- Bus integration: sniff, CARTCNT, open-bus reads -------------------------

static void testBusSram() {
    Bus bus;
    // unknown media: reads answer open-bus 0 and do NOT sniff
    CHECK(bus.read8(CART, 0) == 0, "unknown media: cart read = 0");
    CHECK(bus.cartSave().media() == CartMedia::None, "read does not sniff");
    // first write sniffs -> Sram
    bus.write8(CART, 0xA5, 0);
    CHECK(bus.cartSave().media() == CartMedia::Sram, "plain write sniffs Sram");
    CHECK(bus.read8(CART, 0) == 0xA5, "SRAM via Bus read8");
    // CARTCNT via Bus (all widths route; bit0 gates)
    CHECK(bus.read8(CARTCNT, 0) == 1, "CARTCNT default unlocked");
    bus.write8(CARTCNT, 0, 0);
    bus.write8(CART, 0x00, 0);
    CHECK(bus.read8(CART, 0) == 0xA5, "CARTCNT=0 protects SRAM");
    CHECK(bus.read8(CARTCNT, 0) == 0, "CARTCNT readback 0");
    bus.write16(CARTCNT, 1, 0);
    bus.write8(CART, 0x5A, 0);
    CHECK(bus.read8(CART, 0) == 0x5A, "CARTCNT=1 unlocks SRAM");
    CHECK(bus.read16(CARTCNT, 0) == 1 && bus.read32(CARTCNT, 0) == 1,
          "CARTCNT wide readback");
    // write@0x5555 sniffs Flash (CFI command address)
    Bus bus2;
    bus2.write8(CART + 0x5555, 0xAA, 0);
    CHECK(bus2.cartSave().media() == CartMedia::Flash, "write@0x5555 sniffs Flash");
    // write@0x2AAA also sniffs Flash
    Bus bus3;
    bus3.write8(CART + 0x2AAA, 0x55, 0);
    CHECK(bus3.cartSave().media() == CartMedia::Flash, "write@0x2AAA sniffs Flash");
    // EEPROM window write sniffs Eeprom4K
    Bus bus4;
    bus4.write16(EEPWIN, 1, 0);
    CHECK(bus4.cartSave().media() == CartMedia::Eeprom4K, "EEP window write sniffs Eeprom4K");
    CHECK(bus4.read16(EEPWIN, 0) == 1, "EEP window idle read = ready (bit0=1)");
}

// --- CFI Flash protocol ------------------------------------------------------

static void testFlash() {
    Bus bus;
    cfiUnlock(bus);                                   // sniffs Flash on first write
    CHECK(bus.cartSave().media() == CartMedia::Flash, "CFI unlock -> Flash");
    // chip erase: AA/55/80 + AA/55/10
    bus.write8(CART + 0x5555, 0x80, 0);
    cfiUnlock(bus);
    bus.write8(CART + 0x5555, 0x10, 0);
    CHECK(bus.read8(CART, 0) == 0xFF && bus.read8(CART + 0x8000, 0) == 0xFF,
          "chip erase -> all 0xFF");
    CHECK(bus.read8(CART + 0xFFFF, 0) == 0xFF, "chip erase covers whole 64K");
    // ID mode: AA/55/90 -> [0]=man [1]=dev; writes ignored; F0 exits
    cfiUnlock(bus);
    bus.write8(CART + 0x5555, 0x90, 0);
    CHECK(bus.read8(CART, 0) == 0xBF && bus.read8(CART + 1, 0) == 0xD4,
          "ID mode returns man/dev (SST-style 0xD4BF)");
    bus.write8(CART + 0x100, 0x00, 0);                // ignored in ID mode
    cfiUnlock(bus);
    bus.write8(CART + 0x5555, 0xF0, 0);               // terminate ID mode
    CHECK(bus.read8(CART, 0) == 0xFF, "ID mode exited: raw data readable");
    // byte program with NOR semantics (bits only 1 -> 0)
    cfiUnlock(bus);
    bus.write8(CART + 0x5555, 0xA0, 0);
    bus.write8(CART + 0x200, 0xA5, 0);
    CHECK(bus.read8(CART + 0x200, 0) == 0xA5, "byte program A5");
    cfiUnlock(bus);
    bus.write8(CART + 0x5555, 0xA0, 0);
    bus.write8(CART + 0x200, 0x0F, 0);
    CHECK(bus.read8(CART + 0x200, 0) == 0x05, "byte program ANDs (A5&0F=05)");
    cfiUnlock(bus);
    bus.write8(CART + 0x5555, 0xA0, 0);
    bus.write8(CART + 0x200, 0xFF, 0);
    CHECK(bus.read8(CART + 0x200, 0) == 0x05, "programming 0xFF changes nothing");
    // sector erase: AA/55/80 + AA/55/30@sector (only that 4K sector)
    cfiUnlock(bus);
    bus.write8(CART + 0x5555, 0x80, 0);
    cfiUnlock(bus);
    bus.write8(CART + 0x3000, 0x30, 0);               // sector at 0x3000
    CHECK(bus.read8(CART + 0x3000, 0) == 0xFF && bus.read8(CART + 0x3FFF, 0) == 0xFF,
          "sector erase clears the sector");
    CHECK(bus.read8(CART + 0x200, 0) == 0x05, "sector erase leaves other sectors");
    // plain writes outside a command sequence are ignored (CFI)
    bus.write8(CART + 0x400, 0x11, 0);
    CHECK(bus.read8(CART + 0x400, 0) == 0xFF, "plain write outside command ignored");
    // broken sequence resets the machine
    bus.write8(CART + 0x5555, 0xAA, 0);
    bus.write8(CART + 0x1234, 0x99, 0);               // wrong follow-up
    CHECK(bus.read8(CART + 0x1234, 0) == 0xFF, "broken sequence ignored");
}

static void testFlashBank() {
    CartSave cs;
    cs.forceMedia(CartMedia::Flash, 0x20000);         // 128K part
    CHECK(cs.size() == 0x20000, "128K flash size");
    // program bank 0
    cs.write8(CART + 0x5555, 0xAA); cs.write8(CART + 0x2AAA, 0x55);
    cs.write8(CART + 0x5555, 0xA0); cs.write8(CART + 0x10, 0x11);
    // bank switch + program bank 1
    cs.write8(CART + 0x5555, 0xAA); cs.write8(CART + 0x2AAA, 0x55);
    cs.write8(CART + 0x5555, 0xB0); cs.write8(CART, 0x01);
    cs.write8(CART + 0x5555, 0xAA); cs.write8(CART + 0x2AAA, 0x55);
    cs.write8(CART + 0x5555, 0xA0); cs.write8(CART + 0x10, 0x22);
    CHECK(cs.read8(CART + 0x10) == 0x22, "bank 1 data");
    cs.write8(CART + 0x5555, 0xAA); cs.write8(CART + 0x2AAA, 0x55);
    cs.write8(CART + 0x5555, 0xB0); cs.write8(CART, 0x00);
    CHECK(cs.read8(CART + 0x10) == 0x11, "bank 0 data intact after switch");
    // chip erase covers both banks
    cs.write8(CART + 0x5555, 0xAA); cs.write8(CART + 0x2AAA, 0x55);
    cs.write8(CART + 0x5555, 0x80);
    cs.write8(CART + 0x5555, 0xAA); cs.write8(CART + 0x2AAA, 0x55);
    cs.write8(CART + 0x5555, 0x10);
    bool allFF = true;
    for (uint32_t i = 0; i < 0x20000; i += 0x111)
        if (cs.read8(CART + i) != 0xFF) allFF = false;
    CHECK(allFF, "128K chip erase covers both banks");
}

// --- EEPROM bitstream protocol ------------------------------------------------

static void testEeprom() {
    // 4Kbit (512B, 6-bit row address)
    CartSave cs;
    cs.forceMedia(CartMedia::Eeprom4K);
    const uint64_t pat = 0xDEADBEEFCAFEBABEll;
    eepPushStream(cs, eepWriteStream(6, 3, pat));    // row 3
    // ready polling: idle reads return bit0=1
    CHECK((cs.eepromDmaRead() & 1) == 1, "EEPROM idle read = ready");
    // read request row 3 -> 68-bit response
    eepPushStream(cs, eepReadStream(6, 3));
    CHECK(eepReadResponse(cs) == pat, "EEPROM 4K write/read round-trip");
    // other rows untouched (fresh = 0x00)
    eepPushStream(cs, eepReadStream(6, 4));
    CHECK(eepReadResponse(cs) == 0, "EEPROM other row = 0");
    // write auto-erases the old 64 bits (overwrite, not AND)
    eepPushStream(cs, eepWriteStream(6, 3, 0x0000000000000000ull));
    eepPushStream(cs, eepReadStream(6, 3));
    CHECK(eepReadResponse(cs) == 0, "EEPROM write overwrites (auto-erase)");
    // invalid command bits are dropped, stream recovers
    cs.eepromDmaWrite(0); cs.eepromDmaWrite(1);      // "01" = invalid
    eepPushStream(cs, eepWriteStream(6, 7, 0x1122334455667788ull));
    eepPushStream(cs, eepReadStream(6, 7));
    CHECK(eepReadResponse(cs) == 0x1122334455667788ull, "EEPROM recovers after invalid cmd");

    // 64Kbit (8KB, 10-bit row address)
    CartSave cs2;
    cs2.forceMedia(CartMedia::Eeprom8K);
    CHECK(cs2.size() == 8192, "EEPROM 8K size");
    const uint64_t pat2 = 0x0123456789ABCDEFull;
    eepPushStream(cs2, eepWriteStream(10, 1000, pat2));
    eepPushStream(cs2, eepReadStream(10, 1000));
    CHECK(eepReadResponse(cs2) == pat2, "EEPROM 8K row 1000 round-trip");
    eepPushStream(cs2, eepReadStream(10, 1023));
    CHECK(eepReadResponse(cs2) == 0, "EEPROM 8K last row");
}

// --- Bus + DMA3 integration (the real GBATEK path) ----------------------------

static void armDma3(Bus& bus, uint32_t src, uint32_t dst, uint32_t transfers) {
    bus.write32(0x40000D4, src, 0);                   // SAD3
    bus.write32(0x40000D8, dst, 0);                   // DAD3
    bus.write16(0x40000DC, (uint16_t)(transfers - 1), 0);  // CNT_L3
    bus.write16(0x40000DE, 0x8000, 0);                // CNT_H3: enable, 16-bit,
                                                     // inc/inc, immediate
}

static void testEepromBusDma3() {
    Bus bus;
    // Build the write bitstream in EWRAM (GBATEK: buffer of halfwords, bit0).
    const uint64_t pat = 0xFEEDFACEDEADBEEFull;
    std::vector<uint16_t> ws = eepWriteStream(6, 9, pat);
    for (size_t i = 0; i < ws.size(); i++) bus.write16(0x02000000 + 2 * (uint32_t)i, ws[i], 0);
    armDma3(bus, 0x02000000, EEPWIN, (uint32_t)ws.size());   // DMA3 write request
    CHECK(bus.cartSave().media() == CartMedia::Eeprom4K, "DMA3 write sniffs Eeprom4K");
    // Read request + response via a second DMA3 (src = window).
    std::vector<uint16_t> rs = eepReadStream(6, 9);
    for (size_t i = 0; i < rs.size(); i++) bus.write16(0x02000100 + 2 * (uint32_t)i, rs[i], 0);
    armDma3(bus, 0x02000100, EEPWIN, (uint32_t)rs.size());   // DMA3 read request
    armDma3(bus, EEPWIN, 0x02000200, 68);                    // DMA3 pull 68 bits
    uint64_t got = 0;
    for (int i = 4; i < 68; i++) {
        uint16_t hw = bus.read16(0x02000200 + 2 * (uint32_t)i, 0);
        got = (got << 1) | (hw & 1);
    }
    CHECK(got == pat, "EEPROM via DMA3 + window round-trip");
    // dirty -> saveFile -> fresh CartSave loadFile round-trip
    CHECK(bus.cartSave().dirty(), "EEPROM write marks dirty");
}

// --- .sav persistence ------------------------------------------------------------

static void testSaveFile() {
    const char* path = "/tmp/cart_save_test.sav";
    // SRAM round-trip
    {
        CartSave cs;
        cs.forceMedia(CartMedia::Sram);
        for (int i = 0; i < 64; i++) cs.write8(CART + i, (uint8_t)(i * 7 + 3));
        CHECK(cs.saveFile(path), "SRAM saveFile");
        CartSave cs2;
        CHECK(cs2.loadFile(path), "SRAM loadFile");
        CHECK(cs2.media() == CartMedia::Sram && cs2.size() == 0x8000, "loaded media/size");
        bool ok = true;
        for (int i = 0; i < 64; i++)
            if (cs2.read8(CART + i) != (uint8_t)(i * 7 + 3)) ok = false;
        CHECK(ok, "SRAM .sav round-trip content");
        CHECK(!cs2.dirty(), "loaded save not dirty");
    }
    // Flash round-trip (with a programmed pattern surviving)
    {
        CartSave cs;
        cs.forceMedia(CartMedia::Flash);
        cs.write8(CART + 0x5555, 0xAA); cs.write8(CART + 0x2AAA, 0x55);
        cs.write8(CART + 0x5555, 0xA0); cs.write8(CART + 0x50, 0x5C);
        CHECK(cs.saveFile(path), "Flash saveFile");
        CartSave cs2;
        CHECK(cs2.loadFile(path), "Flash loadFile");
        CHECK(cs2.media() == CartMedia::Flash, "loaded Flash media");
        CHECK(cs2.read8(CART + 0x50) == 0x5C, "Flash .sav round-trip content");
    }
    // EEPROM round-trip
    {
        CartSave cs;
        cs.forceMedia(CartMedia::Eeprom8K);
        eepPushStream(cs, eepWriteStream(10, 500, 0xAABBCCDDEEFF0011ull));
        CHECK(cs.saveFile(path), "EEPROM saveFile");
        CartSave cs2;
        CHECK(cs2.loadFile(path), "EEPROM loadFile");
        CHECK(cs2.media() == CartMedia::Eeprom8K && cs2.size() == 8192, "loaded EEPROM media/size");
        eepPushStream(cs2, eepReadStream(10, 500));
        CHECK(eepReadResponse(cs2) == 0xAABBCCDDEEFF0011ull, "EEPROM .sav round-trip content");
    }
    // .sav is authoritative over a forced media
    {
        CartSave cs;
        cs.forceMedia(CartMedia::Sram);
        for (int i = 0; i < 8; i++) cs.write8(CART + i, (uint8_t)i);
        CHECK(cs.saveFile(path), "save SRAM file");
        CartSave cs2;
        cs2.forceMedia(CartMedia::Flash);            // user forces Flash...
        CHECK(cs2.loadFile(path), "...but the .sav (SRAM) wins on load");
        CHECK(cs2.media() == CartMedia::Sram, "loaded file overrides force");
    }
    // bad magic / truncated file rejected; None cannot save
    {
        FILE* f = std::fopen(path, "wb");
        std::fwrite("NOTASAVFILE!!!!", 1, 16, f);
        std::fclose(f);
        CartSave cs;
        CHECK(!cs.loadFile(path), "bad magic rejected");
        CartSave csNone;
        CHECK(!csNone.saveFile(path), "None media cannot saveFile");
        CHECK(!cs.loadFile("/tmp/does_not_exist_cart.sav"), "missing file -> false");
        std::remove(path);
    }
}

int main() {
    testSram();
    testBusSram();
    testFlash();
    testFlashBank();
    testEeprom();
    testEepromBusDma3();
    testSaveFile();
    std::printf("cart_save_tests: %d checks, %d failures\n", g_checks, g_failures);
    return g_failures != 0;
}
