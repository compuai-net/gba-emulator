#!/usr/bin/env python3
"""Generate tests/roms/timerscroll.gba -- Step-08 timer-driven scroll homebrew.

Acceptance artefact (plan Step 08): "Timer-driven scroll homebrew: stable
speed over 300 frames (no drift vs. trace)."

Design: the SAME Mode-0 marquee text-BG as gen_scroll_test.py (COMPUAI glyphs,
BGCNT 0x280, map at VRAM 0x1000, tiles charbase 0), but scrolling is driven by
TIMER0 IRQs instead of VBlank polling:

  * TM0 prescaler F/64 (TM0H bits 0-1 = code 1), reload 0xEEDB.
    Ticks per overflow = 0x10000 - 0xEEDB = 4389; period = 4389 * 64 =
    280896 cycles = EXACTLY one video frame in this emulator (the run loop
    reports 2808960 cycles per 10 frames). The IRQ cadence is therefore
    frame-locked: one Timer0 IRQ per frame, +4 px BG0HOFS each -> perfectly
    stable scroll speed, no drift (golden trace proves the cadence).
  * IE bit 3 (Timer0) + IME (0x04000208) = 1; the IRQ handler at vector 0x18
    bumps an EWRAM offset (0x02000100, & 0xFF), writes BG0HOFS, and clears
    IF bit 3 (write-1-to-clear).
  * Main spins forever (`b spin`); the timer IRQs preempt it.

ROM layout (2048 B; cart size = file length):
  0x000  boot: b main2 @0x00, b irq @0x18 (IRQ vector)
  0x0A0  cartridge header (title GBATIMER, code AGBT, fixed 0x96, checksum)
  0x0C0  blob: palette 16 B + marquee 32 B + tiles 512 B (ends 0x2EF)
  0x2F0  main2 (map fill + timer/IE/IME init + spin) + irq handler

Encodings derived with keystone (ARM mode), single .org session; every
data-processing immediate validated against the ARM "8-bit rotated-even" rule
before assembly (the Mode-3 0xFFFF lesson), MOV-imm words re-decoded after
assembly as a backstop -- same harness as gen_scroll_test.py.
"""
import sys, re
sys.path.insert(0, '/workspace/.local/lib/python3.12/site-packages')
import keystone

ROM_SIZE = 0x800
OUT = "/workspace/gba-emulator/tests/roms/timerscroll.gba"
MAIN2_ADDR = 0x080002F0

# ---------------------------------------------------------------- glyph data
GLYPHS = {
    'C': [".###.", "#...#", "#....", "#....", "#....", "#...#", ".###."],
    'O': [".###.", "#...#", "#...#", "#...#", "#...#", "#...#", ".###."],
    'M': ["#...#", "##.##", "#.#.#", "#.#.#", "#.#.#", "#.#.#", "#.#.#"],
    'P': ["####.", "#...#", "#...#", "####.", "#....", "#....", "#...."],
    'U': ["#...#", "#...#", "#...#", "#...#", "#...#", "#...#", ".###."],
    'A': [".###.", "#...#", "#...#", "#####", "#...#", "#...#", "#...#"],
    'I': ["#####", "..#..", "..#..", "..#..", "..#..", "..#..", "#####"],
}
MSG = "COMPUAI "

def glyph_tile(ch):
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
    return bytes(blob)

# ------------------------------------------------------------------- ASM
BOOT = """
boot:
    b     main
"""

# The IRQ vector lives at 0x18; the main program (init + spin + irq handler)
# is assembled as a second .org block at 0x2F0 (after the blob).
VECTORS = """
.irqvec:
    b     irq
"""

MAIN2 = """
main:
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
    add   r1, r1, #0xF0        @ src: tiles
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
    @ ---- map fill (32x32 marquee rows) ----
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
    @ ---- scroll offset counter in EWRAM 0x02000100 ----
    mov   r0, #0x02000000
    add   r2, r0, #0x100       @ keystone 0.9.2: ldrh/strh imm offsets >=0x100
    mov   r1, #0               @ are rejected -> compute the address, then [r2]
    strh  r1, [r2]
    @ ---- TM0: F/64, reload 0xEEDB => 4389*64 = 280896 = 1 frame ----
    mov   r0, #0x04000000
    mov   r1, #0xEE00          @ 0xEEDB = 0xEE00 + 0xDB
    mov   r3, #0xDB
    add   r1, r1, r3
    add   r2, r0, #0x100       @ TM0L
    strh  r1, [r2]
    add   r2, r2, #2           @ TM0H
    mov   r1, #0xC1            @ start + IRQ-enable + prescaler F/64
    strh  r1, [r2]
    @ ---- IE = Timer0, IME = 1 ----
    add   r2, r0, #0x200       @ IE
    mov   r1, #8
    strh  r1, [r2]
    add   r2, r2, #8           @ IME
    mov   r1, #1
    strh  r1, [r2]
    @ ---- install IRQ handler ptr at IWRAM 0x03007FFC (gbadoc contract;
    @      the BIOS shim's 0x140 dispatcher tail-calls [0x03007FFC]) ----
    mov   r1, #0x03000000
    mov   r2, #0x7F00
    add   r1, r1, r2           @ 0x03007F00
    add   r1, r1, #0xFC        @ 0x03007FFC
    adr   r2, irq
    str   r2, [r1]             @ handler ptr slot
spin:
    b     spin
irq:
    mov   r0, #0x02000000
    add   r2, r0, #0x100
    ldrh  r1, [r2]             @ offset
    add   r1, r1, #4
    and   r1, r1, #0xFF        @ wrap 0..255
    strh  r1, [r2]
    mov   r0, #0x04000000
    strh  r1, [r0, #0x10]      @ BG0HOFS
    add   r2, r0, #0x200
    add   r2, r2, #2           @ IF
    mov   r3, #8
    strh  r3, [r2]             @ clear Timer0 IF (write-1)
    bx    lr                   @ shim contract: lr = 0x150 (return slot)
"""

def valid_imm(imm):
    """ARM data-processing immediate: 8-bit value rotated right by an EVEN amount."""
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
        m = re.match(r'^(mov|add|subs|cmp|tst|movt|mvn|and|orr|eor)\s+(r\d+|pc)\s*,\s*(r\d+\s*,\s*)?(lsl\s*#?\d+\s*,\s*)?(.+)$', code)
        if not m:
            continue
        op = m.group(1)
        rest = m.group(5)
        if re.search(r'\[', rest):
            continue
        for imm in re.findall(r'#(0x[0-9a-fA-F]+|\d+)', rest):
            out.append((op, line, int(imm, 0)))
    return out

def main():
    # 1. validate every data-processing immediate at the source level
    bad = []
    for op, line, imm in extract_immediates(BOOT + MAIN2):
        if not valid_imm(imm):
            bad.append((op, line.strip(), hex(imm)))
    if bad:
        print("gen_timer_scroll: INVALID immediates:", bad, file=sys.stderr)
        sys.exit(1)

    # 2. assemble (single .org session; boot vectors + main2/irq)
    ks = keystone.Ks(keystone.KS_ARCH_ARM, keystone.KS_MODE_ARM)
    ASM = (".org 0x08000000\n" + BOOT
           + ".org 0x08000018\n" + VECTORS
           + ".org 0x080002F0\n" + MAIN2)
    e_img, n_img = ks.asm(ASM, addr=0x08000000)
    if e_img is None:
        print("gen_timer_scroll: assembly FAILED", file=sys.stderr)
        sys.exit(1)
    img = bytearray(e_img)
    # boot region: `b main2` @0x00 and `b irq` @0x18 must land; everything
    # else under the header must be zero (.fill padding).
    w0 = int.from_bytes(img[0:4], 'little')
    w18 = int.from_bytes(img[0x18:0x1C], 'little')
    if (w0 >> 24) != 0xEA or (w18 >> 24) != 0xEA:
        print("gen_timer_scroll: boot vectors missing", file=sys.stderr)
        sys.exit(1)
    for i in list(range(0x04, 0x18, 4)) + list(range(0x1C, 0xA0, 4)):
        if any(img[i:i + 4]):
            print(f"gen_timer_scroll: non-zero gap at +{i:#x}", file=sys.stderr)
            sys.exit(1)

    # 3. backstop: re-decode every MOV-imm word
    known = {0x05000000, 0x06000000, 0x08000000, 0x04000000, 0x02000000,
             0, 1, 2, 4, 8, 32, 128, 0xC0, 0xD0, 0xF0, 0x100, 0x200,
             0x280, 0xEE00, 0xDB, 0xC1, 0xFF,
             0x03000000, 0x7F00, 0xFC}
    n_mov = 0
    for i in range(0, len(img), 4):
        w = int.from_bytes(img[i:i + 4], 'little')
        if ((w >> 21) & 0x7F) == 0x1D and (w & 0x0FF00000) == 0x03A00000:
            imm12 = w & 0xFFF
            rot = (imm12 >> 8) * 2
            imm8 = imm12 & 0xFF
            val = ((imm8 >> (rot % 32)) | (imm8 << (32 - rot % 32))) & 0xFFFFFFFF if rot % 32 else imm8
            if val not in known:
                print(f"gen_timer_scroll: MOV-imm decode mismatch at +{i:#x}: {val:#x}", file=sys.stderr)
                sys.exit(1)
            n_mov += 1

    # 4. build the ROM image
    rom = bytearray(ROM_SIZE)
    rom[0:len(img)] = img
    rom[0xA0:0xAC] = b"GBATIMER" + b"\x00" * 4    # 8+4 = 12 B exactly
    rom[0xAC:0xB0] = b"AGBT"
    rom[0xB0:0xB2] = b"\x00\x00"
    rom[0xB2] = 0x96
    s = sum(rom[0xA0:0xBD])
    rom[0xBD] = ((~s + 1) & 0xFF)
    blob = build_blob()
    assert len(blob) == 16 + 32 + 512, len(blob)
    rom[0xC0:0xC0 + len(blob)] = blob
    # main2 region must not overrun 0x400
    assert MAIN2_ADDR - 0x08000000 + len(img) - (MAIN2_ADDR - 0x08000000) <= ROM_SIZE

    with open(OUT, "wb") as f:
        f.write(rom)

    chk_ok = (rom[0xBD] == ((~sum(rom[0xA0:0xBD]) + 1) & 0xFF))
    print(f"gen_timer_scroll: wrote {OUT}")
    print(f"  img {len(img)} B (boot 0x00-0x9F, main2+irq 0x2F0-0x{len(img):X}), {n_img} instrs, {n_mov} mov-imms verified")
    print(f"  title={rom[0xA0:0xAC].split(bytes(1))[0].decode()!r} fixed=0x{rom[0xB2]:02X} checksum_ok={chk_ok}")

if __name__ == "__main__":
    main()
