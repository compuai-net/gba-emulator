#pragma once
// Public API of the GBA core (CLI/GUI use only this).
#include <cstdint>
#include <cstddef>
#include <string>
#include <vector>

namespace gba {

struct Config {
    std::string romPath;
    uint32_t frames = 60;          // frames to run
    uint32_t maxCycles = 0;        // 0 = frames * cyclesPerFrame
    std::string tracePath;         // empty = no tracing   (Step 02)
    std::string pngPath;           // empty = no PNG output (Step 02)
    std::string wavPath;           // empty = no WAV output (Step 02)
    bool dumpEwram = false;        // scripted EWRAM self-test via the Bus
    // Step 11: cartridge backup (.sav).  savPath empty -> <romPath>.sav.
    std::string savPath;
    std::string saveType;          // ""/"auto" = sniff; sram/flash/eeprom4k/eeprom8k/none force
    uint32_t savSize = 0;          // force backing size (e.g. 128K flash); 0 = media default
    // Step 12: savestates.  saveStatePath -> write the full machine state here
    // after the run; loadStatePath -> load a state at boot (overrides the
    // BIOS-less reset) and run --frames MORE frames from that point.
    std::string saveStatePath;
    std::string loadStatePath;
    // Step 13: --bench prints a wall-clock performance line after the run.
    bool bench = false;
};

struct Result {
    uint64_t cycles = 0;
    uint64_t frames = 0;
    uint32_t fbDirty = 0;                  // framebuffer word-diff counter
    std::vector<uint32_t> fb;              // 240*160 BGR555 framebuffer (Step 02 placeholder until PPU, Step 06)
    std::vector<int16_t> audio;            // drained audio ring (silence until APU, Step 10)
    std::string saveMedia;                 // Step 11: media name after the run
    bool saveWritten = false;              // Step 11: a .sav was flushed at clean exit
    double realSeconds = 0;                // Step 13: wall time of the run loop
};

int gba_run(const Config& cfg, Result& res);   // returns 0 on success

} // namespace gba
