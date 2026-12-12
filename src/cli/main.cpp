// Headless GBA driver. Step 02: --trace, --png, --wav + golden-test hooks.
#include "gba.h"
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "stb_image_write.h"
#include <cstdio>
#include <cstring>
#include <cstdint>
#include <fstream>
#include <string>

static void usage() {
    std::printf(
        "gba_cli - headless GBA emulator driver\n"
        "\n"
        "Usage: gba_cli --rom <file.gba> [options]\n"
        "\n"
        "Options:\n"
        "  -h, --help            show this help\n"
        "      --rom <path>      ROM file to run (required)\n"
        "      --frames <N>      number of frames to run (default 60)\n"
        "      --max-cycles <N>  cycle budget (overrides frames-based budget)\n"
        "      --dump-ewram      scripted EWRAM self-test through the Bus\n"
        "      --trace <path>    write access/instruction trace log\n"
        "      --png <path>      write framebuffer as 240x160 PNG\n"
        "      --wav <path>      write audio ring as 48 kHz mono 16-bit WAV\n"
        "      --sav <path>      cartridge save file (default <rom>.sav)   [Step 11]\n"
        "      --sav-state <p>   alias of --sav\n"
        "      --save <media>    force save media: sram/flash/eeprom4k/"
        "eeprom8k/none (default auto)\n"
        "      --sav-size <N>    force backing-store size in bytes (e.g. 128K flash)\n"
        "      --save-state <p>  write the full machine state to <p> after the run [Step 12]\n"
        "      --load-state <p>  load machine state from <p> at boot, then run --frames more\n"
        "      --bench           print wall-clock speed vs. real GBA (Step 13 perf)\n");
}

// RGB555 (GBA framebuffer/palette word) -> RGB888 triple.
// The GBA stores 15-bit colour as R in bits 0-4, G in bits 5-9, B in bits 10-14
// (red = 0x001F, green = 0x03E0, blue = 0x7C00), matching Ppu::applyFade.
static inline void rgb555_to_rgb888(uint32_t v, uint8_t* dst) {
    uint32_t r5 = v & 0x1Fu;
    uint32_t g5 = (v >> 5) & 0x1Fu;
    uint32_t b5 = (v >> 10) & 0x1Fu;
    dst[0] = (uint8_t)((r5 << 3) | (r5 >> 2));
    dst[1] = (uint8_t)((g5 << 3) | (g5 >> 2));
    dst[2] = (uint8_t)((b5 << 3) | (b5 >> 2));
}

static bool writePng(const std::string& path, const std::vector<uint32_t>& fb) {
    static std::vector<uint8_t> rgb;
    rgb.resize(fb.size() * 3);
    for (size_t i = 0; i < fb.size(); i++)
        rgb555_to_rgb888(fb[i], &rgb[i * 3]);
    return stbi_write_png(path.c_str(), 240, 160, 3, rgb.data(), 240 * 3) != 0;
}

static bool writeWav(const std::string& path, const std::vector<int16_t>& samples) {
    std::ofstream f(path, std::ios::binary | std::ios::trunc);
    if (!f) return false;
    const uint32_t rate = 48000;
    const uint32_t dataSize = (uint32_t)samples.size() * 2;
    const uint32_t chunkSize = 36 + dataSize;
    auto u32le = [&](uint32_t v) { f.put(v & 0xFF); f.put((v >> 8) & 0xFF); f.put((v >> 16) & 0xFF); f.put((v >> 24) & 0xFF); };
    auto u16le = [&](uint16_t v) { f.put(v & 0xFF); f.put((v >> 8) & 0xFF); };
    f.write("RIFF", 4); u32le(chunkSize); f.write("WAVE", 4);
    f.write("fmt ", 4); u32le(16); u16le(1); u16le(1); u32le(rate);
    u32le(rate * 2); u16le(2); u16le(16);
    f.write("data", 4); u32le(dataSize);
    for (int16_t s : samples) { u16le((uint16_t)s); }
    return f.good();
}

int main(int argc, char** argv) {
    gba::Config cfg;
    bool haveRom = false;
    for (int i = 1; i < argc; i++) {
        std::string a = argv[i];
        auto need = [&](const char* what) -> const char* {
            if (i + 1 >= argc) { std::fprintf(stderr, "error: %s needs a value\n", what); std::exit(2); }
            return argv[++i];
        };
        if (a == "-h" || a == "--help") { usage(); return 0; }
        else if (a == "--rom")        { cfg.romPath = need("--rom"); haveRom = true; }
        else if (a == "--frames")     { cfg.frames = (uint32_t)std::stoul(need("--frames")); }
        else if (a == "--max-cycles") { cfg.maxCycles = (uint32_t)std::stoul(need("--max-cycles")); }
        else if (a == "--dump-ewram") { cfg.dumpEwram = true; }
        else if (a == "--trace")      { cfg.tracePath = need("--trace"); }
        else if (a == "--png")        { cfg.pngPath = need("--png"); }
        else if (a == "--wav")        { cfg.wavPath = need("--wav"); }
        else if (a == "--sav" || a == "--sav-state") { cfg.savPath = need(a.c_str()); }
        else if (a == "--save")       { cfg.saveType = need("--save"); }
        else if (a == "--sav-size")   { cfg.savSize = (uint32_t)std::stoul(need("--sav-size")); }
        else if (a == "--save-state") { cfg.saveStatePath = need("--save-state"); }
        else if (a == "--load-state") { cfg.loadStatePath = need("--load-state"); }
        else if (a == "--bench")      { cfg.bench = true; }
        else { std::fprintf(stderr, "error: unknown option '%s'\n", a.c_str()); usage(); return 2; }
    }
    if (!haveRom) { std::fprintf(stderr, "error: --rom is required\n"); usage(); return 2; }

    gba::Result res;
    int rc = gba::gba_run(cfg, res);
    if (rc != 0) return rc;

    if (!cfg.pngPath.empty()) {
        if (!writePng(cfg.pngPath, res.fb)) {
            std::fprintf(stderr, "error: cannot write PNG '%s'\n", cfg.pngPath.c_str());
            return 3;
        }
    }
    if (!cfg.wavPath.empty()) {
        if (!writeWav(cfg.wavPath, res.audio)) {
            std::fprintf(stderr, "error: cannot write WAV '%s'\n", cfg.wavPath.c_str());
            return 3;
        }
    }

    std::printf("ran %llu frames, %llu cycles, ROM=%s",
                (unsigned long long)res.frames, (unsigned long long)res.cycles, cfg.romPath.c_str());
    if (!cfg.tracePath.empty()) std::printf(", trace=%s", cfg.tracePath.c_str());
    if (!cfg.pngPath.empty())   std::printf(", png=%s (240x160 fb)", cfg.pngPath.c_str());
    if (!cfg.wavPath.empty())   std::printf(", wav=%s (%zu samples)", cfg.wavPath.c_str(), res.audio.size());
    if (!res.saveMedia.empty() && res.saveMedia != "none")
        std::printf(", save=%s%s", res.saveMedia.c_str(),
                    res.saveWritten ? " (written)" : "");
    std::printf("\n");
    // Step 13: performance bench. The GBA master clock is 16.78 MHz and a
    // frame is 280,896 cycles (16.74 ms), so speedup = emulated-seconds / wall.
    if (cfg.bench && res.realSeconds > 0) {
        const double gbaSeconds = (double)res.cycles / 16780000.0;
        const double speedup = gbaSeconds / res.realSeconds;
        const double msPerFrame = res.frames ? (res.realSeconds * 1000.0 / (double)res.frames) : 0;
        std::printf("bench: %.3f s wall for %llu frames -> %.3f ms/frame, %.2fx real GBA speed\n",
                    res.realSeconds, (unsigned long long)res.frames, msPerFrame, speedup);
        if (msPerFrame > 16.6)
            std::printf("bench: WARN %.3f ms/frame exceeds the 16.6 ms (60 fps) budget\n", msPerFrame);
    }
    return 0;
}
