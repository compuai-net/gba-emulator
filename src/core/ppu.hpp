#pragma once
// Step 06: PPU -- dot-driven timing state machine + video rendering.
//
// Timing (GBATEK "LCD Dimensions and Timings" / DISPSTAT / VCOUNT):
//   frame  = 228 lines * 1232 cycles = 280,896 cycles (~59.73 Hz @16.78MHz)
//   line   = 308 dots * 4 cycles; draw window ends at cycle 1004 (dot 251),
//            HBlank = cycles 1004..1231.
//   HBlank flag (DISPSTAT bit 1): set at cycle 1006 in EVERY line (GBATEK:
//            "H-Blank flag is 0 for a total of 1006 cycles" -> high 226);
//            the HBlank IRQ (DISPSTAT bit 4 enable -> IF bit 1) fires at
//            cycle 1004 in visible lines only.
//   VBlank flag (DISPSTAT bit 0): set in lines 160..226, NOT in 227, cleared
//            at line 0; VBlank IRQ (bit 3 enable -> IF bit 0) on entry to
//            line 160.  VCOUNT = current line (0..227).
//   LYC (DISPSTAT bits 8-15) match -> V-Count flag (bit 2) + IRQ (bit 5
//   enable -> IF bit 2).
//
// Rendered at HBlank start of each visible line -- never a whole-frame
// VBlank shortcut (plan Step 06 risk register: dot-accurate from the start).
//
// Implemented (GBATEK-verified):
//   - Mode 0 (text BG0-3), mode 1 (text BG0/BG1; BG2 affine = Step 07),
//     mode 3 (16-bit bitmap), mode 4 (8-bit bitmap, 2 frames), mode 5
//     (160x128 bitmap, 2 frames).
//   - BG: BGCNT (priority/char base/color depth/screen base/size), map entry
//     (tile 0-9, HFlip bit 10, VFlip bit 11, palette 12-15), 4/8bpp tiles,
//     HOFS/VOFS scrolling with wraparound, 256x256..512x512 multi-area maps,
//     backdrop = BG palette 0 color 0.
//   - OBJ: OAM (attr0 Y/disable/mode/256c/shape, attr1 X/flips/size, attr2
//     tile/priority/palette), 8x8..64x64 + rect shapes, 4/8bpp, 2D/1D tile
//     mapping (DISPCNT bit 6), OBJ palette RAM, color 0 transparent,
//     priority vs BG (OBJ wins ties per GBATEK) and vs OBJ (lower index
//     wins ties).
//   - Forced blank (DISPCNT bit 7) -> white line.
//   - Step 07: Windows WIN0/WIN1 + outside region (DISPCNT bits 13-14,
//     WIN0H/V, WIN1H/V, WININ/WINOUT masks; WIN0 > WIN1 > outside priority;
//     a layer shows only if BOTH its DISPCNT master bit and the region mask
//     bit are set).
//   - Step 07: color special effects -- brightness increase/decrease (BLDCNT
//     mode 2/3 + BLDY EVY 0..16), gated by the region effect bit; backdrop
//     (BD 1st-target bit 5) included.
//
// NOT implemented (later steps; documented deviations in WORKSTATE.md):
//   - Step 07: affine BG2/BG3 (modes 1/2) -- A-D matrices (s16 Q8.8 @
//     0x20-0x36), reference points (s32, bits 0-27 @ 0x28-0x3E), per-scanline
//     internal-register model (origin = ref + line*(dmx,dmy)), 1-byte map
//     entries (tile 0-255, no flips), 8bpp tiles (256 colours / 1 palette),
//     overflow wraparound (BGCNT bit 13) or transparency, priority + window
//     masks + brightness effects like text BGs.  Deviations: mid-frame
//     reference-point writes are not latched per-scanline (pure-function
//     model per plan Step 07 note); OBJs with attr0 bit 8 (rot/scal) still
//     skipped (later checkpoint).
//   - OBJ-window region (DISPCNT bit 15), alpha blending (BLDCNT mode 1) +
//     semi-transparent OBJs, mosaic, audio DMA/AFR -- later checkpoints.
//   - CPU access windows (VRAM/OAM/palette H/VBlank restrictions, DISPCNT
//     bit 5) not enforced -- real hardware inserts waitstates without data
//     loss, so unrestricted access is observationally equivalent here.
//   - Bitmap layers get priority 3 (OBJs always on top of opaque bitmap
//     pixels). Mode 4 "OBJs behind bitmap" nuance not modelled.
//   - Out-of-range map/char addresses wrap within the flat 96K VRAM.
//   - FB words store the GBA RGB555 palette value (R bits 0-4, G 5-9,
//     B 10-14, bit 15 ignored); the CLI maps to RGB888.
#include <cstdint>
#include <cstddef>

namespace gba {
    class Writer;
    class Reader;

class Bus;  // fwd decl; ppu.hpp includes no project headers -> no cycles

struct Ppu {
    static constexpr int kScreenW = 240, kScreenH = 160;
    static constexpr int kLineCycles = 1232;          // 308 dots * 4
    static constexpr int kLines = 228;                // 160 visible + 68
    static constexpr int kFrameCycles = kLineCycles * kLines;  // 280,896
    static constexpr int kDrawEnd = 1004;             // dot 251 = HBlank start
    static constexpr int kHBlankFlag = 1006;         // flag high for 226 cyc
    static constexpr int kVBlankLine = 160;

    explicit Ppu(Bus* bus) : bus_(bus) {}

    void reset();
    // Advance the timing state machine by `cycles` CPU cycles (call once per
    // instruction with the instruction's cycle cost). Renders each visible
    // line at its HBlank start, updates flags/VCOUNT and raises IF bits.
    void step(uint32_t cycles);

    // IO window helpers (off = addr - 0x04000000).
    uint16_t readIo16(uint32_t off) const;   // 0x00 DISPCNT, 0x04 DISPSTAT, 0x06 VCOUNT
    void     writeIo16(uint32_t off, uint16_t val);

    uint16_t dispstatFlags() const { return flags_ & 0x0007; }  // bits 0-2
    int      line() const { return line_; }
    const uint32_t* fb() const { return fb_; }
    uint32_t totalCycles() const { return total_; }
    // Test hook: render one line immediately, ignoring timing.
    void renderLineNow(int line) { renderLine(line); }
    // Step 12: savestates (framebuffer + dot-timing state).
    void saveState(Writer& w) const;
    bool loadState(Reader& rd);

private:
    Bus* bus_;
    uint32_t fb_[kScreenW * kScreenH] = {};
    int line_ = 0;        // 0..227
    int cyc_ = 0;         // 0..1231 within the line
    uint32_t total_ = 0;  // cycles since reset (frame-budget drivers)
    uint16_t flags_ = 0;  // DISPSTAT bits 0-2 (VBlank | HBlank | VCount)
    bool irqDone_ = false;   // HBlank IRQ fired for the current line
    bool flagDone_ = false;  // HBlank flag set for the current line

    // Raw register/memory reads (no trace spam -- PPU-internal).
    uint16_t io16(uint32_t off) const;
    uint16_t pal16(uint32_t palOff) const;    // palette RAM offset 0..0x3FF
    uint16_t vram16(uint32_t vramOff) const;  // flat 96K VRAM offset
    uint8_t  vram8(uint32_t vramOff) const;

    void beginHBlank();
    void endLine();
    void renderLine(int line);

    // Text-mode BG layer merge state (per line).
    struct BgPixel { bool opaque; uint8_t prio; uint16_t col; };
    // Step 07: per-pixel window-region mask (GBATEK "LCD I/O Window
    // Feature"): which BGs / OBJ / color special effects may be drawn at
    // this pixel.
    struct WinMask { uint8_t bg;   // bit i = BGi allowed in this region
                     bool  obj;    // OBJ allowed
                     bool  effect; // color special effect allowed
    };
    void computeWinMasks(int line, uint16_t dc, WinMask* out) const;
    static uint16_t applyFade(uint16_t col, int mode, int evy); // brightness +/-
    void renderTextBg(int bg, int line, const WinMask* wm, BgPixel* px) const;
    // Step 07: affine BG2/BG3 (modes 1/2) -- 8bpp tiles, 1-byte map entries
    // (GBATEK: rot/scal is always 256 colours / 1 palette).
    void renderAffineBg(int bg, int line, const WinMask* wm, BgPixel* px) const;
    // OBJ pass; composites over the BG state (text) or directly (bitmap).
    void renderObjs(int line, int mode, const WinMask* wm, uint16_t backdrop,
                    const BgPixel* bgPx, uint32_t* row) const;
};

} // namespace gba
