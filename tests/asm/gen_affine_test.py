#!/usr/bin/env python3
"""Generate tests/roms/affine.gba -- Step-07 affine BG2/BG3 ROM (Mode 2).

Acceptance artefact (plan Step 07): "Affine test ROM animates (F-Zero-style
starfield / Mode 1 demo)."

Scene (Mode 2, DISPCNT = mode | BG2 | BG3):
  * BG2 (prio 0): 45-degree rotated vertical stripes, red over transparent
      (PA=181, PB=-181, PC=181, PD=181 -- cos/sin ~ 181/256 in Q8.8),
      wraparound on (BGCNT2 bit 13), reference point X animated by +1 source
      pixel (256 in Q8.8) per VBlank -> the stripe field slides/rotates.
  * BG3 (prio 1): 2x magnified vertical stripes, green (PA=PD=128 = 0.5
      px/px in Q8.8 -> each source pixel covers 2 screen pixels), static.
  * Backdrop: black (palette[0] = 0).

Tiles are 8bpp (GBATEK: rot/scal is always 256 colours / 1 palette):
  * BG2 tile 0 @ VRAM 0x4000 (charbase 1): byte = lx&1 ? idx1 : idx0.
  * BG3 tile 0 @ VRAM 0x8000 (charbase 2): byte = lx&1 ? idx2 : idx0.
Maps are 1 byte per tile (GBATEK rot/scal map format), size 0 = 16x16 tiles
(128x128 px, 256 B): BG2 map @ VRAM 0 (screenbase 0), BG3 map @ VRAM 0x800
(screenbase 1); every entry = tile 0.

Encodings derived with keystone (ARM mode).  Every data-processing immediate
is validated against the ARM "8-bit rotated-even" rule BEFORE assembly (the
Mode-3 0xFFFF lesson), mirroring gen_winfx_test.py (with the validator's
operator-precedence fixed).
"""
import sys, re
sys.path.insert(0, '/workspace/.local/lib/python3.12/site-packages')
import keystone

ROM_SIZE = 0x400
OUT = "/workspace/gba-emulator/tests/roms/affine.gba"

# ------------------------------------------------------------------- ASM
# boot (offset 0x000): just branch to main (all init lives in main @0x100).
BOOT = """
boot:
    b     main
"""

# main (offset 0x100): palette + tiles + maps + affine IO + VBlank animation.
MAIN = """
main:
    mov   r5, #0x05000000        @ palette base
    mov   r1, #31                @ red 0x001F
    strh  r1, [r5, #2]           @ pal[1] = red   (BG2 stripe idx 1)
    mov   r1, #31
    mov   r1, r1, lsl #5         @ green 0x03E0
    strh  r1, [r5, #4]           @ pal[2] = green (BG3 stripe idx 2)
    mov   r1, #0
    strh  r1, [r5]               @ pal[0] = black backdrop
    mov   r4, #0x06000000        @ VRAM base
    add   r4, r4, #0x4000        @ BG2 charbase 1
    mov   r2, #0x100             @ stripe halfword [0,1,0,1,..] LE
    mov   r3, #32                @ 32 halfwords = 64 B (8bpp tile)
t2_l:
    strh  r2, [r4], #2
    subs  r3, #1
    bne   t2_l
    mov   r4, #0x06000000
    add   r4, r4, #0x8000        @ BG3 charbase 2
    mov   r2, #0x200             @ stripe halfword [0,2,0,2,..] LE
    mov   r3, #32
t3_l:
    strh  r2, [r4], #2
    subs  r3, #1
    bne   t3_l
    mov   r4, #0x06000000        @ BG2 map @ screenbase 0
    mov   r1, #0
    mov   r3, #128               @ 256 B = 128 halfwords, all tile 0
m2_l:
    strh  r1, [r4], #2
    subs  r3, #1
    bne   m2_l
    mov   r4, #0x06000000
    add   r4, r4, #0x800         @ BG3 map @ screenbase 1
    mov   r1, #0
    mov   r3, #128
m3_l:
    strh  r1, [r4], #2
    subs  r3, #1
    bne   m3_l
    mov   r0, #0x04000000        @ IO base
    mov   r1, #2                 @ mode 2
    orr   r1, r1, #0xC00         @ BG2 (bit 10) + BG3 (bit 11) enable
    strh  r1, [r0]               @ DISPCNT
    mov   r1, #4                 @ BGCNT2: prio 0, charbase 1, screenbase 0,
    orr   r1, r1, #0x2000        @   size 0 (128x128), wraparound on
    strh  r1, [r0, #0x0C]
    mov   r1, #9                 @ BGCNT3: prio 1, charbase 2, screenbase 1,
    orr   r1, r1, #0x100         @   size 0, no wrap
    strh  r1, [r0, #0x0E]
    mov   r1, #181               @ cos45 ~ 181/256 (Q8.8)
    strh  r1, [r0, #0x20]        @ BG2 PA = dx
    rsb   r1, r1, #0             @ -181
    strh  r1, [r0, #0x22]        @ BG2 PB = dmx
    mov   r1, #181
    strh  r1, [r0, #0x24]        @ BG2 PC = dy
    strh  r1, [r0, #0x26]        @ BG2 PD = dmy
    mov   r1, #0
    str   r1, [r0, #0x28]        @ BG2 reference X = 0 (32-bit)
    str   r1, [r0, #0x2C]        @ BG2 reference Y = 0
    mov   r1, #128               @ 0.5 px/px (Q8.8) -> 2x magnification
    strh  r1, [r0, #0x30]        @ BG3 PA
    strh  r1, [r0, #0x36]        @ BG3 PD
    mov   r1, #0
    strh  r1, [r0, #0x32]        @ BG3 PB
    strh  r1, [r0, #0x34]        @ BG3 PC
    str   r1, [r0, #0x38]        @ BG3 reference X
    str   r1, [r0, #0x3C]        @ BG3 reference Y
    @ ---- animation: BG2X += 1 source px per VBlank ----
anim_on:
    ldrh  r1, [r0, #4]           @ DISPSTAT
    tst   r1, #1
    beq   anim_on                @ wait for VBlank entry
anim_off:
    ldrh  r1, [r0, #4]
    tst   r1, #1
    bne   anim_off               @ wait for VBlank exit
    ldr   r1, [r0, #0x28]        @ BG2X (32-bit)
    add   r1, r1, #256           @ +1 source pixel (Q8.8)
    str   r1, [r0, #0x28]
    b     anim_on
"""

def valid_imm(imm):
    """ARM data-processing immediate: 8-bit value rotated by an EVEN amount.
    (gen_winfx_test.py's version had an operator-precedence bug; fixed here.)"""
    imm &= 0xFFFFFFFF
    for s in range(0, 32, 2):
        for v in range(256):
            if (((v >> s) | (v << (32 - s))) & 0xFFFFFFFF) == imm:
                return True
    return False

def extract_immediates(asm):
    out = []
    for line in asm.splitlines():
        line = line.strip()
        if not line or line.endswith(':'):
            continue
        code = line.split('@')[0]
        m = re.match(r'^(mov|add|subs|cmp|tst|orr|mvn)\s+r\d+\s*,\s*(r\d+\s*,\s*)?(lsl\s*#?\d+\s*,?\s*)?(.+)$', code)
        if not m:
            continue
        rest = m.group(4)
        if re.search(r'\[', rest):
            continue
        for imm in re.findall(r'#(0x[0-9a-fA-F]+|\d+)', rest):
            out.append((m.group(1), line, int(imm, 0)))
    return out

def main():
    # 1. validate every data-processing immediate at the source level
    bad = []
    for op, line, imm in extract_immediates(BOOT + MAIN):
        if not valid_imm(imm):
            bad.append((op, line.strip(), hex(imm)))
    if bad:
        print("gen_affine: INVALID immediates:", bad, file=sys.stderr)
        sys.exit(1)

    # 2. assemble boot @0x000 and main @0x100 in one .org session
    ks = keystone.Ks(keystone.KS_ARCH_ARM, keystone.KS_MODE_ARM)
    ASM = ".org 0x08000000\n" + BOOT + ".org 0x08000100\n" + MAIN
    e_img, n_img = ks.asm(ASM, addr=0x08000000)
    if e_img is None:
        print("gen_affine: assembly FAILED", file=sys.stderr)
        sys.exit(1)
    img = bytearray(e_img)

    # boot code must fit under the header (0xA0); main sits at 0x100.
    boot_end = None
    for i in range(0, min(len(img), 0xA0), 4):
        w = int.from_bytes(img[i:i + 4], 'little')
        if (w >> 24) == 0xEA:                      # unconditional B -> end of boot
            boot_end = i + 4
            break
    if boot_end is None or boot_end > 0xA0:
        print(f"gen_affine: boot code does not fit under header (boot_end={boot_end})", file=sys.stderr)
        sys.exit(1)
    for i in range(boot_end, 0xA0, 4):
        if any(img[i:i + 4]):
            print("gen_affine: unexpected non-zero gap before header", file=sys.stderr)
            sys.exit(1)

    # 3. build the ROM image
    rom = bytearray(ROM_SIZE)
    rom[0:len(img)] = img
    rom[0xA0:0xAC] = b"GBAAFFNE" + b"\x00" * 4     # 8+4 = 12 B title
    rom[0xAC:0xB0] = b"AGBA"                       # game code
    rom[0xB0:0xB2] = b"\x00\x00"                    # maker code
    rom[0xB2] = 0x96                                # fixed value
    rom[0xB3] = 0x00
    rom[0xB4] = 0x00
    rom[0xBC] = 0x00
    s = sum(rom[0xA0:0xBD])
    rom[0xBD] = ((~s + 1) & 0xFF)

    with open(OUT, "wb") as f:
        f.write(rom)

    chk_ok = (rom[0xBD] == ((~sum(rom[0xA0:0xBD]) + 1) & 0xFF))
    print(f"gen_affine: wrote {OUT}")
    print(f"  boot {boot_end} B, main @0x100 ({len(img) - 0x100} B), {n_img} instrs total")
    print(f"  title={rom[0xA0:0xAC].split(bytes(1))[0].decode()!r} fixed=0x{rom[0xB2]:02X} checksum_ok={chk_ok}")
    print("  expect: Mode 2; BG2 rotated red stripes slide per VBlank (BG2X += 256);")
    print("          BG3 2x green stripes static; backdrop black")

if __name__ == "__main__":
    main()
