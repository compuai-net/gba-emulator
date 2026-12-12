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

// ===========================================================================
// Step 14: interactive front-end API. The GUI (and any future frontend)
// touches NOTHING but this header -- enforced by scripts/check-gui-boundary
// and proven at compile time by tests/api_test.cpp (which includes only
// gba.h). gba_run() above stays the one-shot headless driver (CLI, goldens).
// ===========================================================================

// Key bits for gba_set_key (GBATEK KEYINPUT 0x04000130 layout; hardware is
// active-low, here "pressed" = bit set). Transient input: NOT part of
// savestates (like held keys on real hardware).
enum GbaKey : uint16_t {
    GBA_KEY_A      = 1u << 0,
    GBA_KEY_B      = 1u << 1,
    GBA_KEY_SELECT = 1u << 2,
    GBA_KEY_START  = 1u << 3,
    GBA_KEY_RIGHT  = 1u << 4,
    GBA_KEY_LEFT   = 1u << 5,
    GBA_KEY_UP     = 1u << 6,
    GBA_KEY_DOWN   = 1u << 7,
    GBA_KEY_R      = 1u << 8,
    GBA_KEY_L      = 1u << 9,
};

// Opaque interactive machine handle: gba_new -> gba_load_rom -> drive it
// frame by frame with gba_run_frame, pull video/audio, feed keys, and save/
// load full machine states. One handle = one machine; not thread-safe.
struct Gba;

Gba* gba_new();
void gba_free(Gba* gba);

// Load + BIOS-less boot (same hand-off as gba_run). 0 on success, 1 on
// failure. Replaces any previously loaded ROM. The .sav is loaded from
// <romPath>.sav when present (same rule as the CLI).
int gba_load_rom(Gba* gba, const std::string& romPath);

// Run AT LEAST one frame's worth of cycles (280,896). Instruction
// granularity can overshoot the target slightly (observed <= 1 cycle/frame
// on the test ROMs) -- the same ">= one frame" contract real emulators use.
// Returns the cycles actually executed.
uint64_t gba_run_frame(Gba* gba);

// 240x160 RGB555 framebuffer (red = bits 0-4, matching Ppu::applyFade and
// the CLI's rgb555_to_rgb888). Valid until the next gba_run_frame.
// *w / *h receive 240 / 160 (both may be null).
const uint32_t* gba_get_framebuffer(Gba* gba, int* w, int* h);

// Consume up to maxSamples from the 48 kHz audio ring (oldest first).
// Returns the number of samples written to out. This is the streaming read
// the SDL audio callback drains; leftover samples stay buffered (2 s cap).
int gba_get_audio(Gba* gba, int16_t* out, int maxSamples);

// Set/clear one key (a GBA_KEY_* bit, or-mask of several).
void gba_set_key(Gba* gba, uint32_t keyMask, bool pressed);

// Cartridge title ("" before a ROM is loaded / on a null handle).
const char* gba_get_title(Gba* gba);

// Total cycles executed since boot (for speed reporting).
uint64_t gba_cycles(Gba* gba);

// Versioned savestates (Step 12 format, identical to --save-state /
// --load-state). 0 on success; on failure the return is non-zero and *err
// (when given) carries the reason -- wrong version / bad magic / truncation
// fail loudly, never silently.
int gba_save_state(Gba* gba, const std::string& path, std::string* err);
int gba_load_state(Gba* gba, const std::string& path, std::string* err);

// Step 15 (Android port): flush a dirty cartridge backup (.sav) to
// <romPath>.sav right now; no-op (returns 0) when the media was never
// written. The one-shot CLI driver flushes on clean exit; interactive
// front-ends (SDL GUI, Android) call this on pause/exit so game saves
// survive a killed process. 0 on success (or nothing to do), 1 on error.
int gba_flush_save(Gba* gba);


} // namespace gba
