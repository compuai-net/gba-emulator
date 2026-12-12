// Step 14: the public front-end API (include/gba.h) implemented on Machine.
// The GUI links gba_core but includes NOTHING but gba.h -- this file is the
// only place where the opaque Gba handle meets the core internals.
#include "gba.h"
#include "machine.hpp"
#include "savestate.hpp"

namespace gba {

struct Gba {
    Machine m;
    std::string title;
};

Gba* gba_new() { return new Gba(); }

void gba_free(Gba* gba) { delete gba; }

int gba_load_rom(Gba* gba, const std::string& romPath) {
    if (!gba) return 1;
    gba->title.clear();
    if (!gba->m.boot(romPath)) return 1;
    gba->title = gba->m.cart.title;
    return 0;
}

uint64_t gba_run_frame(Gba* gba) {
    return gba ? gba->m.runFrame() : 0;
}

const uint32_t* gba_get_framebuffer(Gba* gba, int* w, int* h) {
    if (!gba) { if (w) *w = 0; if (h) *h = 0; return nullptr; }
    if (w) *w = Machine::kFbW;
    if (h) *h = Machine::kFbH;
    return gba->m.fb();
}

int gba_get_audio(Gba* gba, int16_t* out, int maxSamples) {
    if (!gba || !out || maxSamples <= 0) return 0;
    return (int)gba->m.ring.readSome(out, (uint32_t)maxSamples);
}

void gba_set_key(Gba* gba, uint32_t keyMask, bool pressed) {
    if (gba) gba->m.bus.setKey((uint16_t)(keyMask & 0x3FFu), pressed);
}

const char* gba_get_title(Gba* gba) {
    return gba ? gba->title.c_str() : "";
}

uint64_t gba_cycles(Gba* gba) {
    return gba ? gba->m.cpu.cycles : 0;
}

int gba_save_state(Gba* gba, const std::string& path, std::string* err) {
    if (!gba) { if (err) *err = "null handle"; return 1; }
    std::string e;
    if (!savestate::saveFile(path, gba->m.bus, gba->m.cpu, gba->m.ppu, gba->m.apu, &e)) {
        if (err) *err = e.empty() ? "save failed" : e;
        return 1;
    }
    return 0;
}

int gba_load_state(Gba* gba, const std::string& path, std::string* err) {
    if (!gba) { if (err) *err = "null handle"; return 1; }
    std::string e;
    if (!savestate::loadFile(path, gba->m.bus, gba->m.cpu, gba->m.ppu, gba->m.apu, &e)) {
        if (err) *err = e.empty() ? "load failed" : e;
        return 1;
    }
    return 0;
}

int gba_flush_save(Gba* gba) {
    if (!gba) return 1;
    auto& cs = gba->m.bus.cartSave();
    if (!cs.dirty()) return 0;
    return cs.saveFile(gba->m.savPath) ? 0 : 1;
}

} // namespace gba
