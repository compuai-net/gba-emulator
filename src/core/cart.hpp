#pragma once
// Step 06: cartridge header parsing (GBATEK "GBA Cartridge Header").
//
// Header layout (0x08000000 + offset):
//   0x00  4   ROM entry point (ARM branch opcode; BIOS-less boot starts at
//             0x08000008 instead -- Cpu::reset uses romBase+8)
//   0x04  156 Nintendo logo (compressed bitmap)
//   0xA0  12  Game title (uppercase ASCII)
//   0xAC  4   Game code
//   0xB0  2   Maker code
//   0xB2  1   Fixed value 0x96 (required)
//   0xB3  1   Main unit code (0x00 = current GBA)
//   0xB4  1   Device type (usually 0x00)
//   0xBC  1   Software version
//   0xBD  1   Header checksum (complement of the sum of 0xA0..0xBC)
//   0xBE  2   Reserved (GBATEK: "should be zero filled" -- the GBA header has
//             NO ROM-size field; size = file length. Verified empirically:
//             the 8 MiB test ROM has 0xBE/0xBF = 0x00 0x00.)
// Save-type detection (SRAM/FRAM/EEPROM/Flash via 0xA0.. probe writes) is a
// Step 11 task; only a stub string is kept here.
#include <cstdint>
#include <cstddef>
#include <cstring>
#include <string>

namespace gba {

struct Cartridge {
    char title[13] = {};        // 0xA0, 12 chars + NUL
    char gameCode[5] = {};      // 0xAC, 4 chars + NUL
    char makerCode[3] = {};     // 0xB0, 2 chars + NUL
    uint8_t fixed = 0;          // 0xB2 (must be 0x96)
    uint8_t unit = 0;           // 0xB3
    uint8_t deviceType = 0;     // 0xB4
    uint8_t version = 0;        // 0xBC
    uint8_t headerChecksum = 0; // 0xBD
    bool checksumOk = false;
    bool fixedOk = false;       // 0xB2 == 0x96
    bool valid = false;         // file has at least the header (0xC0 bytes)
    size_t romSize = 0;         // file size in bytes
    std::string saveType = "none";  // stub -- Step 11 detects the real media

    void parse(const uint8_t* rom, size_t size) {
        romSize = size;
        if (size < 0xC0 || !rom) return;
        valid = true;
        std::memcpy(title, rom + 0xA0, 12);      title[12] = '\0';
        std::memcpy(gameCode, rom + 0xAC, 4);    gameCode[4] = '\0';
        std::memcpy(makerCode, rom + 0xB0, 2);   makerCode[2] = '\0';
        fixed = rom[0xB2];
        unit = rom[0xB3];
        deviceType = rom[0xB4];
        version = rom[0xBC];
        headerChecksum = rom[0xBD];
        fixedOk = (fixed == 0x96);
        uint32_t sum = 0;
        for (uint32_t i = 0xA0; i <= 0xBC; i++) sum += rom[i];
        checksumOk = (((~sum + 1u) & 0xFFu) == headerChecksum);
    }
};

} // namespace gba
