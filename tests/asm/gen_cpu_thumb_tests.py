#!/usr/bin/env python3
# Generates tests/asm/cpu_thumb_cases.inc -- a C++ data table of 16-bit Thumb
# CPU test cases (Step 05). The host `as` is x86-only and keystone defaults to
# Thumb-2 (wide), so every halfword is encoded MANUALLY from the verified
# ARMv4T Thumb encodings and round-trip checked with capstone 5.0.7 (disasm
# printed to stdout for eyeball verification). Nothing is verified against real
# ARM hardware -- flagged for Step 13 (see WORKSTATE.md).
# Run:  python3 tests/asm/gen_cpu_tests_thumb.py   (this file)
import sys, struct
sys.path.insert(0, "/workspace/.local/lib/python3.12/site-packages")
from capstone import *

BASE = 0x02000000          # EWRAM program base
DATA = 0x02006000          # EWRAM data area
SP0  = 0x02004000          # initial stack pointer for push/pop cases

md = Cs(CS_ARCH_ARM, CS_MODE_THUMB)
md.detail = False

def dis(halfword):
    for i in md.disasm(struct.pack("<H", halfword), 0):
        return f"{i.mnemonic} {i.op_str}".strip()
    return "<undecodable>"

# ---- encoding helpers (ARMv4T 16-bit Thumb) ----
def mov_imm(rd, imm):       return 0x2000 | (rd << 8) | imm
def cmp_imm(rn, imm):       return 0x2800 | (rn << 8) | imm
def add_imm(rd, imm):       return 0x3000 | (rd << 8) | imm
def sub_imm(rd, imm):       return 0x3800 | (rd << 8) | imm
def lsl_imm(imm5, rn, rd):  return (0 << 11) | (imm5 << 6) | (rn << 3) | rd
def lsr_imm(imm5, rn, rd):  return (1 << 11) | (imm5 << 6) | (rn << 3) | rd
def asr_imm(imm5, rn, rd):  return (2 << 11) | (imm5 << 6) | (rn << 3) | rd
def add_reg(rm, rdn):       return 0x1800 | (rm << 6) | (rdn << 3) | rdn  # adds rdn, rdn, rm
def sub_reg(rm, rdn):       return 0x1A00 | (rm << 6) | (rdn << 3) | rdn  # subs rdn, rdn, rm
# format 2 full 3-operand forms: Rd = Rs +- Rn / Rd = Rs +- imm3
def add3(rd, rs, rn):       return 0x1800 | (rn << 6) | (rs << 3) | rd
def sub3(rd, rs, rn):       return 0x1A00 | (rn << 6) | (rs << 3) | rd
def add3i(rd, rs, imm3):    return 0x1C00 | (imm3 << 6) | (rs << 3) | rd
def sub3i(rd, rs, imm3):    return 0x1E00 | (imm3 << 6) | (rs << 3) | rd
def strh_rm(rt, rn, rm):    return 0x5200 | (rm << 6) | (rn << 3) | rt
def add_pc_rel(rd, imm8):   return 0xA000 | (rd << 8) | imm8
def add_sp_rel(rd, imm8):   return 0xA800 | (rd << 8) | imm8
def hi_cmp(rd, rm):         return 0x4500 | ((rd & 8) << 4) | (rm << 3) | (rd & 7)
def hi_mov(rd, rm):         return 0x4600 | ((rd & 8) << 4) | (rm << 3) | (rd & 7)
def misc(op, rm, rdn):      return 0x4000 | (op << 6) | (rm << 3) | rdn
def add_reg_lo(rd, rm):     return 0x4400 | (rm << 3) | rd      # Rd += Rm (lo)
def mov_reg(rd, rm):        return 0x4600 | (rm << 3) | rd      # Rd = Rm (0-15)
def bx(rm):                 return 0x4700 | (rm << 3)
def ldr_lit(rt, imm8):      return 0x4800 | (rt << 8) | imm8
def str_rm(rt, rn, rm):     return 0x5000 | (rm << 6) | (rn << 3) | rt
def ldr_rm(rt, rn, rm):     return 0x5800 | (rm << 6) | (rn << 3) | rt
def strb_rm(rt, rn, rm):    return 0x5400 | (rm << 6) | (rn << 3) | rt
def ldrsb_rm(rt, rn, rm):   return 0x5600 | (rm << 6) | (rn << 3) | rt
def ldrh_rm(rt, rn, rm):    return 0x5A00 | (rm << 6) | (rn << 3) | rt
def ldrsh_rm(rt, rn, rm):   return 0x5E00 | (rm << 6) | (rn << 3) | rt
def ldrb_rm(rt, rn, rm):    return 0x5C00 | (rm << 6) | (rn << 3) | rt
def str_imm(rt, rn, imm5):  return 0x6000 | (imm5 << 6) | (rn << 3) | rt
def ldr_imm(rt, rn, imm5):  return 0x6800 | (imm5 << 6) | (rn << 3) | rt
def strb_imm(rt, rn, imm5): return 0x7000 | (imm5 << 6) | (rn << 3) | rt
def ldrb_imm(rt, rn, imm5): return 0x7800 | (imm5 << 6) | (rn << 3) | rt
def strh_imm(rt, rn, imm5): return 0x8000 | (imm5 << 6) | (rn << 3) | rt
def ldrh_imm(rt, rn, imm5): return 0x8800 | (imm5 << 6) | (rn << 3) | rt
def str_sp(rt, imm8):       return 0x9000 | (rt << 8) | imm8
def ldr_sp(rt, imm8):       return 0x9800 | (rt << 8) | imm8
def add_sp(imm7):           return 0xB000 | imm7
def sub_sp(imm7):           return 0xB080 | imm7
def push(M, Rlist):         return 0xB400 | (M << 8) | Rlist
def pop(P, Rlist):          return 0xBC00 | (P << 8) | Rlist
def stmia(rn, Rlist):       return 0xC000 | (rn << 8) | Rlist
def ldmia(rn, Rlist):       return 0xC800 | (rn << 8) | Rlist
def b_cond(cond, i, j):     return 0xD000 | (cond << 8) | ((j - i - 2) & 0xFF)
def swi(imm8):              return 0xDF00 | imm8
def b_uncond(i, j):         return 0xE000 | ((j - i - 2) & 0x7FF)

# assert kinds (match cpu_arm_test.cpp)
A_REG, A_N, A_Z, A_C, A_V, A_MEM32, A_MEM8, A_MEM16 = range(8)

cases = []
def C(name, prog, asserts, initR=None, initCpsr=0xD3, maxSteps=64, preset=None):
    r = list(initR or [0]*15) + [0]*(15-len(initR or []))
    cases.append(dict(name=name, thumb=True, prog=prog, asserts=asserts,
                      initR=r[:15], initCpsr=initCpsr, maxSteps=maxSteps,
                      preset=preset or []))

M3 = 0xFFFFFFFF

def sext8(v):
    """Sign-extend a byte to uint32 (what LDRSB stores in the register)."""
    return ((v ^ 0x80) - 0x80) & 0xFFFFFFFF
# ===================== shifts / moves / add / sub / cmp =====================
C("sh_lsl",        [lsl_imm(4,0,0)], [(A_REG,0,16)], initR=[1])
C("sh_lsr",        [lsr_imm(4,0,0)], [(A_REG,0,0x08000000)], initR=[0x80000000])
C("sh_asr",        [asr_imm(4,0,0)], [(A_REG,0,0xF8000000)], initR=[0x80000000])
C("mov_imm",       [mov_imm(0,0x42)], [(A_REG,0,0x42)])
C("mov_reg",       [mov_reg(0,1)], [(A_REG,0,0x77)], initR=[0,0x77])
C("add_imm",       [add_imm(0,5)], [(A_REG,0,15)], initR=[10])
C("sub_imm",       [sub_imm(0,3)], [(A_REG,0,7)], initR=[10])
C("add_reg",       [add_reg(1,0)], [(A_REG,0,15)], initR=[10,5])
C("sub_reg",       [sub_reg(1,0)], [(A_REG,0,7)], initR=[10,3])
# ---- regressions (2026-12-12, SpongeBob boot): ARMv4T decode fixes ----
# format 2: Rd = Rs +- Rn / imm3 (was Rdn +- Rm; imm3 forms were NOPs)
C("add3_reg",      [add3(2,1,0)], [(A_REG,2,15),(A_REG,1,10)], initR=[5,10])
C("sub3_reg",      [sub3(2,1,0)], [(A_REG,2,5),(A_C,0,1)], initR=[5,10])
C("add3_imm_mov",  [add3i(1,0,0)], [(A_REG,1,M3),(A_N,0,1)], initR=[M3,0x23])
C("sub3_imm",      [sub3i(3,2,7)], [(A_REG,3,M3),(A_C,0,0)], initR=[0,0,6])
# format 3 ADD imm8 sets C/V
C("add_imm_carry", [add_imm(0,1)], [(A_REG,0,0),(A_Z,0,1),(A_C,0,1)], initR=[M3])
# format 1: LSR/ASR #0 encode #32
C("lsr_32",        [lsr_imm(0,0,1)], [(A_REG,1,0),(A_C,0,1),(A_Z,0,1)], initR=[0x80000000])
C("asr_32",        [asr_imm(0,0,1)], [(A_REG,1,M3),(A_C,0,1)], initR=[0x80000000])
# format 5: CMP hi (was ADD), MOV with H1 (mov r8,r0), mov pc,lr branches
C("hi_cmp",        [hi_cmp(8,0)], [(A_Z,0,1),(A_REG,8,7)], initR=[7]+[0]*7+[7])
C("hi_mov_h1",     [hi_mov(8,0)], [(A_REG,8,0x5A),(A_REG,0,0x5A)], initR=[0x5A])
C("mov_pc_lr",     [hi_mov(15,14), 0x1C00, mov_imm(6,0x11), 0xE7FE],
  [(A_REG,6,0x11)], initR=[0]*14+[BASE+5])
# format 7: STRH [Rn,Rm] (was NOP)
C("strh_reg",      [strh_rm(1,0,2)], [(A_MEM16,DATA+6,0xBEEF)], initR=[DATA,0xBEEF,6])
# format 9/10: byte offset *1, half offset *2 (were *4)
C("strb_imm_off",  [strb_imm(1,0,3), ldrb_imm(2,0,3)], [(A_MEM8,DATA+3,0xAB),(A_REG,2,0xAB)],
  initR=[DATA,0xAB])
C("ldrh_imm_off",  [ldrh_imm(2,0,1)], [(A_REG,2,0x1234)], initR=[DATA],
  preset=[(DATA,0x12345678)])
# format 12: ADD Rd, PC/SP, #imm8*4 (was missing)
C("add_sp_rel",    [add_sp_rel(3,2)], [(A_REG,3,SP0+8)], initR=[0]*13+[SP0])
C("add_pc_rel",    [0x1C00, add_pc_rel(4,1)], [(A_REG,4,BASE+8)])
# format 15: LDMIA with Rn in list keeps loaded value
C("ldmia_rn_in",   [ldmia(0,0x03)], [(A_REG,0,0x1111),(A_REG,1,0x2222)], initR=[DATA],
  preset=[(DATA,0x1111),(DATA+4,0x2222)])
C("neg_misc",      [misc(9,1,0)], [(A_REG,0,M3-4)], initR=[0,5])   # r0 = -r1
# ===================== logic (misc group) =====================
C("and_misc",      [misc(0,1,0)], [(A_REG,0,0x0F)], initR=[0xFF,0x0F])
C("eor_misc",      [misc(1,1,0)], [(A_REG,0,0xF0)], initR=[0xFF,0x0F])
C("orr_misc",      [misc(12,1,0)],[(A_REG,0,0xFF)], initR=[0xF0,0x0F])
C("bic_misc",      [misc(14,1,0)],[(A_REG,0,0xF0)], initR=[0xFF,0x0F])
C("mvn_misc",      [misc(15,1,0)],[(A_REG,0,M3^0x0F)], initR=[0,0x0F])
C("tst_misc",      [misc(8,1,0)], [(A_Z,0,1)], initR=[0xF0,0x0F])
C("mul_misc",      [misc(13,1,0)],[(A_REG,0,21),(A_N,0,0),(A_Z,0,0)], initR=[3,7])
C("cmp_reg_misc",  [misc(10,1,0)],[(A_C,0,0),(A_N,0,1)], initR=[5,9])
# ===================== memory: [Rn,#imm] word/byte/half =====================
C("str_ldr_w",     [str_imm(1,0,2), ldr_imm(2,0,2)],
  [(A_MEM32,DATA+8,0xABCD),(A_REG,2,0xABCD)], initR=[DATA,0xABCD])
C("ldrb_sign",     [ldrb_imm(2,0,0)], [(A_REG,2,0x44)],
  preset=[(DATA,0x11223344)], initR=[DATA])
C("ldrsb",         [ldrsb_rm(2,0,1)], [(A_REG,2,sext8(0x85))],
  preset=[(DATA,0x85)], initR=[DATA,0])
C("ldrh",          [ldrh_imm(2,0,0)], [(A_REG,2,0x5678)],
  preset=[(DATA,0x12345678)], initR=[DATA])
C("strh_ldrh",     [strh_imm(1,0,0), ldrh_imm(2,0,0)],
  [(A_MEM16,DATA,0xBEEF),(A_REG,2,0xBEEF)], initR=[DATA,0xBEEF])
C("ldr_literal",   [ldr_lit(2,3)], [(A_REG,2,0xDEADBEEF)],
  preset=[(BASE+16,0xDEADBEEF)])
# ===================== stack pointer =====================
C("add_sp",        [add_sp(2)], [(A_REG,13,SP0+8)], initR=[0]*13+[SP0])
C("sub_sp",        [sub_sp(1)], [(A_REG,13,SP0-4)], initR=[0]*13+[SP0])
C("str_ldr_sp",    [str_sp(1,4), ldr_sp(2,4)],
  [(A_REG,2,0x1234)], initR=[0,0x1234]+[0]*11+[SP0,0])
C("push_pop",      [push(0,0x30), pop(0,0x30)],
  [(A_REG,4,0x1111),(A_REG,5,0x2222),(A_REG,13,SP0)],
  initR=[0]*4+[0x1111,0x2222]+[0]*7+[SP0,0])
C("pop_regs",      [pop(0,0x30)],
  [(A_REG,4,0x3333),(A_REG,5,0x4444),(A_REG,13,SP0+8)],
  initR=[0]*13+[SP0], preset=[(SP0,0x3333),(SP0+4,0x4444)])
# ===================== STMIA / LDMIA =====================
C("stmia",         [stmia(0,0x06)],
  [(A_MEM32,DATA,0x1111),(A_MEM32,DATA+4,0x2222),(A_REG,0,DATA+8)],
  initR=[DATA,0x1111,0x2222])
C("ldmia",         [ldmia(0,0x06)],
  [(A_REG,1,0xAAAA),(A_REG,2,0xBBBB),(A_REG,0,DATA+8)],
  initR=[DATA], preset=[(DATA,0xAAAA),(DATA+4,0xBBBB)])
# ===================== branches =====================
# B<cond> taken (AL) jumps index0 -> index3 (mov r6,#0x77)
C("b_cond_taken",  [b_cond(0x0,0,3), 0x1C00, 0x1C00, mov_imm(6,0x77)],
  [(A_REG,6,0x77)], initCpsr=0x40000013)   # Z=1 -> EQ taken
# B<cond> not taken (EQ when Z=0) falls through to index1 (mov r7,#0x55)
C("b_cond_ntaken", [b_cond(0x0,0,3), mov_imm(7,0x55)],
  [(A_REG,7,0x55)], initCpsr=0x13)   # Z clear -> EQ false
# B unconditional index0 -> index2
C("b_uncond",      [b_uncond(0,2), 0x1C00, mov_imm(6,0x33)],
  [(A_REG,6,0x33)])
# B backward: index0 -> index3 would loop; use a small forward instead
C("b_fwd",         [b_uncond(0,4), 0x1C00,0x1C00,0x1C00, mov_imm(5,0x21)],
  [(A_REG,5,0x21)])

# ===================== BL / BLX-immediate (32-bit Thumb) =====================
# Encodings verified against keystone 0.9.2 + capstone 5.0.7 (forward AND
# backward samples; formula in cpu.cpp stepThumb). hw1 prefix 11110; hw2
# prefix 11111 = BL (stay Thumb), 11101 = BLX-im (switch to ARM).
# bl_fwd: F000/F807 -> offset +0xE -> target BASE+0x12 = movs r1,#0x55 (0x2155)
C("bl_fwd", [0xF000, 0xF807] + [0]*7 + [mov_imm(1, 0x55)],
  [(A_REG, 1, 0x55), (A_REG, 14, BASE + 5)])   # LR = return addr | 1 (Thumb)
# blx_imm: F000/E80E -> offset +0x1C -> target BASE+0x20. ARM "mov r3,#0x66"
# (0xE3A03066) stored little-endian as halfwords 0x3066,0xE3A0 at idx 16,17;
# the ARM decode of those halfwords proves the BLX state switch.
C("blx_imm", [0xF000, 0xE80E] + [0]*14 + [0x3066, 0xE3A0],
  [(A_REG, 3, 0x66), (A_REG, 14, BASE + 5)])
# bl_bx_lr: BL to a callee that returns with `bx lr`. LR must carry bit 0 so
# the return stays in Thumb; the Thumb movs r5,#0x21 at idx2 only executes
# correctly if it does (regression: SpongeBob crashed on the first bx-lr return).
# F000/F802 -> target BASE+8 (idx4 = bx lr = 0x4770); idx3 = b . (0xE7FE).
C("bl_bx_lr", [0xF000, 0xF802, mov_imm(5, 0x21), 0xE7FE, 0x4770],
  [(A_REG, 5, 0x21), (A_REG, 14, BASE + 5)])

# ===================== PUSH/POP with LR/PC in the register list =============
# keystone-verified encodings: push {lr}=0xB500, push {r4,lr}=0xB510,
# pop {pc}=0xBD00, pop {r4,pc}=0xBD10 -- bit8 of the list field is the
# LR-slot (PUSH) / PC-slot (POP), i.e. the helpers' M/P parameter.
# pop_pc: pop {r0,pc} loads r0=BASE+4 and branches to BASE+8 (index 4).
C("pop_pc", [pop(1, 0x01), 0x1C00, 0x1C00, 0x1C00, mov_imm(6, 0x99)],
  [(A_REG, 0, BASE + 4), (A_REG, 6, 0x99), (A_REG, 13, SP0 + 8)],
  initR=[0]*13+[SP0, 0],
  preset=[(SP0, BASE + 4), (SP0 + 4, BASE + 8)])
# push_lr_pop_pc: push {lr} (LR=BASE+8) then pop {pc} branches there;
# SP is restored (push -4, pop +4).
C("push_lr_pop_pc", [push(1, 0x00), pop(1, 0x00), 0x1C00, 0x1C00, mov_imm(5, 0x21)],
  [(A_REG, 5, 0x21), (A_REG, 13, SP0), (A_REG, 14, BASE + 8)],
  initR=[0]*13+[SP0, BASE + 8])

# ===================== emit .inc + disassembly =====================
def emit():
    out = []
    out.append("// GENERATED by tests/asm/gen_cpu_thumb_tests.py -- DO NOT EDIT.")
    out.append("#pragma once")
    out.append("#include <cstdint>")
    out.append("namespace gba { namespace test {")
    out.append("struct TPreset { uint32_t addr; uint32_t val; };")
    out.append("struct TAssert { uint32_t kind; uint32_t idx; uint32_t val; };")
    out.append("struct CpuThumbCase {")
    out.append("    const char* name; bool thumb;")
    out.append("    uint32_t progLen; uint16_t prog[64];")
    out.append("    uint32_t initR[15]; uint32_t initCpsr;")
    out.append("    uint32_t npreset; TPreset preset[8];")
    out.append("    uint32_t maxSteps; uint32_t na; TAssert asserts[16];")
    out.append("};")
    out.append("static const CpuThumbCase g_cpu_thumb_cases[] = {")
    for c in cases:
        prog = c["prog"]
        assert len(prog) <= 64, f"{c['name']}: too many halfwords"
        out.append(f'    {{ "{c["name"]}", {"true" if c["thumb"] else "false"},')
        out.append(f'      {len(prog)}, {{ ' + ",".join(f"0x{h:04x}" for h in prog) + " },")
        out.append(f'      {{ ' + ",".join(f"0x{v:08x}" for v in c["initR"]) + f' }}, 0x{c["initCpsr"]:08x},')
        pr = c["preset"]
        out.append(f'      {len(pr)}, {{ ' + ",".join(f'{{0x{a:08x}u,0x{v:08x}u}}' for a,v in pr) + " },")
        out.append(f'      {c["maxSteps"]}, {len(c["asserts"])}, {{ ' +
                   ",".join(f'{{{k},{i},{v & 0xFFFFFFFF}}}' for k,i,v in c["asserts"]) + " } },")
    out.append("};")
    out.append(f"static const int g_num_cpu_thumb_cases = {len(cases)};")
    out.append("}} // namespace gba::test")
    with open("tests/asm/cpu_thumb_cases.inc","w") as f:
        f.write("\n".join(out)+"\n")

def verify():
    print("=== disassembly of every case halfword ===")
    for c in cases:
        parts = []
        for idx,h in enumerate(c["prog"]):
            parts.append(f"[{idx}] {h:04x}: {dis(h)}")
        print(f"-- {c['name']}: " + " | ".join(parts))

if "--verify" in sys.argv:
    verify()
else:
    emit()
    verify()
    print(f"\n[gen] wrote tests/asm/cpu_thumb_cases.inc ({len(cases)} cases)")
