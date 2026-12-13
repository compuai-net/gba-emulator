// Step 14: SDL2 front-end for the GBA core.
//
// Includes NOTHING but gba.h (+ SDL + plain system headers) -- the GUI
// boundary contract of the plan (enforced by scripts/check-gui-boundary,
// proven at compile time by tests/api_test.cpp).
//
//   video : software renderer, nearest-filtered integer-scaled blit of the
//           240x160 RGB555 framebuffer (same rgb555->rgb888 formula as the
//           CLI/goldens, so screenshots are pixel-identical to --png runs)
//   audio : SDL callback draining the core ring at 48 kHz; when no device is
//           available (headless / dummy driver / --audio off) a manual
//           per-frame pump keeps the ring drained and counts samples
//   keys  : arrows = D-pad, Z=A, X=B, A=L, S=R, Enter=Start, Space=Select
//   hotkeys: F1 save state, F3 load state, F4 save+load round-trip check,
//           P pause, Tab fast-forward, F fullscreen, F8 screenshot (PPM),
//           -/= window scale, Esc quit
//
// Usage: gba_gui <rom.gba> [--scale N] [--frames N] [--screenshot PATH.ppm]
//                [--audio on|off] [--fast] [--throttle]
//                [--press A,B,UP] [--state PATH]
//        --frames N runs exactly N frames then exits (headless verification
//        mode; no audio device by default, manual pump instead).
#include "gba.h"
#include <SDL2/SDL.h>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

using namespace gba;

namespace {

// ---- GBA timing (GBATEK: 16.78 MHz master clock, 280,896 cycles/frame) ----
// Real-time period of one frame: 280896 / 16,780,000 s ~= 16.740 ms (~59.73 Hz).
constexpr double kFrameMs = 1000.0 * 280896.0 / 16780000.0;

// ---- key map: scancode -> GBA key ------------------------------------------
struct KeyBind { SDL_Scancode sc; uint32_t key; };
const KeyBind kKeys[] = {
    {SDL_SCANCODE_RIGHT,  GBA_KEY_RIGHT},
    {SDL_SCANCODE_LEFT,   GBA_KEY_LEFT},
    {SDL_SCANCODE_UP,     GBA_KEY_UP},
    {SDL_SCANCODE_DOWN,   GBA_KEY_DOWN},
    {SDL_SCANCODE_Z,      GBA_KEY_A},
    {SDL_SCANCODE_X,      GBA_KEY_B},
    {SDL_SCANCODE_A,      GBA_KEY_L},
    {SDL_SCANCODE_S,      GBA_KEY_R},
    {SDL_SCANCODE_RETURN, GBA_KEY_START},
    {SDL_SCANCODE_SPACE,  GBA_KEY_SELECT},
};

// --press names (headless verification + user convenience).
struct PressBind { const char* name; uint32_t key; };
const PressBind kPresses[] = {
    {"A", GBA_KEY_A}, {"B", GBA_KEY_B}, {"L", GBA_KEY_L}, {"R", GBA_KEY_R},
    {"START", GBA_KEY_START}, {"SELECT", GBA_KEY_SELECT},
    {"UP", GBA_KEY_UP}, {"DOWN", GBA_KEY_DOWN},
    {"LEFT", GBA_KEY_LEFT}, {"RIGHT", GBA_KEY_RIGHT},
};

// RGB555 -> RGB888 -- GBA colour word: B = bits 0-4, G = bits 5-9, R = bits 10-14.
inline void rgb555_to_rgb888(uint32_t v, uint8_t* dst) {
    const uint32_t r5 = (v >> 10) & 0x1Fu;
    const uint32_t g5 = (v >> 5) & 0x1Fu;
    const uint32_t b5 = v & 0x1Fu;
    dst[0] = (uint8_t)((r5 << 3) | (r5 >> 2));
    dst[1] = (uint8_t)((g5 << 3) | (g5 >> 2));
    dst[2] = (uint8_t)((b5 << 3) | (b5 >> 2));
}

struct Gui {
    Gba* gba = nullptr;
    SDL_Window* win = nullptr;
    SDL_Renderer* ren = nullptr;
    SDL_Texture* tex = nullptr;
    SDL_AudioDeviceID dev = 0;
    // audio statistics (printed at exit)
    uint64_t cbCount = 0, cbSamples = 0, cbUnderruns = 0, pumpSamples = 0;
    // held keys (released wholesale on window-focus loss)
    uint32_t held = 0;
    std::vector<uint32_t> pressQueue;   // --press keys, applied after ROM load
    // run control
    uint32_t framesTarget = 0;   // 0 = interactive until quit
    uint32_t framesRun = 0;
    bool fast = false;           // Tab / --fast: uncapped
    bool paused = false;
    bool quit = false;
    bool fullscreen = false;
    int scale = 3;
    std::string romPath, romName, statePath, screenshotPath;
    // speed reporting
    std::chrono::steady_clock::time_point t0{};
    double emuMsEma = 0.0;       // EMA of emulation ms/frame
};

void setKey(Gui& g, uint32_t key, bool down) {
    gba_set_key(g.gba, key, down);
    if (down) g.held |= key;
    else g.held &= ~key;
}

void releaseAll(Gui& g) {
    if (g.held) { gba_set_key(g.gba, g.held, false); g.held = 0; }
}

void presentFrame(Gui& g) {
    int w = 0, h = 0;
    const uint32_t* fb = gba_get_framebuffer(g.gba, &w, &h);
    if (!fb || !g.tex) return;
    void* pixels = nullptr;
    int pitch = 0;
    if (SDL_LockTexture(g.tex, nullptr, &pixels, &pitch) != 0) return;
    uint8_t* dst = static_cast<uint8_t*>(pixels);
    for (int y = 0; y < h; y++) {
        const uint32_t* src = fb + (size_t)y * w;
        uint32_t* row = reinterpret_cast<uint32_t*>(dst + (size_t)y * pitch);
        for (int x = 0; x < w; x++) {
            uint8_t rgb[3];
            rgb555_to_rgb888(src[x], rgb);
            row[x] = 0xFF000000u | ((uint32_t)rgb[0] << 16) |
                    ((uint32_t)rgb[1] << 8) | (uint32_t)rgb[2];
        }
    }
    SDL_UnlockTexture(g.tex);
    SDL_RenderClear(g.ren);
    SDL_RenderCopy(g.ren, g.tex, nullptr, nullptr);
    SDL_RenderPresent(g.ren);
}

// SDL audio callback: drain the core ring into the stream buffer.
void SDLCALL audioCallback(void* userdata, uint8_t* stream, int len) {
    Gui* g = static_cast<Gui*>(userdata);
    g->cbCount++;
    int16_t* out = reinterpret_cast<int16_t*>(stream);
    const int maxSamples = len / 2;
    const int n = gba_get_audio(g->gba, out, maxSamples);
    if (n < maxSamples) {
        for (int i = n; i < maxSamples; i++) out[i] = 0;  // underrun: silence
        g->cbUnderruns++;
    }
    g->cbSamples += (uint64_t)n;
}

// Manual pump for the no-device case (headless / dummy driver / --audio off).
void pumpAudioManual(Gui& g) {
    int16_t scratch[1024];
    int n;
    do {
        n = gba_get_audio(g.gba, scratch, (int)(sizeof(scratch) / sizeof(scratch[0])));
        g.pumpSamples += (uint64_t)n;
    } while (n == (int)(sizeof(scratch) / sizeof(scratch[0])));
}

bool writeScreenshot(Gui& g, const std::string& path) {
    if (path.empty()) return false;
    int w = 0, h = 0;
    const uint32_t* fb = gba_get_framebuffer(g.gba, &w, &h);
    if (!fb) return false;
    std::vector<uint8_t> rgb((size_t)w * h * 3);
    for (size_t i = 0; i < (size_t)w * h; i++) rgb555_to_rgb888(fb[i], &rgb[i * 3]);
    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) { std::fprintf(stderr, "gui: cannot write screenshot '%s'\n", path.c_str()); return false; }
    std::fprintf(f, "P6\n%d %d\n255\n", w, h);
    std::fwrite(rgb.data(), 1, rgb.size(), f);
    std::fclose(f);
    std::fprintf(stderr, "gui: screenshot -> %s\n", path.c_str());
    return true;
}

void updateTitle(Gui& g) {
    const auto now = std::chrono::steady_clock::now();
    const double elapsed = std::chrono::duration<double>(now - g.t0).count();
    const double fps = elapsed > 0.0 ? (double)g.framesRun / elapsed : 0.0;
    const double speed = g.emuMsEma > 0.0 ? kFrameMs / g.emuMsEma * 100.0 : 100.0;
    char buf[256];
    std::snprintf(buf, sizeof(buf), "gba_gui -- %s -- %.0f%% (%.1f fps%s%s)",
                  g.romName.c_str(), speed > 999.0 ? 999.0 : speed, fps,
                  g.paused ? " [PAUSED]" : "", g.fast ? " [FAST]" : "");
    if (g.win) SDL_SetWindowTitle(g.win, buf);
}

void resizeWindow(Gui& g) {
    if (g.win) SDL_SetWindowSize(g.win, 240 * g.scale, 160 * g.scale);
}

bool doSaveState(Gui& g) {
    std::string err;
    const int rc = gba_save_state(g.gba, g.statePath, &err);
    if (rc != 0) std::fprintf(stderr, "gui: save-state FAILED: %s\n", err.c_str());
    else std::fprintf(stderr, "gui: state saved -> %s\n", g.statePath.c_str());
    return rc == 0;
}

bool doLoadState(Gui& g) {
    std::string err;
    const int rc = gba_load_state(g.gba, g.statePath, &err);
    if (rc != 0) std::fprintf(stderr, "gui: load-state FAILED: %s\n", err.c_str());
    else std::fprintf(stderr, "gui: state loaded <- %s (cycle %llu)\n",
                      g.statePath.c_str(), (unsigned long long)gba_cycles(g.gba));
    return rc == 0;
}

void handleEvent(Gui& g, const SDL_Event& e) {
    if (e.type == SDL_QUIT) { g.quit = true; return; }
    if (e.type == SDL_WINDOWEVENT &&
        (e.window.event == SDL_WINDOWEVENT_FOCUS_LOST ||
         e.window.event == SDL_WINDOWEVENT_HIDDEN)) {
        releaseAll(g);
        return;
    }
    if (e.type != SDL_KEYDOWN && e.type != SDL_KEYUP) return;
    const bool down = (e.type == SDL_KEYDOWN);
    const SDL_Scancode sc = e.key.keysym.scancode;
    // hotkeys (keydown only)
    if (down) {
        switch (sc) {
            case SDL_SCANCODE_ESCAPE: g.quit = true; return;
            case SDL_SCANCODE_F:
                g.fullscreen = !g.fullscreen;
                SDL_SetWindowFullscreen(g.win, g.fullscreen ? SDL_WINDOW_FULLSCREEN : 0);
                return;
            case SDL_SCANCODE_F1: doSaveState(g); return;
            case SDL_SCANCODE_F3: doLoadState(g); return;
            case SDL_SCANCODE_F4: {   // save+load round-trip check
                const bool ok = doSaveState(g) && doLoadState(g);
                std::fprintf(stderr, "gui: state round-trip %s\n", ok ? "OK" : "FAILED");
                return;
            }
            case SDL_SCANCODE_P:
                g.paused = !g.paused;
                if (g.paused) releaseAll(g);
                return;
            case SDL_SCANCODE_TAB: g.fast = !g.fast; return;
            case SDL_SCANCODE_F8:
                writeScreenshot(g, g.screenshotPath.empty() ? "gui_screenshot.ppm"
                                                            : g.screenshotPath);
                return;
            case SDL_SCANCODE_EQUALS:
            case SDL_SCANCODE_KP_PLUS:
                if (g.scale < 5) { g.scale++; resizeWindow(g); }
                return;
            case SDL_SCANCODE_MINUS:
                if (g.scale > 1) { g.scale--; resizeWindow(g); }
                return;
            default: break;
        }
    }
    for (const KeyBind& kb : kKeys)
        if (sc == kb.sc) { setKey(g, kb.key, down); return; }
}

std::string baseName(const std::string& p) {
    const size_t slash = p.find_last_of('/');
    return slash == std::string::npos ? p : p.substr(slash + 1);
}

void usage() {
    std::fprintf(stderr,
        "usage: gba_gui <rom.gba> [options]\n"
        "  --scale N          integer window scale 1..5 (default 3)\n"
        "  --frames N         run exactly N frames then exit (headless mode)\n"
        "  --screenshot PATH  write a 240x160 PPM screenshot at exit (and F8)\n"
        "  --audio on|off     force the SDL audio device on/off\n"
        "  --fast             start uncapped (Tab toggles)\n"
        "  --throttle         throttle to ~59.73 fps in --frames mode\n"
        "  --press A,B,UP     hold keys during the run (verification helper)\n"
        "  --state PATH       savestate file (default <rom>.gstate)\n");
}

} // namespace

int main(int argc, char** argv) {
    Gui g;
    std::string romPath;
    uint32_t framesTarget = 0;
    bool audioForce = false, audioOn = true, throttle = false;

    for (int i = 1; i < argc; i++) {
        const std::string a = argv[i];
        auto next = [&](const char* what) -> std::string {
            if (i + 1 >= argc) { std::fprintf(stderr, "gui: %s needs a value\n", what); std::exit(2); }
            return argv[++i];
        };
        if (a == "--help" || a == "-h") { usage(); return 0; }
        else if (a == "--scale") {
            const int v = std::atoi(next("--scale").c_str());
            g.scale = v < 1 ? 1 : (v > 5 ? 5 : v);
        }
        else if (a == "--frames") framesTarget = (uint32_t)std::strtoul(next("--frames").c_str(), nullptr, 10);
        else if (a == "--screenshot") g.screenshotPath = next("--screenshot");
        else if (a == "--audio") {
            const std::string v = next("--audio");
            audioForce = true;
            audioOn = (v == "on" || v == "1" || v == "true");
        }
        else if (a == "--fast") g.fast = true;
        else if (a == "--throttle") throttle = true;
        else if (a == "--press") {
            const std::string list = next("--press");
            size_t pos = 0;
            while (pos < list.size()) {
                const size_t comma = list.find(',', pos);
                const std::string name = list.substr(pos, comma == std::string::npos
                                                            ? std::string::npos : comma - pos);
                bool known = false;
                for (const PressBind& pb : kPresses)
                    if (name == pb.name) {
                        g.pressQueue.push_back(pb.key);   // applied after ROM load
                        known = true;
                        break;
                    }
                if (!known && !name.empty())
                    std::fprintf(stderr, "gui: unknown --press key '%s'\n", name.c_str());
                if (comma == std::string::npos) break;
                pos = comma + 1;
            }
        }
        else if (a == "--state") g.statePath = next("--state");
        else if (!a.empty() && a[0] != '-') romPath = a;
        else { std::fprintf(stderr, "gui: unknown option '%s'\n", a.c_str()); usage(); return 2; }
    }
    if (romPath.empty()) { std::fprintf(stderr, "gui: a ROM path is required\n"); usage(); return 2; }

    g.t0 = std::chrono::steady_clock::now();
    g.gba = gba_new();
    if (gba_load_rom(g.gba, romPath) != 0) {
        std::fprintf(stderr, "gui: cannot load ROM '%s'\n", romPath.c_str());
        gba_free(g.gba);
        return 1;
    }
    g.romPath = romPath;
    g.romName = baseName(romPath);
    g.framesTarget = framesTarget;
    if (g.statePath.empty()) g.statePath = romPath + ".gstate";

    // --- SDL init ------------------------------------------------------------
    // Video + events are mandatory. Audio is best-effort: on machines without
    // an audio device (headless servers, VMs, containers) SDL_Init with
    // SDL_INIT_AUDIO fails outright -- and since SDL 2.32 the dummy audio
    // driver is demand-only, so SDL_AudioInit(NULL) refuses it. We init audio
    // as a separate subsystem and fall back to the manual pump (see below).
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_EVENTS) != 0) {
        std::fprintf(stderr, "gui: SDL_Init failed: %s\n", SDL_GetError());
        gba_free(g.gba);
        return 2;
    }
    const bool audioAvailable = (SDL_InitSubSystem(SDL_INIT_AUDIO) == 0);
    if (!audioAvailable) {
        std::fprintf(stderr,
                     "gui: audio subsystem unavailable (%s) -- continuing "
                     "with manual pump\n", SDL_GetError());
    }
    SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "0");   // nearest filter
    g.win = SDL_CreateWindow(("gba_gui -- " + g.romName).c_str(),
                             SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
                             240 * g.scale, 160 * g.scale, SDL_WINDOW_SHOWN);
    if (!g.win) {
        std::fprintf(stderr, "gui: cannot create window: %s (set SDL_VIDEODRIVER=dummy for headless)\n",
                     SDL_GetError());
        SDL_Quit(); gba_free(g.gba);
        return 2;
    }
    g.ren = SDL_CreateRenderer(g.win, -1, SDL_RENDERER_SOFTWARE);
    if (!g.ren) {
        std::fprintf(stderr, "gui: cannot create renderer: %s\n", SDL_GetError());
        SDL_DestroyWindow(g.win); SDL_Quit(); gba_free(g.gba);
        return 2;
    }
    g.tex = SDL_CreateTexture(g.ren, SDL_PIXELFORMAT_ARGB8888,
                              SDL_TEXTUREACCESS_STREAMING, 240, 160);
    if (!g.tex) {
        std::fprintf(stderr, "gui: cannot create texture: %s\n", SDL_GetError());
        SDL_DestroyRenderer(g.ren); SDL_DestroyWindow(g.win); SDL_Quit(); gba_free(g.gba);
        return 2;
    }

    // Held keys from --press (applied after the ROM exists).
    for (uint32_t key : g.pressQueue) setKey(g, key, true);

    // Audio device: interactive mode defaults ON; --frames mode defaults OFF
    // (the dummy audio driver never calls back -- the manual pump proves the
    // drain path instead). --audio on|off forces either way.
    const bool framesMode = framesTarget > 0;
    const bool wantDevice = audioAvailable && (audioForce ? audioOn : !framesMode);
    if (wantDevice) {
        SDL_AudioSpec want{}, have{};
        want.freq = 48000;
        want.format = AUDIO_S16SYS;
        want.channels = 1;
        want.samples = 512;
        want.callback = audioCallback;
        want.userdata = &g;
        g.dev = SDL_OpenAudioDevice(nullptr, 0, &want, &have, 0);
        if (g.dev == 0)
            std::fprintf(stderr, "gui: audio device unavailable (%s) -- manual pump\n",
                         SDL_GetError());
        else
            SDL_PauseAudioDevice(g.dev, 0);   // SDL2: resume = unpause(0)
    }

    // --- main loop ------------------------------------------------------------
    const bool doThrottle = throttle || !framesMode;   // interactive = throttled
    auto nextFrame = std::chrono::steady_clock::now();
    const auto framePeriod = std::chrono::duration_cast<std::chrono::steady_clock::duration>(
        std::chrono::duration<double, std::milli>(kFrameMs));

    while (!g.quit) {
        SDL_Event e;
        while (SDL_PollEvent(&e)) handleEvent(g, e);
        if (g.quit) break;
        if (framesMode && g.framesRun >= g.framesTarget) break;
        if (g.paused) {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
            continue;
        }

        const auto tF = std::chrono::steady_clock::now();
        gba_run_frame(g.gba);
        g.framesRun++;
        const double emuMs = std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - tF).count();
        g.emuMsEma = g.emuMsEma == 0.0 ? emuMs : g.emuMsEma * 0.9 + emuMs * 0.1;

        if (g.dev == 0) pumpAudioManual(g);
        presentFrame(g);
        if ((g.framesRun % 60) == 0) updateTitle(g);

        if (doThrottle && !g.fast) {
            nextFrame += framePeriod;
            const auto now = std::chrono::steady_clock::now();
            if (nextFrame > now)
                std::this_thread::sleep_for(nextFrame - now);
            else
                nextFrame = now;   // behind: resync, no catch-up burst
        }
    }

    // --- shutdown -------------------------------------------------------------
    updateTitle(g);
    if (!g.screenshotPath.empty()) writeScreenshot(g, g.screenshotPath);
    if (g.dev) {
        SDL_PauseAudioDevice(g.dev, 1);
        SDL_CloseAudioDevice(g.dev);
    }
    std::fprintf(stdout,
                 "gui: frames=%u cycles=%llu audio{callbacks=%llu samples=%llu "
                 "underruns=%llu pumped=%llu} emuMs/frame~%.2f\n",
                 g.framesRun, (unsigned long long)gba_cycles(g.gba),
                 (unsigned long long)g.cbCount, (unsigned long long)g.cbSamples,
                 (unsigned long long)g.cbUnderruns, (unsigned long long)g.pumpSamples,
                 g.emuMsEma);
    SDL_DestroyTexture(g.tex);
    SDL_DestroyRenderer(g.ren);
    SDL_DestroyWindow(g.win);
    SDL_Quit();
    gba_free(g.gba);
    return 0;
}
