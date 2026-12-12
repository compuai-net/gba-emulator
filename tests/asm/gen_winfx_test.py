#!/usr/bin/env python3
"""Generate tests/roms/winfx.gba -- Step-07 window + color-special-effect ROM.

Acceptance artefact: "Window-effect test ROM: WIN draws with correct
fade/brightness."

Scene (Mode 0, text BG0):
  * BG0 = a solid fill (every map cell -> tile 0, tile 0 = all pixels idx 1,
    palette[1] = RED).  Backdrop palette[0] = BLUE.
  * WIN0 covers the central rectangle x[64,176) y[40,120).
  * WININ  (inside WIN0): BG0 allowed + color-effect allowed.
    WINOUT (outside):     BG0 masked off + effect off -> backdrop (BLUE).
  * BLDCNT: mode 2 (brightness increase), 1st target = BG0.  BLDY EVY=16.

Expected framebuffer:
  * inside WIN0  -> BG0 RED brightened by EVY=16 -> WHITE (0x7FFF).
  * outside WIN0 -> BG0 masked -> backdrop BLUE (0x7C00).

Encodings derived with keystone 0.9.2 (ARM mode).  Every data-processing
immediate is validated against the ARM "8-bit rotated-even" rule BEFORE
assembly (the Mode-3 0xFFFF lesson), mirroring gen_scroll_test.py.
"""
import sys, re
sys.path.insert(0, '/workspace/.local/lib/python3.12/site-packages')
import keystone

ROM_SIZE = 0x400
OUT = "/workspace/gba-emulator/tests/roms/winfx.gba"

# ------------------------------------------------------------------- ASM
# boot (offset 0x000): palette + solid tile, then branch to main.
BOOT = """
boot:
    mov   r0, #0x05000000        @ palette base
    mov   r1, #0x7C00            @ blue  (B=31)
    strh  r1, [r0]               @ palette[0] = backdrop blue
    mov   r1, #0x001F            @ red   (R=31)
    strh  r1, [r0, #2]           @ palette[1] = BG0 fill red
    mov   r0, #0x06000000        @ VRAM base
    mov   r6, #0x4000
    add   r0, r0, r6             @ r0 = 0x06004000 (charbase 1, tile 0)
    mov   r2, #0x11
    mov   r2, r2, lsl #8
    orr   r2, r2, #0x11          @ r2 = 0x1111 (every pixel idx 1)
    mov   r3, #16                @ 16 halfwords = 32 B = one 4bpp tile
t_l:
    strh  r2, [r0], #2
    subs  r3, #1
    bne   t_l
    b     main
"""

# main (offset 0x100): tilemap fill + window/effect IO + halt.
MAIN = """
main:
    mov   r0, #0x06000000        @ tilemap (screenbase 0)
    mov   r1, #0                 @ every cell -> tile 0
    mov   r3, #1024              @ 32x32 cells
m_l:
    strh  r1, [r0], #2
    subs  r3, #1
    bne   m_l
    mov   r5, #0x04000000        @ IO base
    mov   r1, #0x04              @ BGCNT0: prio0 charbase1 4bpp screenbase0 256x256
    strh  r1, [r5, #8]
    mov   r1, #0x4000            @ WIN0H: X1=64  (left, bits 8-15)
    add   r1, r1, #0xB0          @         X2=176 (rightmost+1, bits 0-7)
    strh  r1, [r5, #0x40]
    mov   r1, #0x2800            @ WIN0V: Y1=40  (top)
    add   r1, r1, #0x78          @         Y2=120 (bottommost+1)
    strh  r1, [r5, #0x44]
    mov   r1, #0x20              @ WININ: color-effect on (bit 5)
    orr   r1, r1, #0x01          @         BG0 on (bit 0)
    strh  r1, [r5, #0x48]
    mov   r1, #0                 @ WINOUT: outside -> no BG, no effect
    strh  r1, [r5, #0x4A]
    mov   r1, #0x80              @ BLDCNT: mode 2 brightness-increase (bits 6-7)
    orr   r1, r1, #0x01          @          BG0 1st target (bit 0)
    strh  r1, [r5, #0x50]
    mov   r1, #0x10              @ BLDY: EVY=16 (full)
    strh  r1, [r5, #0x54]
    mov   r1, #0x2000            @ DISPCNT: WIN0 enable (bit 13)
    orr   r1, r1, #0x100         @          BG0 enable (bit 8), mode 0
    strh  r1, [r5]
halt:
    b     halt
"""

def valid_imm(imm):
    """ARM data-processing immediate: 8-bit value rotated by an EVEN amount."""
    for s in range(0, 32, 2):
        for v in range(256):
            if ((v >> s) | (v << (32 - s))) & 0xFFFFFFFF == imm:
                return True
    return False

def extract_immediates(asm):
    out = []
    for line in asm.splitlines():
        line = line.strip()
        if not line or line.endswith(':'):
            continue
        code = line.split('@')[0]
        m = re.match(r'^(mov|add|subs|cmp|tst|orr|mvn)\s+r\d+\s*,\s*(r\d+\s*,\s*)?(lsl\s*#?\d+\s*,\s*)?(.+)$', code)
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
        print("gen_winfx: INVALID immediates:", bad, file=sys.stderr)
        sys.exit(1)

    # 2. assemble boot @0x000 and main @0x100 in one .org session
    ks = keystone.Ks(keystone.KS_ARCH_ARM, keystone.KS_MODE_ARM)
    ASM = ".org 0x08000000\n" + BOOT + ".org 0x08000100\n" + MAIN
    e_img, n_img = ks.asm(ASM, addr=0x08000000)
    if e_img is None:
        print("gen_winfx: assembly FAILED", file=sys.stderr)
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
        print(f"gen_winfx: boot code does not fit under header (boot_end={boot_end})", file=sys.stderr)
        sys.exit(1)
    for i in range(boot_end, 0xA0, 4):
        if any(img[i:i + 4]):
            print("gen_winfx: unexpected non-zero gap before header", file=sys.stderr)
            sys.exit(1)

    # 3. build the ROM image
    rom = bytearray(ROM_SIZE)
    rom[0:len(img)] = img
    rom[0xA0:0xAC] = b"GBAWINFX" + b"\x00" * 4     # 8+4 = 12 B title
    rom[0xAC:0xB0] = b"AGBW"                        # game code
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
    print(f"gen_winfx: wrote {OUT}")
    print(f"  boot {boot_end} B, main @0x100 ({len(img) - 0x100} B), {n_img} instrs total")
    print(f"  title={rom[0xA0:0xAC].split(bytes(1))[0].decode()!r} fixed=0x{rom[0xB2]:02X} checksum_ok={chk_ok}")
    print("  expect: inside WIN0 x[64,176) y[40,120) -> WHITE 0x7FFF; outside -> backdrop BLUE 0x7C00")

if __name__ == "__main__":
    main()
