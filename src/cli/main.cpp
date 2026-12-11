// Headless GBA driver (Step 02 will extend: --trace, --png, --wav, goldens).
#include "gba.h"
#include <cstdio>
#include <cstring>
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
        "      --dump-ewram      EWRAM wiring self-test\n"
        "  (Step 02 adds: --trace, --png, --wav)\n");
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
        else if (a == "--rom")       { cfg.romPath = need("--rom"); haveRom = true; }
        else if (a == "--frames")    { cfg.frames = (uint32_t)std::stoul(need("--frames")); }
        else if (a == "--max-cycles"){ cfg.maxCycles = (uint32_t)std::stoul(need("--max-cycles")); }
        else if (a == "--dump-ewram"){ cfg.dumpEwram = true; }
        else { std::fprintf(stderr, "error: unknown option '%s'\n", a.c_str()); usage(); return 2; }
    }
    if (!haveRom) { std::fprintf(stderr, "error: --rom is required\n"); usage(); return 2; }

    gba::Result res;
    int rc = gba::gba_run(cfg, res);
    if (rc != 0) return rc;
    std::printf("ran %llu frames, %llu cycles, ROM=%s\n",
                (unsigned long long)res.frames, (unsigned long long)res.cycles, cfg.romPath.c_str());
    return 0;
}
