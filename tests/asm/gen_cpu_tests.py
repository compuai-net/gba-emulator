#!/usr/bin/env python3
# Generates tests/asm/cpu_cases.inc -- a C++ data table of ARM-mode CPU test
# cases (Step 04). Encodings: keystone-engine 0.9.2 (host `as` is x86-only);
# B/BL offsets computed directly (PC-relative to addr+8). Expected values are
# hand-computed per case. Run:  python3 tests/asm/gen_cpu_tests.py
import sys, os
sys.path.insert(0, "/workspace/.local/lib/python3.12/site-packages")
from keystone import *

BASE = 0x02000000          # EWRAM program base
DATA = 0x02006000          # EWRAM data area
ks = Ks(KS_ARCH_ARM, KS_MODE_ARM)

def asm(line):
    try:
        e, _ = ks.asm(line)
    except KsError as ex:
        raise SystemExit(f"keystone FAILED on {line!r}: {ex}")
    if e is None:
        raise SystemExit(f"keystone returned None on: {line!r}")
    return int.from_bytes(bytes(e), "little")

def branch_word(is_bl, i, j):
    off = 4 * (j - i - 2)          # target - (instr_addr + 8)
    imm = (off >> 2) & 0xFFFFFF
    # unconditional B/BL => cond field 0xE (AL): 0xEA000000 / 0xEB000000
    return (0xEB000000 if is_bl else 0xEA000000) | imm

# assert kinds
A_REG, A_N, A_Z, A_C, A_V, A_MEM32, A_MEM8, A_MEM16 = range(8)

cases = []
def C(name, prog, asserts, initR=None, initCpsr=0xD3, maxSteps=48, preset=None):
    r = (initR or [0]*16) + [0]*16
    cases.append(dict(name=name, prog=prog, asserts=asserts, initR=r[:16],
                      initCpsr=initCpsr, maxSteps=maxSteps, preset=preset or []))

# ---- data processing + flags ------------------------------------------------
C("dp_movaddsub", ["mov r0,#10","add r0,r0,#5","sub r0,r0,#3"], [(A_REG,0,12)])
C("dp_mvn_carry", ["mvn r0,#0","adds r0,r0,#1"],
  [(A_REG,0,0),(A_Z,0,1),(A_C,0,1),(A_N,0,0)])
C("dp_subs_zero", ["subs r0,r0,#10"], [(A_REG,0,0),(A_Z,0,1),(A_C,0,1)],
  initR=[10]+[0]*15)
C("dp_cmp_lt", ["cmp r0,r1"], [(A_C,0,0),(A_Z,0,0),(A_N,0,1)], initR=[5,9]+[0]*14)
C("dp_tst", ["tst r0,#0x0F"], [(A_Z,0,1)], initR=[0xF0]+[0]*15)
C("dp_and_eor", ["and r2,r0,r1","eor r3,r0,r1"],
  [(A_REG,2,0x0F00),(A_REG,3,0xF0F0)], initR=[0xFF00,0x0FF0]+[0]*14)
C("dp_rsb", ["rsb r2,r0,r1"], [(A_REG,2,7)], initR=[3,10]+[0]*14)
C("dp_bic", ["bic r2,r0,r1"], [(A_REG,2,0xF0)], initR=[0xFF,0x0F]+[0]*14)
C("dp_adc_sbc", ["adc r2,r0,r1","sbc r3,r0,r1"], [(A_REG,2,9),(A_REG,3,2)],
  initR=[5,3]+[0]*14, initCpsr=0xD3|(1<<29))
C("dp_teq", ["mov r0,#0x41","mov r1,#0x41","teq r0,r1"], [(A_Z,0,1)])
C("dp_cmn", ["cmn r0,r1"], [(A_N,0,1),(A_V,0,1),(A_Z,0,0)],
  initR=[0x40000000,0x40000000]+[0]*14)
# ---- barrel shifter ---------------------------------------------------------
C("shift_lsl_reg", ["mov r3,r0,lsl r1"], [(A_REG,3,16)], initR=[1,4]+[0]*14)
C("shift_lsl_imm", ["mov r3,r0,lsl #4"], [(A_REG,3,16)], initR=[1]+[0]*15)
C("shift_lsr", ["mov r3,r0,lsr r1"], [(A_REG,3,0x08000000)],
  initR=[0x80000000,4]+[0]*14)
C("shift_asr", ["mov r3,r0,asr r1"], [(A_REG,3,0xF8000000)],
  initR=[0x80000000,4]+[0]*14)
C("shift_ror", ["mov r3,r0,ror r1"], [(A_REG,3,0x80000000)], initR=[1,1]+[0]*14)
# Shift-by-0 edge case (plan note). We assert result + N/Z (confident); the carry
# behavior at shift-by-0 is NOT asserted here: our barrelShift keeps carry-in on a
# 0-shift, while the plan warns hardware may source carry from the shifter even at
# 0. UNVERIFIED -- validate against the AntonioND ROM / hardware in Step 13.
C("shift_lsl0_imm", ["movs r3,r0,lsl #0"],
  [(A_REG,3,0x80000000),(A_N,0,1),(A_Z,0,0)], initR=[0x80000000]+[0]*15, initCpsr=0x13)
C("shift_lsl0_reg", ["movs r3,r0,lsl r1"],
  [(A_REG,3,0x80000000),(A_N,0,1),(A_Z,0,0)], initR=[0x80000000,0]+[0]*14, initCpsr=0x13)
# ---- multiply (acceptance: MUL flags) --------------------------------------
C("mul_basic", ["mul r0,r1,r2"], [(A_REG,0,21)], initR=[0,3,7]+[0]*13)
# Rd in bits[19:16] (NOT [15:12]) -- catches the Rd-field mapping bug
C("mul_rd5", ["mul r5,r4,r6"], [(A_REG,5,35),(A_REG,4,5),(A_REG,6,7)],
  initR=[0,0,0,0,5,0,7]+[0]*9)
C("mul_flags", ["muls r0,r1,r2"], [(A_REG,0,0xFFFFFFFE),(A_N,0,1),(A_Z,0,0)],
  initR=[0,0xFFFFFFFF,2]+[0]*13)
C("mla", ["mla r0,r1,r2,r3"], [(A_REG,0,22)], initR=[0,3,4,10]+[0]*12)
C("umull", ["umull r0,r1,r2,r3"], [(A_REG,0,0),(A_REG,1,1)],
  initR=[0,0,0x10000,0x10000]+[0]*12)
C("smull_neg", ["smull r0,r1,r2,r3"], [(A_REG,0,0xFFFFFFFA),(A_REG,1,0xFFFFFFFF)],
  initR=[0,0,0xFFFFFFFE,3]+[0]*12)
C("smlal_accum", ["smlal r0,r1,r2,r3"], [(A_REG,0,0x5E),(A_REG,1,0)],
  initR=[100,0,0xFFFFFFFE,3]+[0]*12)
# ---- transfers: word/byte/halfword/signed ----------------------------------
C("tr_str_ldr_word", ["str r0,[r1]","ldr r2,[r1]"],
  [(A_MEM32,DATA,0x12345678),(A_REG,2,0x12345678)], initR=[0x12345678,DATA]+[0]*14)
C("tr_strb_ldrb", ["strb r0,[r1]","ldrb r2,[r1]"],
  [(A_MEM8,DATA,0xAB),(A_REG,2,0xAB)], initR=[0xAB,DATA]+[0]*14)
C("tr_strh_ldrh", ["strh r0,[r1]","ldrh r2,[r1]"],
  [(A_MEM16,DATA,0x1234),(A_REG,2,0x1234)], initR=[0x1234,DATA]+[0]*14)
C("tr_ldrsb", ["mov r3,#0x80","strb r3,[r1]","ldrsb r2,[r1]"],
  [(A_REG,2,0xFFFFFF80)], initR=[0,DATA]+[0]*14)
C("tr_ldrsh", ["mov r3,#0x8000","strh r3,[r1]","ldrsh r2,[r1]"],
  [(A_REG,2,0xFFFF8000)], initR=[0,DATA]+[0]*14)
# ---- transfers: indexing modes (acceptance: pre/post) ----------------------
# NOTE: 0x11111111-style words are NOT valid ARM immediates (only 8-bit values
# rotated by an even amount), so source constants are preset via initR instead.
C("tr_str_pre_index", ["str r0,[r1]","str r2,[r1,#4]!"],
  [(A_MEM32,DATA,0x11111111),(A_MEM32,DATA+4,0x22222222),(A_REG,1,DATA+4)],
  initR=[0x11111111,DATA,0x22222222]+[0]*13)
C("tr_ldr_post_index", ["str r0,[r1]","ldr r2,[r1],#4"],
  [(A_REG,2,0x33333333),(A_REG,1,DATA+4)], initR=[0x33333333,DATA]+[0]*14)
C("tr_ldr_no_wb", ["str r0,[r1,#4]","ldr r2,[r1,#4]"],
  [(A_REG,2,0x44444444),(A_REG,1,DATA)], initR=[0x44444444,DATA]+[0]*14)
C("tr_ldr_reg_off", ["str r0,[r1,r2]","ldr r3,[r1,r2]"],
  [(A_REG,3,0x55555555)], initR=[0x55555555,DATA,8]+[0]*13)
C("tr_ldr_reg_off_shift", ["str r0,[r1,r2,lsl #2]","ldr r3,[r1,r2,lsl #2]"],
  [(A_REG,3,0x66666666)], initR=[0x66666666,DATA,1]+[0]*13)

# ---- halfword / signed family, ALL indexing modes (Step 06 CPU fix) --------
# scroll.gba exposed two silent no-ops: post-indexed (P=0 -> bits[27:24]=0000)
# forms never reached the halfword handler, and register-offset forms (bit22=0)
# were mis-decoded as immediate.  Encodings verified with keystone+capstone.
# NOTE: post-indexed transfers access [Rn] itself; the writeback adds/subtracts
# the offset afterwards.
C("tr_strh_post", ["strh r0,[r1],#4"],
  [(A_MEM16,DATA,0xABCD),(A_REG,1,DATA+4)], initR=[0xABCD,DATA]+[0]*14)
C("tr_ldrh_post", ["ldrh r0,[r1],#4"],
  [(A_REG,0,0x5678),(A_REG,1,DATA+4)], initR=[0,DATA]+[0]*14,
  preset=[(DATA,0x5678)])
C("tr_strh_post_neg", ["strh r0,[r1],#-4"],
  [(A_MEM16,DATA+8,0x7777),(A_REG,1,DATA+4)], initR=[0x7777,DATA+8]+[0]*14)
C("tr_ldrsb_post", ["ldrsb r0,[r1],#4"],
  [(A_REG,0,0xFFFFFF80),(A_REG,1,DATA+4)], initR=[0,DATA]+[0]*14,
  preset=[(DATA,0x80)])
C("tr_ldrsh_post", ["ldrsh r0,[r1],#4"],
  [(A_REG,0,0xFFFF8000),(A_REG,1,DATA+4)], initR=[0,DATA]+[0]*14,
  preset=[(DATA,0x8000)])
C("tr_strh_pre_wb", ["strh r0,[r1,#4]!"],
  [(A_MEM16,DATA+4,0x3344),(A_REG,1,DATA+4)], initR=[0x3344,DATA]+[0]*14)
C("tr_ldrh_pre_wb", ["ldrh r0,[r1,#4]!"],
  [(A_REG,0,0x1122),(A_REG,1,DATA+4)], initR=[0,DATA]+[0]*14,
  preset=[(DATA+4,0x1122)])
C("tr_strh_reg", ["strh r0,[r1,r2]"],
  [(A_MEM16,DATA+6,0xBEEF)], initR=[0xBEEF,DATA,6]+[0]*13)
C("tr_ldrh_reg", ["ldrh r0,[r1,r2]"],
  [(A_REG,0,0xCAFE)], initR=[0,DATA,6]+[0]*13,
  preset=[(DATA+4,0xCAFE0000)])   # aligned word: halfword 0xCAFE at DATA+6
C("tr_strh_reg_neg", ["strh r0,[r1,-r2]"],
  [(A_MEM16,DATA,0xF00D)], initR=[0xF00D,DATA+8,8]+[0]*13)
C("tr_ldrsb_reg", ["ldrsb r0,[r1,r2]"],
  [(A_REG,0,0xFFFFFF80)], initR=[0,DATA,4]+[0]*13, preset=[(DATA+4,0x80)])
# ---- LDM / STM (acceptance: LDM with PC in list) ---------------------------
C("stm_ia_wb", ["stmia r4!,{r0,r1,r2,r3}"],
  [(A_MEM32,DATA,1),(A_MEM32,DATA+4,2),(A_MEM32,DATA+8,3),(A_MEM32,DATA+12,4),
   (A_REG,4,DATA+16)], initR=[1,2,3,4,DATA]+[0]*11)
# ldm with PC in list -> branch to preset target (idx4 sentinel)
C("ldm_pc_branch",
  ["ldmia r4,{r0,pc}","mov r1,#0x11","mov r1,#0x22","mov r1,#0x33","mov r1,#0xEE"],
  [(A_REG,1,0xEE)], initR=[0,0,0,0,DATA], maxSteps=10,
  preset=[(DATA+4, BASE+16)])
# STMDB maps the register list (ascending) onto the address block (ascending):
# the LOWEST register lands at the LOWEST address of the block -- the SAME
# convention as stm_ia_wb above and as Thumb PUSH.  The P/U bits only choose
# the block's position relative to Rn (here DB: block=[Rn-4N, Rn), wb=Rn-4N).
# Cross-checked three ways: (1) stm_ia_wb uses the identical convention;
# (2) the PUSH/POP round-trip requires lr and pc to share the HIGHEST slot
#     (stmdb {..,lr} + ldmia {..,pc}); (3) a real ROM's prologue/epilogue pair
#     only returns correctly under this ordering.  The previous expectation had
#     the order REVERSED (r0->DATA+12), which sent every ARM function return to
#     a callee-saved register instead of lr -- the Step-06 boot-escape bug.
C("stmdb", ["stmdb r4!,{r0,r1,r2,r3}"],
  [(A_MEM32,DATA,0xA),(A_MEM32,DATA+4,0xB),(A_MEM32,DATA+8,0xC),
   (A_MEM32,DATA+12,0xD),(A_REG,4,DATA)], initR=[0xA,0xB,0xC,0xD,DATA+16])
# LDM with S (the ^ suffix == bit22): PC in list -> CPSR loaded from the PC word.
# maxSteps=1 so the branch target (== the CPSR value) is never executed.
C("ldm_s_cpsr", ["ldmia r4,{r0,pc}^"],
  [(A_REG,0,0x11111111),(A_N,0,1),(A_Z,0,0),(A_C,0,1),(A_V,0,0)],
  initR=[0,0,0,0,DATA]+[0]*11, maxSteps=1,
  preset=[(DATA,0x11111111),(DATA+4,0xA0000013)])
# ---- branches ---------------------------------------------------------------
C("br_b_forward", [("b",0,2),"mov r0,#0x99","mov r1,#0x77"],
  [(A_REG,1,0x77),(A_REG,0,0)], maxSteps=6)
C("br_bl_link", [("bl",0,3),"mov r0,#0x99","mov r0,#0xAA","mov r1,#0x77"],
  [(A_REG,1,0x77),(A_REG,14,BASE+4),(A_REG,0,0)], maxSteps=6)
C("br_bx", [("raw",0xE12FFF10),"mov r1,#0x11","mov r1,#0x22","mov r1,#0x33",
            "mov r1,#0x88"],
  [(A_REG,1,0x88)], initR=[BASE+16]+[0]*15, maxSteps=6)
# ---- conditional execution --------------------------------------------------
C("cond_eq_ne", ["mov r0,#5","mov r1,#5","cmp r0,r1",
                 "moveq r2,#0x11","movne r3,#0x22"],
  [(A_REG,2,0x11),(A_REG,3,0)], maxSteps=8)
# ---- SWP --------------------------------------------------------------------
C("swp_word", ["swp r0,r1,[r2]"],
  [(A_REG,0,0x55555555),(A_MEM32,DATA,0xAAAAAAAA),(A_REG,1,0xAAAAAAAA)],
  initR=[0,0xAAAAAAAA,DATA]+[0]*13, preset=[(DATA,0x55555555)])
C("swpb_byte", ["swpb r0,r1,[r2]"],
  [(A_REG,0,0x12),(A_MEM8,DATA,0xAB),(A_REG,1,0x123456AB)],
  initR=[0,0x123456AB,DATA]+[0]*13, preset=[(DATA,0x12)])

def resolve(prog):
    words = []
    for i, item in enumerate(prog):
        if isinstance(item, tuple):
            if item[0] == "b":   words.append(branch_word(False, i, item[2]))
            elif item[0] == "bl":words.append(branch_word(True, i, item[2]))
            elif item[0] == "raw": words.append(item[1] & 0xFFFFFFFF)
            else: raise SystemExit(f"bad tuple {item}")
        else:
            words.append(asm(item))
    return words

out = []
out.append("// GENERATED by tests/asm/gen_cpu_tests.py -- do not edit by hand.")
out.append("// ARM-mode CPU test cases (Step 04). Encodings: keystone-engine 0.9.2.")
out.append("#pragma once")
out.append("#include <cstdint>")
out.append("struct CpuAssert { int kind; uint32_t idx; uint32_t val; };")
out.append("struct CpuPreset { uint32_t addr; uint32_t val; };")
out.append("struct CpuCase { const char* name; uint32_t initR[16]; uint32_t initCpsr;")
out.append("    const uint32_t* prog; int progLen; int maxSteps;")
out.append("    CpuAssert asserts[16]; int na; CpuPreset preset[8]; int npreset; };")
out.append("")
entries = []
for k, c in enumerate(cases):
    words = resolve(c["prog"])
    arr = f"prog_{k}"
    out.append(f"static const uint32_t {arr}[] = {{ " +
               ", ".join(f"0x{w:08X}U" for w in words) +
               f" }};  // {c['name']} ({len(words)} instr)")
    na = len(c["asserts"]); np = len(c["preset"])
    alits = ", ".join("{%d,%uU,%uU}" % (kk, ii, vv) for kk, ii, vv in c["asserts"])
    alits += (", " if alits else "") + ", ".join("{0,0,0}" for _ in range(16 - na))
    plits = ", ".join("{%uU,%uU}" % (aa, vv) for aa, vv in c["preset"])
    plits += (", " if plits else "") + ", ".join("{0,0}" for _ in range(8 - np))
    initR = ", ".join(f"{v}U" for v in c["initR"])
    entries.append(f'  {{"{c["name"]}", {{{initR}}}, {c["initCpsr"]}U, {arr}, '
                   f'{len(words)}, {c["maxSteps"]}, {{{alits}}}, {na}, {{{plits}}}, {np}}},')
out.append("static const CpuCase g_cpu_cases[] = {")
out.extend(entries)
out.append("};")
out.append(f"static const int g_num_cpu_cases = {len(cases)};")
out.append("")

os.makedirs("tests/asm", exist_ok=True)
with open("tests/asm/cpu_cases.inc", "w") as f:
    f.write("\n".join(out))
print(f"wrote tests/asm/cpu_cases.inc with {len(cases)} cases")
