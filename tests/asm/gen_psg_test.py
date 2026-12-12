#!/usr/bin/env python3
"""Generate tests/roms/psg.gba -- Step-10b PSG acceptance artefact.

Plan Step 10 acceptance: "Sound test ROMs produce expected waveforms
(golden WAV + md5)."  The ROM exercises all four PSG channels at once:

  * CH1: 50%-duty square, 128 Hz (freq index 1024), envelope off, vol 15.
  * CH2: 50%-duty square, 85.3 Hz (freq index 512), vol 15.
  * CH3: Wave-RAM bank filled with the F0 pattern (digits 15,0,15,0...) via
    MMIO while bank 1 is selected (GBATEK: MMIO addresses the OTHER bank),
    then bank 0 plays at rate index 0 (2097152/2048 = 1024 digits/s ->
    a 512 Hz square), volume 100%.
  * CH4: 15-bit noise LFSR (r=0.5, s=0 -> 524288 Hz), vol 15.

Master: SOUNDCNT_X=0x80, SOUNDCNT_L=0xFF77 (all four channels R+L, master
volume 7), SOUNDCNT_H=0x0002 (PSG volume 100%).  The main loop then spins;
the run loop's sampleTick() (~48 kHz) mixes the channels into the audio ring
and --wav dumps it as the golden.

ROM layout (0x800):
  0x000  b main
  0x0A0  cartridge header (title GBAPSG, code AGBP, fixed 0x96, checksum)
  0x0C0  main (sound-register init) + spin

Encodings derived with keystone (ARM mode); every data-processing immediate
is validated against the ARM "8-bit rotated-even" rule before assembly (the
Mode-3 0xFFFF lesson), and MOV-imm words are re-scanned after assembly.
"""
import sys
sys.path.insert(0, '/workspace/.local/lib/python3.12/site-packages')
import keystone

ROM_SIZE = 0x800
OUT = "/workspace/gba-emulator/tests/roms/psg.gba"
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
    a("    mov r8, #0x04000000        @ sound base")
    a("    mov r1, #0x80")
    a("    strh r1, [r8, #0x84]       @ SOUNDCNT_X: master ON")
    a("    mov r1, #0xFF00")
    a("    mov r2, #0x77")
    a("    orr r1, r1, r2             @ 0xFF77")
    a("    strh r1, [r8, #0x80]       @ SOUNDCNT_L: CH1-4 R+L, master vol 7")
    a("    mov r1, #0x02")
    a("    strh r1, [r8, #0x82]       @ SOUNDCNT_H: PSG volume 100%")
    # CH3: fill bank 0 through MMIO (NR30 bank select = 1 -> MMIO = bank 0).
    a("    mov r1, #0x40")
    a("    strh r1, [r8, #0x70]       @ NR30: bank 1 selected, not playing")
    a("    mov r9, #0xF0")
    a("    add r10, r8, #0x90")
    for i in range(16):
        a(f"    strb r9, [r10, #{i}]          @ wave RAM byte {i} (digits F,0,F,0,...)")
    a("    mov r1, #0x80")
    a("    strh r1, [r8, #0x70]       @ NR30: bank 0, PLAYING")
    a("    mov r1, #0x2000")
    a("    strh r1, [r8, #0x72]       @ NR31/32: volume 100%")
    a("    mov r1, #0")
    a("    strh r1, [r8, #0x74]       @ NR33/34: rate index 0 (1024 digits/s)")
    # CH1: sweep off, duty 50%, init vol 15, freq index 1024 -> 128 Hz.
    a("    mov r1, #0")
    a("    strh r1, [r8, #0x60]       @ NR10: sweep disabled")
    a("    mov r1, #0xF000")
    a("    mov r2, #0x80")
    a("    orr r1, r1, r2             @ 0xF080: duty 50%, init vol 15")
    a("    strh r1, [r8, #0x62]       @ NR11/12")
    a("    mov r1, #0x400")
    a("    strh r1, [r8, #0x64]       @ NR13/14: freq 1024 -> 128 Hz")
    # CH2: duty 50%, init vol 15, freq index 512 -> 85.3 Hz.
    a("    mov r1, #0xF000")
    a("    mov r2, #0x80")
    a("    orr r1, r1, r2             @ 0xF080")
    a("    strh r1, [r8, #0x68]       @ NR21/22")
    a("    mov r1, #0x200")
    a("    strh r1, [r8, #0x6C]       @ NR23/24: freq 512 -> 85.3 Hz")
    # CH4: init vol 15, 15-bit LFSR, r=0.5, s=0 -> 524288 Hz noise.
    a("    mov r1, #0xF000")
    a("    strh r1, [r8, #0x78]       @ NR41/42: init vol 15")
    a("    mov r1, #0")
    a("    strh r1, [r8, #0x7C]       @ NR43/44: 15-bit, r=0.5, s=0")
    a("spin:")
    a("    b spin")
    return "\n".join(lines) + "\n"

def main():
    asm = build_asm()
    # Pre-validate every MOV immediate against the ARM rotate rule.
    import re
    n_mov = 0
    for m in re.finditer(r"\bmov\s+\w+,\s*#(0x[0-9A-Fa-f]+|\d+)", asm):
        imm = int(m.group(1), 0)
        assert imm_encodable(imm), f"MOV immediate {hex(imm)} not ARM-encodable"
        n_mov += 1

    ks = keystone.Ks(keystone.KS_ARCH_ARM, keystone.KS_MODE_ARM)
    enc, count = ks.asm(asm, addr=0x08000000)
    assert enc is not None and count > 0, "keystone assembly failed"

    rom = bytearray(ROM_SIZE)
    assert len(enc) <= MAIN_OFF + 0x400, "code overruns ROM"
    rom[0:len(enc)] = enc
    # boot vector: b main (main at 0x080000C0)
    rom[0x00:0x04] = enc[0:4]
    # cartridge header
    title = b"GBAPSG" + b"\x00" * 6          # EXACTLY 12 bytes (header field)
    assert len(title) == 12
    rom[0xA0:0xAC] = title
    rom[0xAC:0xAE] = b"AG"          # game code part 1
    rom[0xAE:0xB0] = b"BP"          # game code part 2 / maker
    rom[0xB2] = 0x96                # fixed bytes (GBATEK cartridge header)
    s = sum(rom[0xA0:0xBD])
    rom[0xBD] = ((~s + 1) & 0xFF)   # checksum complement

    assert len(rom) == ROM_SIZE, f"ROM shrank to {len(rom)} (slice-size bug)"
    with open(OUT, "wb") as f:
        f.write(rom)

    chk_ok = (rom[0xBD] == ((~sum(rom[0xA0:0xBD]) + 1) & 0xFF))
    print(f"gen_psg: wrote {OUT}")
    print(f"  {count} instructions ({len(enc)} bytes), {n_mov} mov-imms verified")
    print(f"  title={title.split(bytes(1))[0].decode()!r} fixed=0x{rom[0xB2]:02X} checksum_ok={chk_ok}")

if __name__ == "__main__":
    main()
