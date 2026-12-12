#include "ppu.hpp"
#include "bus.hpp"
#include <cstring>

namespace gba {

// ---------------------------------------------------------------- constants
// DISPCNT (0x04000000): bit 0-2 mode, 4 frame select (modes 4/5), 6 OBJ tile
// mapping (0=2D,1=1D), 7 forced blank, 8-11 BG0-3 enable, 12 OBJ enable.
// DISPSTAT (0x04000004): 0 VBlank flag, 1 HBlank flag, 2 VCount flag (RO),
// 3 VBlank IRQ en, 4 HBlank IRQ en, 5 VCount IRQ en, 8-15 LYC.
// IF bits raised: 0x0001 VBlank, 0x0002 HBlank, 0x0004 VCount match.

static constexpr uint32_t kIoBase = 0x04000000u;
static constexpr uint16_t kWhite = 0x7FFF;  // forced-blank white (RGB555)

void Ppu::reset() {
    std::memset(fb_, 0, sizeof(fb_));
    line_ = 0; cyc_ = 0; total_ = 0; flags_ = 0;
    irqDone_ = false; flagDone_ = false;
}

// ------------------------------------------------------------- raw reads
uint16_t Ppu::io16(uint32_t off) const {
    const uint8_t* io = bus_->io();          // MMIO registry storage (Step 03)
    return (uint16_t)(io[off] | (io[off + 1] << 8));
}

uint16_t Ppu::pal16(uint32_t palOff) const {
    const uint16_t* pal = bus_->palette();    // 0x05000000, 1K
    return pal[(palOff & 0x3FFu) >> 1];
}

uint16_t Ppu::vram16(uint32_t vramOff) const {
    const uint8_t* v = bus_->vram();          // 0x06000000, 96K (Step 06)
    uint32_t o = vramOff % 0x18000u;
    return (uint16_t)(v[o] | (v[o + 1] << 8));
}

uint8_t Ppu::vram8(uint32_t vramOff) const {
    const uint8_t* v = bus_->vram();
    return v[vramOff % 0x18000u];
}

// ------------------------------------------------------------- IO window
uint16_t Ppu::readIo16(uint32_t off) const {
    if (off == 0x04)  // DISPSTAT: flags (PPU) | enables+LYC (registry)
        return (uint16_t)((io16(0x04) & 0xFFF8u) | flags_);
    if (off == 0x06)  // VCOUNT: live line
        return (uint16_t)line_;
    return io16(off);
}

void Ppu::writeIo16(uint32_t off, uint16_t val) {
    // DISPCNT / DISPSTAT writes are stored by the Bus (MMIO registry); the
    // PPU only owns the flag bits, which software cannot write. VCOUNT is RO.
    bus_->write16(kIoBase + off, val, 0);
}

// ------------------------------------------------------------- timing
void Ppu::step(uint32_t cycles) {
    while (cycles > 0) {
        int take;
        if (cyc_ < kDrawEnd)         take = kDrawEnd - cyc_;
        else if (cyc_ < kHBlankFlag) take = kHBlankFlag - cyc_;
        else                         take = kLineCycles - cyc_;
        if ((uint32_t)take > cycles) take = (int)cycles;
        cyc_ += take; total_ += take; cycles -= (uint32_t)take;

        if (!irqDone_ && cyc_ >= kDrawEnd) { irqDone_ = true; beginHBlank(); }
        if (!flagDone_ && cyc_ >= kHBlankFlag) {
            flagDone_ = true;
            flags_ |= 0x0002;                    // HBlank flag (all lines)
        }
        if (cyc_ >= kLineCycles) endLine();
    }
}

void Ppu::beginHBlank() {
    // Step 06: HBlank-timed DMA (all lines -- HBlank exists on every line).
    bus_->dma().signalHBlank();
    // Dot 251: render the visible line, then raise the HBlank IRQ (visible
    // lines only; the flag itself is set two cycles later, in all lines).
    if (line_ < kVBlankLine) {
        renderLine(line_);
        // HBlank IRQ (enable = DISPSTAT bit 4) in visible lines only.
        if (io16(0x04) & 0x0010u) bus_->raiseIrq(0x0002);
    }
}

void Ppu::endLine() {
    cyc_ -= kLineCycles;
    irqDone_ = false;
    flagDone_ = false;
    int prev = line_;
    line_ = (line_ + 1) % kLines;

    // HBlank flag: cleared at the start of every line (set again at 1006).
    flags_ &= ~0x0002u;

    // VBlank flag: set for lines 160..227 (GBATEK: 68 VBlank lines),
    // cleared for lines 0..159.
    if (line_ >= kVBlankLine) flags_ |= 0x0001u;
    else flags_ &= ~0x0001u;

    // VBlank IRQ on entry into the VBlank period.
    if (prev < kVBlankLine && line_ == kVBlankLine) {
        if (io16(0x04) & 0x0008u) bus_->raiseIrq(0x0001);
        // Step 06: VBlank-timed DMA runs once per frame, here.
        bus_->dma().signalVBlank();
    }

    // LYC match -> V-Count flag + IRQ (rising edge).
    uint16_t st = io16(0x04);
    uint32_t lyc = (st >> 8) & 0xFFu;
    bool match = ((uint32_t)line_ == lyc);
    bool wasMatch = (flags_ & 0x0004u) != 0;
    if (match) flags_ |= 0x0004u; else flags_ &= ~0x0004u;
    if (match && !wasMatch && (st & 0x0020u)) bus_->raiseIrq(0x0004);
}

// ------------------------------------------------------------- rendering
// Step 07: window feature + color special effects (brightness).
//
// Window feature (GBATEK "LCD I/O Window Feature"): DISPCNT bits 13-15 enable
// the WIN0 / WIN1 / OBJ-window regions; when any region is enabled the
// "outside of windows" region is active as well.  Every pixel is classified
// into exactly one region (WIN0 > WIN1 > OBJ-window > outside) and that
// region's six-bit WININ/WINOUT mask (BG0-3, OBJ, color-effect) decides which
// layers/effects may be drawn there, AND-ed with the DISPCNT master enables.
// The OBJ-window region (DISPCNT bit 15) is not modelled yet -- its pixels
// fall through to the outside region.
//
// Color special effects (GBATEK "LCD I/O Color Special Effects"): BLDCNT
// bits 6-7 pick the mode (0=off, 1=alpha blend, 2=brighten, 3=darken), bits
// 0-5 the 1st target (BG0-3, OBJ, backdrop), bits 8-13 the 2nd target.  The
// brightness modes 2/3 use BLDY (EVY 0..16) per 5-bit channel:
//   increase  I = I + ((31-I)*EVY)>>4        decrease  I = I - ((I*EVY)>>4)
// applied to the selected 1st-target layers, gated by the region's effect bit
// (with windowing disabled they apply globally).  Alpha blend (mode 1) and
// semi-transparent OBJs are deferred to a later Step-07 checkpoint.
void Ppu::computeWinMasks(int line, uint16_t dc, WinMask* out) const {
    if ((dc & 0xE000u) == 0) {                    // windowing disabled: allow all
        for (int x = 0; x < kScreenW; x++) {
            out[x].bg = 0xF; out[x].obj = true; out[x].effect = true;
        }
        return;
    }
    uint16_t w0h = io16(0x40), w1h = io16(0x42);
    uint16_t w0v = io16(0x44), w1v = io16(0x46);
    uint16_t winin = io16(0x48), winout = io16(0x4A);
    // WINxH: bits 8-15 = X1 (left), bits 0-7 = X2 (rightmost + 1).  Garbage
    // X2>240 or X1>X2 -> X2=240 (GBATEK).  WINxV: Y1 (top) / Y2 (bottom + 1).
    int x10 = (w0h >> 8) & 0xFF, x20 = w0h & 0xFF; if (x20 > 240 || x10 > x20) x20 = 240;
    int y10 = (w0v >> 8) & 0xFF, y20 = w0v & 0xFF; if (y20 > 160 || y10 > y20) y20 = 160;
    int x11 = (w1h >> 8) & 0xFF, x21 = w1h & 0xFF; if (x21 > 240 || x11 > x21) x21 = 240;
    int y11 = (w1v >> 8) & 0xFF, y21 = w1v & 0xFF; if (y21 > 160 || y11 > y21) y21 = 160;
    bool w0en = (dc >> 13) & 1, w1en = (dc >> 14) & 1;
    for (int x = 0; x < kScreenW; x++) {
        int region;                                // 0=WIN0, 1=WIN1, 2=outside
        if (w0en && x >= x10 && x < x20 && line >= y10 && line < y20)      region = 0;
        else if (w1en && x >= x11 && x < x21 && line >= y11 && line < y21) region = 1;
        else                                                              region = 2;
        if (region == 0) {
            out[x].bg = (winin >> 0) & 0xF;  out[x].obj = (winin >> 4) & 1;  out[x].effect = (winin >> 5) & 1;
        } else if (region == 1) {
            out[x].bg = (winin >> 8) & 0xF;  out[x].obj = (winin >> 12) & 1; out[x].effect = (winin >> 13) & 1;
        } else {
            out[x].bg = (winout >> 0) & 0xF; out[x].obj = (winout >> 4) & 1; out[x].effect = (winout >> 5) & 1;
        }
    }
}

// Brightness color special effect (modes 2/3).  col is RGB555 (R 0-4, G 5-9,
// B 10-14); each channel is moved toward white (mode 2) / black (mode 3) by
// EVY/16 and clamped to 0..31.
uint16_t Ppu::applyFade(uint16_t col, int mode, int evy) {
    int r = col & 0x1F, g = (col >> 5) & 0x1F, b = (col >> 10) & 0x1F;
    if (mode == 2) {                                // brightness increase
        r += ((31 - r) * evy) >> 4; g += ((31 - g) * evy) >> 4; b += ((31 - b) * evy) >> 4;
    } else {                                        // mode 3: brightness decrease
        r -= (r * evy) >> 4; g -= (g * evy) >> 4; b -= (b * evy) >> 4;
    }
    if (r < 0) r = 0; else if (r > 31) r = 31;
    if (g < 0) g = 0; else if (g > 31) g = 31;
    if (b < 0) b = 0; else if (b > 31) b = 31;
    return (uint16_t)((b << 10) | (g << 5) | r);
}

void Ppu::renderLine(int line) {
    uint16_t dc = io16(0x00);
    uint32_t* row = fb_ + (size_t)line * kScreenW;

    if (dc & 0x0080u) {                             // forced blank: white line
        for (int x = 0; x < kScreenW; x++) row[x] = kWhite;
        return;
    }
    int mode = dc & 0x0007;
    uint16_t backdrop = pal16(0);                   // BG palette 0, color 0

    // Step 07: per-pixel window-region masks (all-allow when windowing off).
    WinMask wm[kScreenW];
    computeWinMasks(line, dc, wm);

    for (int x = 0; x < kScreenW; x++) row[x] = backdrop;

    BgPixel px[kScreenW];
    for (int x = 0; x < kScreenW; x++) { px[x].opaque = false; px[x].prio = 3; px[x].col = 0; }

    if (mode == 0) {
        // Text mode: BG0-3 (DISPCNT bits 8-11 master enables).
        int bgMask = (dc >> 8) & 0x0F;
        for (int bg = 0; bg < 4; bg++)
            if ((bgMask >> bg) & 1) renderTextBg(bg, line, wm, px);
    } else if (mode == 1) {
        // Mixed: BG0/BG1 text + BG2 affine (GBATEK BG-mode table).
        int bgMask = (dc >> 8) & 0x03;
        for (int bg = 0; bg < 2; bg++)
            if ((bgMask >> bg) & 1) renderTextBg(bg, line, wm, px);
        renderAffineBg(2, line, wm, px);          // self-gates on bit 10
    } else if (mode == 2) {
        // Affine mode: BG2 + BG3.
        renderAffineBg(2, line, wm, px);
        renderAffineBg(3, line, wm, px);
    } else if (mode == 3) {
        // 16-bit bitmap at 0x06000000, 480 bytes/line, no transparency.
        for (int x = 0; x < kScreenW; x++) {
            uint16_t c = vram16((uint32_t)line * 480u + (uint32_t)x * 2u);
            px[x].opaque = true; px[x].prio = 3; px[x].col = c;
        }
    } else if (mode == 4) {
        // Mode 4 (GBATEK "Bitmap based Modes"): 240x160, 8bpp (256 colours),
        // 2 frames selected by DISPCNT bit 4 (Frame 0 @ VRAM 0x0000, Frame 1
        // @ 0xA000; 37.5K = 240*160 used per frame).  Line stride is 240 bytes
        // (was wrongly 160 = mode-5 width -> diagonal smear on real games).
        uint32_t frame = ((dc >> 4) & 1u) ? 0xA000u : 0u;
        for (int x = 0; x < kScreenW; x++) {
            uint8_t idx = vram8(frame + (uint32_t)line * 240u + (uint32_t)x);
            if (idx == 0) continue;                 // transparent -> backdrop
            px[x].opaque = true; px[x].prio = 3;
            px[x].col = pal16((uint32_t)idx * 2u);
        }
    } else {
        // Mode 5: 160x128 16-bit bitmap, 2 frames; right 80 px = backdrop.
        uint32_t frame = ((dc >> 4) & 1u) ? 0xA000u : 0u;
        for (int x = 0; x < 160; x++) {
            uint16_t c = vram16(frame + (uint32_t)line * 320u + (uint32_t)x * 2u);
            px[x].opaque = true; px[x].prio = 3; px[x].col = c;
        }
    }

    renderObjs(line, mode, wm, backdrop, px, row);
}

void Ppu::renderTextBg(int bg, int line, const WinMask* wm, BgPixel* px) const {
    uint16_t dc = io16(0x00);
    if (!((dc >> (8 + bg)) & 1u)) return;           // BG disabled (DISPCNT master)
    uint16_t cnt = io16(8u + 2u * (uint32_t)bg);    // BGCNT
    int prio      = cnt & 0x3;
    int charBase  = (cnt >> 2) & 0x3;               // 16K blocks
    int c256      = (cnt >> 7) & 1;
    int screenBase= (cnt >> 8) & 0x1F;              // 2K units
    int size      = (cnt >> 14) & 0x3;
    uint32_t hofs = io16(0x10u + 4u * (uint32_t)bg) & 0x1FFu;
    uint32_t vofs = io16(0x12u + 4u * (uint32_t)bg) & 0x1FFu;

    int areaW = (size == 1 || size == 3) ? 512 : 256;
    int areaH = (size == 2 || size == 3) ? 512 : 256;
    uint32_t mapBase  = (uint32_t)screenBase * 0x800u;       // VRAM offset
    uint32_t charAddr = (uint32_t)charBase * 0x4000u;        // VRAM offset

    // Step 07: brightness color special effect for this BG (1st-target bits
    // 0-3; mode 2 = brighten, 3 = darken).  Gated per-pixel by the region's
    // effect bit below.
    uint16_t bldcnt = io16(0x50);
    int      fmode  = (bldcnt >> 6) & 3;
    bool     isTgt  = ((bldcnt >> bg) & 1) != 0;
    int      evy    = io16(0x54) & 0x1F; if (evy > 16) evy = 16;
    bool     doFade = isTgt && (fmode == 2 || fmode == 3);

    for (int sx = 0; sx < kScreenW; sx++) {
        // Step 07: the pixel's window region must allow this BG.
        if (!((wm[sx].bg >> bg) & 1)) continue;
        int ax = (int)((sx + hofs) % (uint32_t)areaW);
        int ay = (int)((line + vofs) % (uint32_t)areaH);
        // Multi-area maps: SC0 at base, SC1 at +800h, SC2 +1000h, SC3 +1800h.
        uint32_t aoff = 0;
        if (size == 1)      aoff = (ax >= 256) ? 0x800u : 0u;
        else if (size == 2) aoff = (ay >= 256) ? 0x800u : 0u;
        else if (size == 3) aoff = ((ay >= 256) ? 0x1000u : 0u) + ((ax >= 256) ? 0x800u : 0u);
        int tx = (ax % 256) / 8, ty = (ay % 256) / 8;
        uint16_t entry = vram16(mapBase + aoff + (uint32_t)(ty * 32 + tx) * 2u);
        int tileNo = c256 ? (entry & 0xFF) : (entry & 0x3FF);
        int hflip = (entry >> 10) & 1, vflip = (entry >> 11) & 1;
        int palNo = (entry >> 12) & 0xF;
        int lx = ax % 8, ly = ay % 8;
        if (hflip) lx = 7 - lx;
        if (vflip) ly = 7 - ly;
        uint32_t ta = charAddr + (uint32_t)tileNo * (c256 ? 64u : 32u);
        int idx;
        if (c256) {
            idx = vram8(ta + (uint32_t)ly * 8u + (uint32_t)lx);
        } else {
            uint8_t b = vram8(ta + (uint32_t)ly * 4u + (uint32_t)(lx / 2));
            idx = (lx & 1) ? (b >> 4) : (b & 0xF);
        }
        if (idx == 0) continue;                     // transparent
        uint16_t col = pal16((c256 ? 0u : (uint32_t)palNo * 32u) + (uint32_t)idx * 2u);
        if (doFade && wm[sx].effect) col = applyFade(col, fmode, evy);
        // Merge: strictly higher priority wins; equal -> lower BG number
        // (scanned first) wins (GBATEK: BG0 highest ... BG3 lowest).
        if (!px[sx].opaque || prio < px[sx].prio) {
            px[sx].opaque = true;
            px[sx].prio = (uint8_t)prio;
            px[sx].col = col;
        }
    }
}

void Ppu::renderAffineBg(int bg, int line, const WinMask* wm, BgPixel* px) const {
    uint16_t dc = io16(0x00);
    if (!((dc >> (8 + bg)) & 1u)) return;           // BG disabled (DISPCNT master)
    uint16_t cnt = io16(8u + 2u * (uint32_t)bg);    // BGCNT
    int prio      = cnt & 0x3;
    int charBase  = (cnt >> 2) & 0x3;               // 16K blocks
    int wrap      = (cnt >> 13) & 1;                // BG2/3: overflow wraparound
    int size      = (cnt >> 14) & 0x3;
    int mapPx     = 128 << size;                    // 128..1024 pixels
    int tiles     = mapPx >> 3;                     // 16..128 tiles per row
    uint32_t mapBase  = (uint32_t)((cnt >> 8) & 0x1F) * 0x800u;   // VRAM offset
    uint32_t charAddr = (uint32_t)charBase * 0x4000u;             // VRAM offset

    // Affine parameters (GBATEK 0x20-0x36): s16, 8-bit fractional portion.
    uint32_t pbase = (bg == 2) ? 0x20u : 0x30u;
    int pa = (int16_t)io16(pbase + 0u);
    int pb = (int16_t)io16(pbase + 2u);
    int pc = (int16_t)io16(pbase + 4u);
    int pd = (int16_t)io16(pbase + 6u);
    // Reference points (GBATEK 0x28-0x3E): s32, bits 0-27 used (8 fractional,
    // 19 integer, 1 sign); source position of the pixel at the display's
    // upper left.  Internal-register model: line y origin = ref + y*(dmx,dmy).
    int32_t bx = (int32_t)((uint32_t)io16(pbase + 8u) | ((uint32_t)io16(pbase + 10u) << 16));
    int32_t by = (int32_t)((uint32_t)io16(pbase + 12u) | ((uint32_t)io16(pbase + 14u) << 16));
    int32_t baseX = bx + pb * line;
    int32_t baseY = by + pd * line;

    // Brightness color special effect (same gating as renderTextBg).
    uint16_t bldcnt = io16(0x50);
    int      fmode  = (bldcnt >> 6) & 3;
    bool     isTgt  = ((bldcnt >> bg) & 1) != 0;
    int      evy    = io16(0x54) & 0x1F; if (evy > 16) evy = 16;
    bool     doFade = isTgt && (fmode == 2 || fmode == 3);

    for (int sx = 0; sx < kScreenW; sx++) {
        // Step 07: the pixel's window region must allow this BG.
        if (!((wm[sx].bg >> bg) & 1)) continue;
        int32_t sxf = baseX + pa * sx;
        int32_t syf = baseY + pc * sx;
        int srcX = sxf >> 8;                        // arithmetic shift = floor
        int srcY = syf >> 8;
        if (wrap) {
            srcX &= mapPx - 1;                      // power-of-two modulo
            srcY &= mapPx - 1;
        } else if ((unsigned)srcX >= (unsigned)mapPx ||
                   (unsigned)srcY >= (unsigned)mapPx) {
            continue;                               // transparent -> backdrop
        }
        int tx = srcX >> 3, ty = srcY >> 3;
        int tileNo = vram8(mapBase + (uint32_t)(ty * tiles + tx));
        uint32_t ta = charAddr + (uint32_t)tileNo * 64u;   // 8bpp: 64 B/tile
        int idx = vram8(ta + (uint32_t)(srcY & 7) * 8u + (uint32_t)(srcX & 7));
        if (idx == 0) continue;                     // transparent
        uint16_t col = pal16((uint32_t)idx * 2u);   // 256 colours / 1 palette
        if (doFade && wm[sx].effect) col = applyFade(col, fmode, evy);
        // Merge: strictly higher priority wins; equal -> lower BG number wins.
        if (!px[sx].opaque || prio < px[sx].prio) {
            px[sx].opaque = true;
            px[sx].prio = (uint8_t)prio;
            px[sx].col = col;
        }
    }
}

void Ppu::renderObjs(int line, int mode, const WinMask* wm, uint16_t backdrop,
                     const BgPixel* bgPx, uint32_t* row) const {
    uint16_t dc = io16(0x00);
    // NOTE: the row-composite loop at the end runs ALWAYS (BG/bitmap pixels
    // must reach the framebuffer even with OBJs disabled); only the OBJ scan
    // is gated by DISPCNT bit 12.
    const bool objEnabled = ((dc >> 12) & 1u) != 0;
    const int mapping1D = (dc >> 6) & 1;

    // Step 07: brightness color special effect for OBJ (1st-target bit 4) and
    // backdrop (bit 5).  Gated per-pixel by the region's effect bit.
    uint16_t bldcnt  = io16(0x50);
    int      fmode   = (bldcnt >> 6) & 3;
    bool     objTgt  = ((bldcnt >> 4) & 1) != 0;
    bool     bdTgt   = ((bldcnt >> 5) & 1) != 0;
    int      evy     = io16(0x54) & 0x1F; if (evy > 16) evy = 16;
    bool     objFade = objTgt && (fmode == 2 || fmode == 3);
    bool     bdFade  = bdTgt && (fmode == 2 || fmode == 3);

    struct ObjPx { bool drawn; uint8_t prio; uint16_t col; };
    ObjPx opx[kScreenW];
    for (int x = 0; x < kScreenW; x++) { opx[x].drawn = false; opx[x].prio = 3; opx[x].col = 0; }

    // Size table (GBATEK): shape 0=square,1=horizontal,2=vertical.
    static const int kW[4][4] = { {8,16,32,64}, {16,32,32,64}, {8,8,16,32}, {0,0,0,0} };
    static const int kH[4][4] = { {8,16,32,64}, {8,8,16,32},  {16,32,32,64}, {0,0,0,0} };

    if (objEnabled)
    for (int n = 0; n < 128; n++) {
        const uint8_t* o = bus_->oam() + (size_t)n * 8;
        uint16_t a0 = (uint16_t)(o[0] | (o[1] << 8));
        uint16_t a1 = (uint16_t)(o[2] | (o[3] << 8));
        uint16_t a2 = (uint16_t)(o[4] | (o[5] << 8));
        if (a0 & 0x0200u) continue;                 // bit 9: OBJ disabled
        if (a0 & 0x0100u) continue;                 // bit 8: rotation/scaling (later Step 07)
        int shape = (a0 >> 14) & 3, sc = (a1 >> 14) & 3;
        int w = kW[shape][sc], h = kH[shape][sc];
        if (w == 0) continue;                       // shape 3 = prohibited
        int y = a0 & 0xFF, x = a1 & 0x1FF;
        if (line < y || line >= y + h) continue;
        int tile = a2 & 0x3FF;
        int prio = (a2 >> 10) & 3;
        int pal  = (a2 >> 12) & 0xF;
        int c256 = (a0 >> 13) & 1;
        // OBJ tile area (GBATEK): modes 0-2 -> 0x10000-0x17FFF (32K),
        // modes 3-5 -> 0x14000-0x17FFF (16K, the rest is the bitmap frame).
        // Tile fetches wrap WITHIN the area: a linear 0x14000+num*32 walked
        // off the end of VRAM for num>=512 (verified against SpongeBob
        // BfBB's loading screen, mode 4, OBJ tiles 776-920: the old code
        // wrapped into the BG bitmap at 0x02580 -> striped garbage text).
        uint32_t tileBase = (mode <= 2) ? 0x10000u : 0x14000u;
        uint32_t tileArea = (mode <= 2) ? 0x8000u  : 0x4000u;
        uint32_t pbase = 0x200u + (c256 ? 0u : (uint32_t)pal * 32u); // palette RAM
        int py = line - y;
        int stepH = c256 ? 2 : 1;
        int wt = w / 8;

        for (int pxl = 0; pxl < w; pxl++) {
            int sx = x + pxl;
            if (sx < 0 || sx >= kScreenW) continue;
            // Step 07: the pixel's window region must allow OBJs.
            if (!wm[sx].obj) continue;
            int tx = pxl / 8, ty = py / 8;
            int tn;
            if (!mapping1D) tn = tile + tx * stepH + ty * 32;
            else            tn = tile + ty * wt * stepH + tx * stepH;
            if (c256 && !mapping1D) tn &= ~1;       // 2D mapping: low bit ignored
            tn &= 0x3FF;
            uint32_t ta = tileBase + ((uint32_t)tn * 32u % tileArea);
            int lx = pxl % 8, ly = py % 8;
            if (a1 & 0x1000u) lx = 7 - lx;          // bit 12: horizontal flip
            if (a1 & 0x2000u) ly = 7 - ly;          // bit 13: vertical flip
            int idx;
            if (c256) {
                idx = vram8(ta + (uint32_t)ly * 8u + (uint32_t)lx);
            } else {
                uint8_t b = vram8(ta + (uint32_t)ly * 4u + (uint32_t)(lx / 2));
                idx = (lx & 1) ? (b >> 4) : (b & 0xF);
            }
            if (idx == 0) continue;                 // transparent
            uint16_t col = pal16(pbase + (uint32_t)idx * 2u);
            if (objFade && wm[sx].effect) col = applyFade(col, fmode, evy);
            // vs BG: OBJ wins ties (GBATEK). vs OBJ: strictly higher priority
            // replaces; equal -> lower OAM index (scanned first) wins.
            if (prio <= bgPx[sx].prio &&
                (!opx[sx].drawn || prio < opx[sx].prio)) {
                opx[sx].drawn = true; opx[sx].prio = (uint8_t)prio; opx[sx].col = col;
            }
        }
    }

    for (int sx = 0; sx < kScreenW; sx++) {
        if (opx[sx].drawn)          row[sx] = opx[sx].col;
        else if (bgPx[sx].opaque)   row[sx] = bgPx[sx].col;
        else {                                       // backdrop (optionally faded)
            uint16_t c = backdrop;
            if (bdFade && wm[sx].effect) c = applyFade(c, fmode, evy);
            row[sx] = c;
        }
    }
}

} // namespace gba
