#pragma once
// Step 14: the interactive machine. One owner of Bus/PPU/APU/CPU/audio ring
// with the BIOS-less boot sequence and the golden-verified cycle loop
// extracted verbatim from gba_run (Steps 06-13). The CLI (gba_run) and the
// public front-end API (gba_new/... in gba_api.cpp) both drive a Machine.
// The loop body in machine.cpp must stay byte-identical or the goldens break.
#include <cstdint>
#include <string>
#include "bus.hpp"
#include "cpu.hpp"
#include "ppu.hpp"
#include "apu.hpp"
#include "audio.hpp"
#include "cart.hpp"

namespace gba {

// Optional .sav overrides for boot() (empty = CLI defaults).
struct SavOpts {
    std::string path;       // "" -> romPath + ".sav"
    std::string forceType;  // "" / "auto" -> sniff; else sram/flash/eeprom4k/eeprom8k/none
    uint32_t forceSize = 0;
};

class Machine {
public:
    static constexpr int kFbW = 240, kFbH = 160;

    Machine();

    // bus.loadRom + cart.parse + .sav load + BIOS-less reset -- the exact
    // sequence gba_run used before Step 14. false = ROM could not be loaded.
    bool boot(const std::string& romPath, const SavOpts& sav = SavOpts{});

    // Run until cpu.cycles >= target. Heartbeat diagnostics (the former
    // gba_run GBA_HEARTBEAT block, same format) when hbEvery > 0.
    void runToCycle(uint64_t target, uint64_t hbEvery = 0);

    // Run exactly one frame (Ppu::kFrameCycles). Returns cycles executed.
    uint64_t runFrame();

    const uint32_t* fb() const { return ppu.fb(); }

    Bus bus;
    Ppu ppu;
    Apu apu;
    Cpu cpu;
    AudioRing ring;
    Cartridge cart;
    std::string romPath;
    std::string savPath;   // resolved .sav path used by boot()
    bool savLoaded = false;
    // Windows-boot-crash hardening (Option a, 2026-12-12): boot() failing must
    // never leave a zeroed CPU that runToCycle()/runFrame() would happily step
    // (fetch at r[15]-8 = 0xfffffff8 -- the exact parked Windows signature).
    // The guard below turns that silent failure into a loud refusal.
    bool booted = false;

private:
    Machine(const Machine&) = delete;
    Machine& operator=(const Machine&) = delete;
};

} // namespace gba
