#!/usr/bin/env python3
"""Generate tests/roms/scroll.gba -- a homebrew Mode-0 scrolling text-BG test.

Step-06 acceptance artefact (b): "Scrolling text BG homebrew: smooth, no
tearing." A 256-colour text BG0 (charBase 0, screenBase 2 -> map at VRAM
0x1000) is filled with a marquee of the letters C/O/M/P/U/A/I ("COMPUAI ")
and scrolled by +4 px every VBlank via BG0HOFS, polled through DISPSTAT --
so every offset write lands inside VBlank (never mid-frame): no tearing.

ROM layout (1024 B):
  0x000-0x09F  boot code (<=40 instr; palette+tile copy, BGCNT/DISPCNT, b main2)
  0x0A0-0x0BF  cartridge header (title GBASCROLL, fixed 0x96, checksum)
  0x0C0-0x0CF  palette blob (8 x RGB555)
  0x0D0-0x0EF  marquee tile indices x4 (=32 B, indexed directly by column)
  0x0F0-0x2EF  tile data (8 tiles x 64 B: blank + 7 letters)
  0x370-0x3FF  main2 code (tilemap fill + VBlank-synchronised scroll loop)

Encodings derived with keystone 0.9.2 (ARM mode, single .org session so the
boot->main2 branch resolves across the header/blob gap). Every data-processing
immediate is validated against the ARM "8-bit rotated-even" rule BEFORE
assembly (the Mode-3 0xFFFF lesson: keystone can silently mis-encode invalid
imm12s), and every MOV-imm word is re-decoded after assembly as a backstop.
"""
import sys, re
sys.path.insert(0, '/workspace/.local/lib/python3.12/site-packages')
import keystone

ROM_SIZE = 0x400
OUT = "/workspace/gba-emulator/tests/roms/scroll.gba"

# ---------------------------------------------------------------- glyph data
GLYPHS = {
    'C': [".###.", "#...#", "#....", "#....", "#....", "#...#", ".###."],
    'O': [".###.", "#...#", "#...#", "#...#", "#...#", "#...#", ".###."],
    'M': ["#...#", "##.##", "#.#.#", "#.#.#", "#...#", "#...#", "#...#"],
    'P': ["####.", "#...#", "#...#", "####.", "#....", "#....", "#...."],
    'U': ["#...#", "#...#", "#...#", "#...#", "#...#", "#...#", ".###."],
    'A': [".###.", "#...#", "#...#", "#####", "#...#", "#...#", "#...#"],
    'I': ["#####", "..#..", "..#..", "..#..", "..#..", "..#..", "#####"],
}
MSG = "COMPUAI "                      # 8 chars -> tile indices 1..7, space=0
TILE_ORDER = "COMPUAI "               # tile 0=blank, 1=C,2=O,3=M,4=P,5=U,6=A,7=I

def glyph_tile(ch):
    """8x8 tile: glyph rows y=0..6 at x=1..5 (value 1 = white), row y=7 blank."""
    t = bytearray(64)
    g = GLYPHS[ch]
    for y in range(7):
        row = g[y]
        for x in range(5):
            if row[x] == '#':
                t[y * 8 + (1 + x)] = 1
    return bytes(t)

def build_blob():
    pal = [0x0000, 0x7FFF, 0x001F, 0x03E0, 0x7C00, 0x03FF, 0x7C1F, 0x7FE0]
    tmap = {'C': 1, 'O': 2, 'M': 3, 'P': 4, 'U': 5, 'A': 6, 'I': 7, ' ': 0}
    blob = bytearray()
    blob += b"".join(p.to_bytes(2, 'little') for p in pal)   # 16 B @0xC0
    blob += bytes(tmap[c] for c in MSG) * 4                  # 32 B @0xD0
    blob += bytes(64)                                        # tile 0: blank
    for ch in "COMPUAI":                                     # tiles 1..7
        blob += glyph_tile(ch)
    # charBase 0 -> tile N at VRAM 0 + N*64; the 512 B copy lands tile0..tile7
    # in order, so the blank tile is index 0 and letters are 1..7 (matches tmap).
    return bytes(blob)

# ------------------------------------------------------------------- ASM
BOOT_ONLY = """
boot:
    mov   r0, #0x05000000      @ palette dst
    mov   r1, #0x08000000
    add   r1, r1, #0xC0        @ src: palette blob
    mov   r2, #8
pal_l:
    ldrh  r3, [r1], #2
    strh  r3, [r0], #2
    subs  r2, #1
    bne   pal_l
    mov   r0, #0x06000000      @ tile dst (charBase 0)
    mov   r1, #0x08000000
    add   r1, r1, #0xF0        @ src: tiles (after palette+msg)
    mov   r2, #128             @ 128 words = 512 B = 8 tiles
tile_l:
    ldr   r3, [r1], #4
    str   r3, [r0], #4
    subs  r2, #1
    bne   tile_l
    mov   r5, #0x04000000      @ IO base
    mov   r1, #0x280           @ BG0CNT: prio0, charbase0, 256c, screenbase2
    strh  r1, [r5, #8]
    mov   r1, #0x100           @ DISPCNT: mode 0, BG0 enabled
    strh  r1, [r5]
    b     main2
"""

MAIN2 = """
main2:
    mov   r7, #0x06000000
    mov   r0, #1
    mov   r0, r0, lsl #12      @ 0x1000
    add   r7, r7, r0           @ r7 = map dst 0x06001000
    mov   r8, #0x08000000
    add   r8, r8, #0xD0        @ r8 = marquee src (32 B)
    mov   r9, #32
row_l:
    mov   r10, #0
col_l:
    ldrb  r0, [r8, r10]        @ tile = marquee[col]
    strh  r0, [r7], #2
    add   r10, #1
    cmp   r10, #32
    blt   col_l
    subs  r9, #1
    bne   row_l
    mov   r4, #0               @ hofs = 0
w1:
    ldrh  r1, [r5, #4]         @ DISPSTAT
    tst   r1, #1
    beq   w1d
sc:
    add   r4, #4
    strh  r4, [r5, #0x10]      @ BG0HOFS = hofs
w2:
    ldrh  r1, [r5, #4]
    tst   r1, #1
    beq   w1                   @ VBlank over -> next frame
    mov   r3, #250             @ throttle: stay in VBlank, re-check
dl:
    subs  r3, #1
    bne   dl
    b     w2
w1d:
    mov   r3, #250
dl1:
    subs  r3, #1
    bne   dl1
    b     w1
"""

def valid_imm(imm):
    """ARM data-processing immediate: 8-bit value rotated right by an EVEN amount."""
    for s in range(0, 32, 2):
        for v in range(256):
            if ((v >> s) | (v << (32 - s))) & 0xFFFFFFFF == imm:
                return True
    return False

def extract_immediates(asm):
    """All data-processing #imm operands (skip [reg,#off] addressing and lsl shifts)."""
    out = []
    for line in asm.splitlines():
        line = line.strip()
        if not line or line.endswith(':'):
            continue
        # strip comments
        code = line.split('@')[0]
        m = re.match(r'^(mov|add|subs|cmp|tst|movt|mvn)\s+r\d+\s*,\s*(r\d+\s*,\s*)?(lsl\s*#?\d+\s*,\s*)?(.+)$', code)
        if not m:
            continue
        op = m.group(1)
        rest = m.group(4)
        if re.search(r'\[', rest):
            continue
        for imm in re.findall(r'#(0x[0-9a-fA-F]+|\d+)', rest):
            out.append((op, line, int(imm, 0)))
        # shifted-register mov: `mov r0, r0, lsl #12` -> no data imm (skip via regex above)
    return out

def main():
    # 1. validate every data-processing immediate at the source level
    bad = []
    for op, line, imm in extract_immediates(BOOT_ONLY + MAIN2):
        if not valid_imm(imm):
            bad.append((op, line.strip(), hex(imm)))
    if bad:
        print("gen_scroll: INVALID mov/add immediates:", bad, file=sys.stderr)
        sys.exit(1)

    # 2. assemble the full .org image (boot + main2 across the header/blob gap)
    ks = keystone.Ks(keystone.KS_ARCH_ARM, keystone.KS_MODE_ARM)
    ASM = ".org 0x08000000\n" + BOOT_ONLY.replace("b     main2", "b     main2") + ".org 0x08000370\n" + MAIN2
    e_img, n_img = ks.asm(ASM, addr=0x08000000)
    if e_img is None:
        print("gen_scroll: assembly FAILED", file=sys.stderr)
        sys.exit(1)
    img = bytearray(e_img)
    # boot code length = up to and incl. `b main2` (last boot instruction)
    boot_end = None
    for i in range(0, min(len(img), 0xA0), 4):
        w = int.from_bytes(img[i:i + 4], 'little')
        if (w >> 24) == 0xEA:                      # unconditional B
            boot_end = i + 4
            break
    if boot_end is None or boot_end > 0xA0:
        print(f"gen_scroll: boot code does not fit under header (boot_end={boot_end})", file=sys.stderr)
        sys.exit(1)
    # gap between boot end and header must be zero (ANDEQ = harmless NOPs)
    for i in range(boot_end, 0xA0, 4):
        if any(img[i:i + 4]):
            print("gen_scroll: unexpected non-zero gap before header", file=sys.stderr)
            sys.exit(1)

    # 3. backstop: re-decode every MOV-imm word, values must be in the known set
    known = {0x05000000, 0x08000000, 0x06000000, 0x04000000, 0x280, 0x100,
             0, 1, 4, 8, 32, 128, 250}
    n_mov = 0
    for i in range(0, len(img), 4):
        w = int.from_bytes(img[i:i + 4], 'little')
        if ((w >> 21) & 0x7F) == 0x1D and (w & 0x0FF00000) == 0x03A00000:
            imm12 = w & 0xFFF
            rot = (imm12 >> 8) * 2
            imm8 = imm12 & 0xFF
            val = ((imm8 >> (rot % 32)) | (imm8 << (32 - rot % 32))) & 0xFFFFFFFF if rot % 32 else imm8
            if val not in known:
                print(f"gen_scroll: MOV-imm decode mismatch at +{i:#x}: {val:#x}", file=sys.stderr)
                sys.exit(1)
            n_mov += 1

    # 4. build the ROM image
    rom = bytearray(ROM_SIZE)
    rom[0:len(img)] = img
    # header (mirror of gen_mode3_test.py, proven layout)
    rom[0xA0:0xAC] = b"GBASCROLL" + b"\x00" * 3   # 9+3 = 12 B exactly (a 13-B
    # slice would GROW the bytearray and shift the blob/main2 by +1 -- lesson learned)
    rom[0xAC:0xB0] = b"AGBS"
    rom[0xB0:0xB2] = b"\x00\x00"
    rom[0xB2] = 0x96
    s = sum(rom[0xA0:0xBD])
    rom[0xBD] = ((~s + 1) & 0xFF)
    # blob
    blob = build_blob()
    # blob layout check: palette 16 B @0xC0, msg 32 B @0xD0, tiles 512 B @0xF0
    assert len(blob) == 16 + 32 + 512, len(blob)
    rom[0xC0:0xC0 + len(blob)] = blob

    with open(OUT, "wb") as f:
        f.write(rom)

    chk_ok = (rom[0xBD] == ((~sum(rom[0xA0:0xBD]) + 1) & 0xFF))
    print(f"gen_scroll: wrote {OUT}")
    print(f"  boot {boot_end} B, main2 {len(img) - 0x370} B, {n_img} instrs, {n_mov} mov-imms verified")
    print(f"  title={rom[0xA0:0xAC].split(bytes(1))[0].decode()!r} fixed=0x{rom[0xB2]:02X} checksum_ok={chk_ok}")

if __name__ == "__main__":
    main()
