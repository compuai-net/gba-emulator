#!/usr/bin/env python3
"""Generate tests/roms/mode3.gba -- a homebrew Mode-3 bitmap test ROM.

Fills the 240x160 Mode-3 framebuffer (0x06000000, 16bpp direct colour) with
four horizontal bands (red / green / blue / white) and switches DISPCNT to
Mode 3. This is the Step-06 acceptance artefact "Mode-3 homebrew golden PNG":
it proves the PPU bitmap path end-to-end (CPU -> VRAM -> DISPCNT -> fb) with
no BIOS, no text BGs, no OBJs.

Encodings derived with keystone 0.9.2 (ARM mode). NOTE: white (0xFFFF) is NOT
a valid single ARM mov-immediate (only 8 bits + rotate are encodable), so it is
built from three valid instructions; red/green/blue encode directly.

The CPU is handed control at 0x08000000 (BIOS-less hand-off); the first two
fetches land in the open-bus gap (read 0 -> benign ANDEQ/NOP) and the third
fetch executes offset 0, i.e. `main` below.
"""
import sys
sys.path.insert(0, '/workspace/.local/lib/python3.12/site-packages')
import keystone

ASM = """
main:
    mov   r0, #0x06000000      @ VRAM base (Mode-3 framebuffer)
    mov   r4, #0               @ y = row counter
row_loop:
    cmp   r4, #40
    blt   red_band
    cmp   r4, #80
    blt   green_band
    cmp   r4, #120
    blt   blue_band
    b     white_band
red_band:
    mov   r6, #0xF800          @ red
    b     fill_row
green_band:
    mov   r6, #0x07E0          @ green
    b     fill_row
blue_band:
    mov   r6, #0x001F          @ blue
    b     fill_row
white_band:
    mov   r6, #0xFF            @ 0xFFFF is not a valid mov-immediate; build it
    mov   r6, r6, lsl #8       @   0xFF00
    orr   r6, r6, #0xFF        @   0xFFFF
fill_row:
    orr   r7, r6, r6, lsl #16  @ duplicate colour into both pixel halves
    mov   r5, #120             @ 120 words = 240 pixels per row
fill_loop:
    str   r7, [r0], #4
    subs  r5, #1
    bne   fill_loop
    add   r4, #1
    cmp   r4, #160
    blt   row_loop
    mov   r0, #0x04000000      @ DISPCNT
    mov   r1, #3               @ Mode 3
    strh  r1, [r0]
halt_loop:
    b     halt_loop
"""

ROM_SIZE = 1024
OUT = "/workspace/gba-emulator/tests/roms/mode3.gba"

def main():
    ks = keystone.Ks(keystone.KS_ARCH_ARM, keystone.KS_MODE_ARM)
    enc, cnt = ks.asm(ASM, addr=0x08000000)
    if enc is None:
        print("gen_mode3: assembly FAILED", file=sys.stderr)
        sys.exit(1)
    code = bytes(enc)
    if len(code) > 0xA0:
        print(f"gen_mode3: code {len(code)} bytes overlaps header (0xA0)", file=sys.stderr)
        sys.exit(1)

    rom = bytearray(ROM_SIZE)
    rom[0:len(code)] = code

    # --- cartridge header (GBATEK layout, offsets within the ROM image) ---
    rom[0xA0:0xAC] = b"GBAMODE3" + b"\x00\x00\x00\x00"  # title (12 bytes)
    rom[0xAC:0xB0] = b"AGB3"                             # game code
    rom[0xB0:0xB2] = b"\x00\x00"                         # maker code
    rom[0xB2] = 0x96                                     # fixed value (required)
    rom[0xB3] = 0x00                                     # main unit
    rom[0xB4] = 0x00                                     # device type
    rom[0xBC] = 0x00                                     # software version
    s = sum(rom[0xA0:0xBD])                              # 0xA0..0xBC inclusive
    rom[0xBD] = ((~s + 1) & 0xFF)                        # header checksum

    with open(OUT, "wb") as f:
        f.write(rom)

    chk_ok = (rom[0xBD] == ((~sum(rom[0xA0:0xBD]) + 1) & 0xFF))
    print(f"gen_mode3: wrote {OUT}")
    print(f"  {cnt} instructions, {len(code)} bytes of code; ROM {len(rom)} bytes")
    print(f"  title={rom[0xA0:0xAC].split(bytes(1))[0].decode()!r} "
          f"fixed=0x{rom[0xB2]:02X} checksum_ok={chk_ok}")

if __name__ == "__main__":
    main()
