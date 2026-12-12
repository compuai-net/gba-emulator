#!/usr/bin/env python3
"""Generate tests/roms/mode4.gba -- a homebrew Mode-4 (8bpp bitmap) test ROM.

Regression anchor for the SpongeBob compatibility fix: the PPU rendered Mode 4
with a line stride of 160 bytes (Mode 5's width) instead of GBATEK's 240
(240x160, 8 bpp indexed, 256 colours; Frame 0 @ VRAM 0x0000, Frame 1 @ 0xA000,
selected by DISPCNT bit 4).  That bug is invisible to the pre-existing golden
set (no Mode-4 ROM), so this ROM pins it: it fills Frame 0 with a red field,
a green vertical stripe (x=60..99) and a blue vertical stripe (x=200..219),
then switches DISPCNT to Mode 4.  Each row write advances r0 by exactly 60
words = 240 bytes, so a wrong PPU stride shears the stripes into diagonals
and the golden PNG fails.

ROM layout (1024 B):
  0x000-0x09F  code (40 ARM instructions = 160 B exactly)
  0x0A0-0x0BF  cartridge header (title GBAMODE4, fixed 0x96, checksum)
  0x0C0-0x0CB  palette blob (6 x RGB555 LE: black/red/green/blue + 2 blank)

Encodings derived with keystone 0.9.2 (ARM mode).  0x01010101-style words are
NOT single mov-immediates, so each colour word is built with mov + two orrs
(the Mode-3 0xFFFF lesson).  Every other immediate is a valid 8-bit ARM imm.
"""
import sys
sys.path.insert(0, '/workspace/.local/lib/python3.12/site-packages')
import keystone

ASM = """
main:
    mov   r0, #0x05000000      @ palette dst
    mov   r1, #0x08000000
    add   r1, r1, #0xC0        @ src: palette blob
    mov   r2, #6
pal_l:
    ldrh  r3, [r1], #2
    strh  r3, [r0], #2
    subs  r2, #1
    bne   pal_l
    mov   r7, #1               @ red word 0x01010101 (palette idx 1 = 0x001F)
    orr   r7, r7, r7, lsl #8
    orr   r7, r7, r7, lsl #16
    mov   r8, #2               @ green word 0x02020202 (idx 2 = 0x07E0)
    orr   r8, r8, r8, lsl #8
    orr   r8, r8, r8, lsl #16
    mov   r9, #3               @ blue word 0x03030303 (idx 3 = 0xF800)
    orr   r9, r9, r9, lsl #8
    orr   r9, r9, r9, lsl #16
    mov   r0, #0x06000000      @ VRAM Frame 0
    mov   r10, #1
row_l:
    add   r6, r0, #60          @ green stripe dst: x=60..99
    add   r11, r0, #200        @ blue stripe dst:  x=200..219
    mov   r5, #60              @ whole row red (60 words = 240 B)
fr_l:
    str   r7, [r0], #4
    subs  r5, #1
    bne   fr_l
    mov   r5, #10
fg_l:
    str   r8, [r6], #4
    subs  r5, #1
    bne   fg_l
    mov   r5, #5
fb_l:
    str   r9, [r11], #4
    subs  r5, #1
    bne   fb_l
    add   r10, r10, #1
    cmp   r10, #160
    blt   row_l
    mov   r0, #0x04000000      @ DISPCNT
    mov   r1, #4               @ Mode 4 (240x160, 8bpp)
    strh  r1, [r0]
halt_loop:
    b     halt_loop
"""

ROM_SIZE = 1024
OUT = "/workspace/gba-emulator/tests/roms/mode4.gba"

def main():
    ks = keystone.Ks(keystone.KS_ARCH_ARM, keystone.KS_MODE_ARM)
    enc, cnt = ks.asm(ASM, addr=0x08000000)
    if enc is None:
        print("gen_mode4: assembly FAILED", file=sys.stderr)
        sys.exit(1)
    code = bytes(enc)
    if len(code) > 0xA0:
        print(f"gen_mode4: code {len(code)} bytes overlaps header (0xA0)", file=sys.stderr)
        sys.exit(1)

    rom = bytearray(ROM_SIZE)
    rom[0:len(code)] = code

    # --- cartridge header (GBATEK layout).  Title field is EXACTLY 12 bytes
    # (8 name + 4 NUL) with a hard length assert -- an 11-byte RHS here once
    # silently shrank a bytearray and shifted all code by -1 byte.
    title = b"GBAMODE4" + b"\x00" * 4
    assert len(title) == 12, f"title field {len(title)} != 12"
    rom[0xA0:0xAC] = title
    rom[0xAC:0xB0] = b"AGB4"                             # game code
    rom[0xB0:0xB2] = b"\x00\x00"                         # maker code
    rom[0xB2] = 0x96                                     # fixed value (required)
    rom[0xB3] = 0x00                                     # main unit
    rom[0xB4] = 0x00                                     # device type
    rom[0xBC] = 0x00                                     # software version
    s = sum(rom[0xA0:0xBD])                              # 0xA0..0xBC inclusive
    rom[0xBD] = ((~s + 1) & 0xFF)                        # header checksum

    # --- palette blob @ 0xC0: black, red, green, blue + 2 blanks (6 x 2 B)
    pal = [0x0000, 0x001F, 0x07E0, 0xF800, 0x0000, 0x0000]  # RGB555: red=bits0-4, green=5-9, blue=10-14
    blob = b"".join(p.to_bytes(2, "little") for p in pal)
    assert len(blob) == 12
    rom[0xC0:0xCC] = blob

    # Hard length guards (bytearray slice-assign resizing lesson).
    assert len(rom) == ROM_SIZE, f"ROM {len(rom)} != {ROM_SIZE}"

    with open(OUT, "wb") as f:
        f.write(rom)

    chk_ok = (rom[0xBD] == ((~sum(rom[0xA0:0xBD]) + 1) & 0xFF))
    print(f"gen_mode4: wrote {OUT}")
    print(f"  {cnt} instructions, {len(code)} bytes of code; ROM {len(rom)} bytes")
    print(f"  title={title.split(bytes(1))[0].decode()!r} "
          f"fixed=0x{rom[0xB2]:02X} checksum_ok={chk_ok}")

if __name__ == "__main__":
    main()
