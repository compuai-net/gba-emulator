#!/usr/bin/env python3
"""Generate tests/roms/keys.gba -- Step-14 key-input acceptance artefact.

Plan Step 14: the keyboard map must drive the emulated KEYINPUT (GBATEK
0x04000130, halfword R, active-low).  The ROM polls KEYINPUT every loop
iteration (throttled by a small delay loop so the golden trace stays small)
and paints the BACKDROP -- palette[0], which is the whole screen while all
BG/OBJ layers are disabled (DISPCNT stays 0, no forced blank):

    A     -> red   (0x001F)
    B     -> green (0x03E0)
    UP    -> blue  (0x7C00)
    START -> white (0x7FFF)
    none  -> black (0x0000)

tests/api_test.cpp drives this through the PUBLIC gba.h API (gba_set_key ->
gba_get_framebuffer), proving the whole input path end-to-end; the GUI smoke
run (gba_gui --press A --screenshot ...) proves it at window level.

No literal pool needed: every colour is built from ARM-encodable immediates
(red = 0x1F, green = 0x1F<<5, blue = 0x1F<<10, white = red|green|blue) and
both MMIO bases (0x04000000 IO, 0x05000000 palette) from mov+lsl.  Every
data-processing immediate is validated against the ARM "8-bit rotated-even"
rule before assembly (the keystone lesson), and encodings come from keystone.
"""
import sys
sys.path.insert(0, '/workspace/.local/lib/python3.12/site-packages')
import keystone

ROM_SIZE = 0x800
OUT = "/workspace/gba-emulator/tests/roms/keys.gba"
MAIN_OFF = 0xC0

def imm_encodable(imm):
    """ARM data-processing immediate: 8-bit value rotated RIGHT by an even
    amount.  imm is encodable iff rol32(imm, r) <= 0xFF for some even r."""
    for r in range(0, 32, 2):
        v = imm if r == 0 else ((imm << r) | (imm >> (32 - r))) & 0xFFFFFFFF
        if v <= 0xFF:
            return True
    return False

def build_asm():
    lines = []
    a = lines.append
    a(".org 0x08000000")
    a("    b main")
    a(".org 0x080000C0")
    a("main:")
    a("    mov r5, #1")
    a("    lsl r5, r5, #26           @ r5 = 0x04000000 (IO base)")
    a("    mov r2, #0x13")
    a("    lsl r2, r2, #4            @ r2 = 0x130")
    a("    orr r6, r5, r2            @ r6 = 0x04000130 KEYINPUT")
    a("    mov r7, #0                @ zero register")
    a("    mov r8, #0x1F")
    a("    lsl r8, r8, #10           @ red = 0x7C00 (GBATEK BGR555: R=bits10-14)")
    a("    mov r9, #0x1F")
    a("    lsl r9, r9, #5            @ green = 0x03E0")
    a("    mov r10, #0x1F            @ blue = 0x001F (B=bits0-4)")
    a("    orr r11, r8, r9")
    a("    orr r11, r11, r10         @ white = 0x7FFF")
    a("    mov r3, #1")
    a("    lsl r3, r3, #24           @ r3 = 0x01000000")
    a("    add r4, r5, r3            @ r4 = 0x05000000 palette (backdrop)")
    a("loop:")
    a("    ldrh r0, [r6]             @ KEYINPUT (0 = pressed)")
    a("    mvn r0, r0                @ raw pressed bits")
    a("    mov r1, r7                @ default: black")
    a("    tst r0, #0x001")
    a("    movne r1, r8              @ A -> red")
    a("    tst r0, #0x002")
    a("    movne r1, r9              @ B -> green")
    a("    tst r0, #0x040")
    a("    movne r1, r10             @ UP -> blue")
    a("    tst r0, #0x008")
    a("    movne r1, r11             @ START -> white")
    a("    strh r1, [r4]             @ palette[0] = backdrop colour")
    a("    mov r2, #1024             @ poll-rate throttle (~3K cycles) so the")
    a("                              @ golden trace stays small")
    a("delay:")
    a("    subs r2, r2, #1")
    a("    bne delay")
    a("    b loop")
    return "\n".join(lines) + "\n"

def main():
    asm = build_asm()
    # Pre-validate every MOV/LSL/ADD/TST/SUBS immediate against the ARM rule.
    import re
    n_imm = 0
    for m in re.finditer(r"\b(?:mov|add|subs|tst)\s+\w+,?\s*#(0x[0-9A-Fa-f]+|\d+)", asm):
        imm = int(m.group(1), 0)
        assert imm_encodable(imm), f"immediate {hex(imm)} not ARM-encodable"
        n_imm += 1

    ks = keystone.Ks(keystone.KS_ARCH_ARM, keystone.KS_MODE_ARM)
    enc, count = ks.asm(asm, addr=0x08000000)
    assert enc is not None and count > 0, "keystone assembly failed"

    rom = bytearray(ROM_SIZE)
    assert len(enc) <= MAIN_OFF + 0x400, "code overruns ROM"
    rom[0:len(enc)] = enc
    # boot vector: b main (main at 0x080000C0)
    rom[0x00:0x04] = enc[0:4]
    # cartridge header
    title = b"GBAKEYS" + b"\x00" * 5    # EXACTLY 12 bytes (header field)
    assert len(title) == 12
    rom[0xA0:0xAC] = title
    rom[0xAC:0xAE] = b"AK"        # game code (2 bytes, EXACT slice length)
    rom[0xAE:0xB0] = b"KY"        # maker code (2 bytes, EXACT slice length)
    rom[0xB2] = 0x96               # fixed bytes (GBATEK cartridge header)
    s = sum(rom[0xA0:0xBD])
    rom[0xBD] = ((~s + 1) & 0xFF)  # checksum complement

    assert len(rom) == ROM_SIZE, f"ROM shrank to {len(rom)} (slice-size bug)"
    with open(OUT, "wb") as f:
        f.write(rom)

    chk_ok = (rom[0xBD] == ((~sum(rom[0xA0:0xBD]) + 1) & 0xFF))
    print(f"gen_keys: wrote {OUT}")
    print(f"  {count} instructions ({len(enc)} bytes), {n_imm} immediates verified")
    print(f"  title={title.split(bytes(1))[0].decode()!r} fixed=0x{rom[0xB2]:02X} checksum_ok={chk_ok}")

if __name__ == "__main__":
    main()
