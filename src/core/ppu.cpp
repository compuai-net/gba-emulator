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
void Ppu::renderLine(int line) {
    uint16_t dc = io16(0x00);
    uint32_t* row = fb_ + (size_t)line * kScreenW;

    if (dc & 0x0080u) {                       // forced blank: white line
        for (int x = 0; x < kScreenW; x++) row[x] = kWhite;
        return;
    }
    int mode = dc & 0x0007;
    uint16_t backdrop = pal16(0);             // BG palette 0, color 0
    for (int x = 0; x < kScreenW; x++) row[x] = backdrop;

    BgPixel px[kScreenW];
    for (int x = 0; x < kScreenW; x++) { px[x].opaque = false; px[x].prio = 3; px[x].col = 0; }

    if (mode <= 2) {
        // Text modes. Mode 0: BG0-3; mode 1: BG0/BG1 (BG2 affine = Step 07);
        // mode 2: affine only -> backdrop until Step 07.
        int bgMask = 0;
        if (mode == 0) bgMask = (dc >> 8) & 0x0F;
        else if (mode == 1) bgMask = 0x03;
        for (int bg = 0; bg < 4; bg++)
            if ((bgMask >> bg) & 1) renderTextBg(bg, line, px);
    } else if (mode == 3) {
        // 16-bit bitmap at 0x06000000, 480 bytes/line, no transparency.
        for (int x = 0; x < kScreenW; x++) {
            uint16_t c = vram16((uint32_t)line * 480u + (uint32_t)x * 2u);
            px[x].opaque = true; px[x].prio = 3; px[x].col = c;
        }
    } else if (mode == 4) {
        // 8-bit bitmap, 2 frames (DISPCNT bit 4); color 0 = transparent.
        uint32_t frame = ((dc >> 4) & 1u) ? 0xA000u : 0u;
        for (int x = 0; x < kScreenW; x++) {
            uint8_t idx = vram8(frame + (uint32_t)line * 160u + (uint32_t)x);
            if (idx == 0) continue;           // transparent -> backdrop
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

    renderObjs(line, mode, px, row);
}

void Ppu::renderTextBg(int bg, int line, BgPixel* px) const {
    uint16_t dc = io16(0x00);
    if (!((dc >> (8 + bg)) & 1u)) return;     // BG disabled
    uint16_t cnt = io16(8u + 2u * (uint32_t)bg);   // BGCNT
    int prio      = cnt & 0x3;
    int charBase  = (cnt >> 2) & 0x3;          // 16K blocks
    int c256      = (cnt >> 7) & 1;
    int screenBase= (cnt >> 8) & 0x1F;         // 2K units
    int size      = (cnt >> 14) & 0x3;
    uint32_t hofs = io16(0x10u + 4u * (uint32_t)bg) & 0x1FFu;
    uint32_t vofs = io16(0x12u + 4u * (uint32_t)bg) & 0x1FFu;

    int areaW = (size == 1 || size == 3) ? 512 : 256;
    int areaH = (size == 2 || size == 3) ? 512 : 256;
    uint32_t mapBase  = (uint32_t)screenBase * 0x800u;       // VRAM offset
    uint32_t charAddr = (uint32_t)charBase * 0x4000u;        // VRAM offset

    for (int sx = 0; sx < kScreenW; sx++) {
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
        if (idx == 0) continue;               // transparent
        uint16_t col = pal16((c256 ? 0u : (uint32_t)palNo * 32u) + (uint32_t)idx * 2u);
        // Merge: strictly higher priority wins; equal -> lower BG number
        // (scanned first) wins (GBATEK: BG0 highest ... BG3 lowest).
        if (!px[sx].opaque || prio < px[sx].prio) {
            px[sx].opaque = true;
            px[sx].prio = (uint8_t)prio;
            px[sx].col = col;
        }
    }
}

void Ppu::renderObjs(int line, int mode, const BgPixel* bgPx, uint32_t* row) const {
    uint16_t dc = io16(0x00);
    // NOTE: the row-composite loop at the end runs ALWAYS (BG/bitmap pixels
    // must reach the framebuffer even with OBJs disabled); only the OBJ scan
    // is gated by DISPCNT bit 12.
    const bool objEnabled = ((dc >> 12) & 1u) != 0;
    const int mapping1D = (dc >> 6) & 1;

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
        if (a0 & 0x0200u) continue;           // bit 9: OBJ disabled
        if (a0 & 0x0100u) continue;           // bit 8: rotation/scaling (Step 07)
        int shape = (a0 >> 14) & 3, sc = (a1 >> 14) & 3;
        int w = kW[shape][sc], h = kH[shape][sc];
        if (w == 0) continue;                 // shape 3 = prohibited
        int y = a0 & 0xFF, x = a1 & 0x1FF;
        if (line < y || line >= y + h) continue;
        int tile = a2 & 0x3FF;
        int prio = (a2 >> 10) & 3;
        int pal  = (a2 >> 12) & 0xF;
        int c256 = (a0 >> 13) & 1;
        uint32_t tileBase = (mode <= 2) ? 0x10000u : 0x14000u;  // VRAM offset
        uint32_t pbase = 0x200u + (c256 ? 0u : (uint32_t)pal * 32u); // palette RAM
        int py = line - y;
        int stepH = c256 ? 2 : 1;
        int wt = w / 8;

        for (int pxl = 0; pxl < w; pxl++) {
            int sx = x + pxl;
            if (sx < 0 || sx >= kScreenW) continue;
            int tx = pxl / 8, ty = py / 8;
            int tn;
            if (!mapping1D) tn = tile + tx * stepH + ty * 32;
            else            tn = tile + ty * wt * stepH + tx * stepH;
            if (c256 && !mapping1D) tn &= ~1;  // 2D mapping: low bit ignored
            tn &= 0x3FF;
            if (mode > 2 && tn < 512) continue; // bitmap modes: tiles 0-511 ignored
            uint32_t ta = tileBase + (uint32_t)tn * 32u;
            int lx = pxl % 8, ly = py % 8;
            if (a1 & 0x1000u) lx = 7 - lx;     // bit 12: horizontal flip
            if (a1 & 0x2000u) ly = 7 - ly;     // bit 13: vertical flip
            int idx;
            if (c256) {
                idx = vram8(ta + (uint32_t)ly * 8u + (uint32_t)lx);
            } else {
                uint8_t b = vram8(ta + (uint32_t)ly * 4u + (uint32_t)(lx / 2));
                idx = (lx & 1) ? (b >> 4) : (b & 0xF);
            }
            if (idx == 0) continue;            // transparent
            uint16_t col = pal16(pbase + (uint32_t)idx * 2u);
            // vs BG: OBJ wins ties (GBATEK). vs OBJ: strictly higher priority
            // replaces; equal -> lower OAM index (scanned first) wins.
            if (prio <= bgPx[sx].prio &&
                (!opx[sx].drawn || prio < opx[sx].prio)) {
                opx[sx].drawn = true; opx[sx].prio = (uint8_t)prio; opx[sx].col = col;
            }
        }
    }

    for (int sx = 0; sx < kScreenW; sx++) {
        if (opx[sx].drawn) row[sx] = opx[sx].col;
        else if (bgPx[sx].opaque) row[sx] = bgPx[sx].col;
        // else: backdrop (row pre-filled)
    }
}

} // namespace gba
