// cpu.cpp -- ARM7TDMI ARM-mode interpreter (Step 04).
//
// Encoding provenance: host `as` is x86-only; ARM encodings were derived with
// keystone-engine 0.9.2 + capstone 5.0.7 and round-trip cross-checked. Where
// those tools agree we match them. NOT verified against real ARM hardware --
// flagged for Step 13 compatibility testing. keystone-derived (hardware-
// unverified): multiply field mapping (Ra/Rn in bits[3:0], Rb/Rm bits[11:8])
// and the MRS/MSR/SWP "misc" discriminators. BLX (immediate) is intentionally
// NOT implemented (keystone's encoding uses a fragile cond=1111 marker that
// collides with conditional B/BL); BX / BLX (register) are implemented.
//
// PC model: r[15] == (address of instruction being executed) + 8. Fetch reads
// r[15]-8 (trace-bypassed). Branches / PC writes set an explicit `next`; on
// exit r[15] = next + 8. PC-reading instructions observe r[15].
#include "cpu.hpp"
#include <cstdint>

namespace gba {

// ---------------- barrel shifter (shared by all data-processing) -----------
// Shift `val` by `amount` (0..255), type 0=LSL 1=LSR 2=ASR 3=ROR. Produces a
// carry-out in *carryOut. EDGE CASE ("gboy lesson"): a shift by 0 leaves the
// carry unchanged -- deliberate, documented, unverified against hardware.
static inline uint32_t barrelShift(uint32_t val, int type, uint32_t amount,
                                   uint32_t carryIn, uint32_t* carryOut) {
    uint32_t a = amount & 0xFF;
    if (a == 0) { *carryOut = carryIn; return val; }
    switch (type) {
        case 0: // LSL
            if (a >= 32) { *carryOut = 0; return 0; }
            *carryOut = (val >> (32 - a)) & 1u;
            return val << a;
        case 1: // LSR
            if (a >= 32) { *carryOut = 0; return 0; }
            *carryOut = (val >> (a - 1)) & 1u;
            return val >> a;
        case 2: // ASR
            if (a >= 32) {
                *carryOut = (val >> 31) & 1u;
                return (val & 0x80000000u) ? 0xFFFFFFFFu : 0u;
            }
            *carryOut = (val >> (a - 1)) & 1u;
            return (uint32_t)((int32_t)val >> a);
        default: { // ROR
            uint32_t n = a & 31u;
            if (n == 0) { *carryOut = (val >> 31) & 1u; return val; } // ROR by 32k
            *carryOut = (val >> (n - 1)) & 1u;
            return (val >> n) | (val << (32 - n));
        }
    }
}

static inline uint32_t ror32(uint32_t v, uint32_t n) {
    n &= 31;
    if (n == 0) return v;
    return (v >> n) | (v << (32 - n));
}

// ---------------- condition codes ------------------------------------------
bool Cpu::condHolds(uint32_t cond) const {
    bool n = flagN(), z = flagZ(), c = flagC(), v = flagV();
    switch (cond & 0xF) {
        case 0b0000: return z;
        case 0b0001: return !z;
        case 0b0010: return c;
        case 0b0011: return !c;
        case 0b0100: return n;
        case 0b0101: return !n;
        case 0b0110: return v;
        case 0b0111: return !v;
        case 0b1000: return c && !z;
        case 0b1001: return !c || z;
        case 0b1010: return (n == v);
        case 0b1011: return (n != v);
        case 0b1100: return !z && (n == v);
        case 0b1101: return z || (n != v);
        default:     return true; // 0xE AL; 0xF (NV) treated AL for Step 04
    }
}

void Cpu::reset(uint32_t romBase) {
    for (int i = 0; i < 16; i++) r[i] = 0;
    cpsr = 0xD3;                 // SVC mode (0x13) + IRQ/FIQ masked (0xC0)
    thumb = false;
    cycles = 0;
    r[13] = 0x03007F00u;         // sp: top of EWRAM (documented choice)
    r[15] = romBase + 8;         // GBA boot: PC starts past the vector table
}

uint32_t Cpu::step() { return thumb ? stepThumb() : stepArm(); }

// ---------------- data-processing ALU --------------------------------------
// op = bits[24:21]. Arithmetic ops set *carryOut/*overflowOut; logical/shift
// ops leave them at carryIn (caller uses the shifter carry instead).
static uint32_t dataAlu(uint32_t op, uint32_t op1, uint32_t op2, uint32_t carryIn,
                        bool* carryOut, bool* overflowOut) {
    *carryOut = carryIn; *overflowOut = false;
    uint64_t a = op1, b = op2;
    switch (op) {
        case 0b0000: return op1 & op2;                 // AND
        case 0b0001: return op1 ^ op2;                 // EOR
        case 0b0010: { // SUB
            *carryOut = (a >= b);
            uint32_t r = (uint32_t)(a - b);
            *overflowOut = (((op1 ^ op2) & 0x80000000u) != 0) && (((op1 ^ r) & 0x80000000u) != 0);
            return r;
        }
        case 0b0011: { // RSB (op2 - op1)
            *carryOut = (b >= a);
            uint32_t r = (uint32_t)(b - a);
            *overflowOut = (((op1 ^ op2) & 0x80000000u) != 0) && (((op2 ^ r) & 0x80000000u) != 0);
            return r;
        }
        case 0b0100: { // ADD
            uint64_t res = a + b;
            *carryOut = ((res >> 32) & 1) != 0;
            uint32_t r = (uint32_t)res;
            *overflowOut = (((op1 ^ op2) & 0x80000000u) == 0) && (((op1 ^ r) & 0x80000000u) != 0);
            return r;
        }
        case 0b0101: { // ADC (op1 + op2 + C)
            uint64_t res = a + b + (carryIn ? 1u : 0u);
            *carryOut = ((res >> 32) & 1) != 0;
            uint32_t r = (uint32_t)res;
            *overflowOut = (((op1 ^ op2) & 0x80000000u) == 0) && (((op1 ^ r) & 0x80000000u) != 0);
            return r;
        }
        case 0b0110: { // SBC (op1 - op2 - (1-C))
            uint64_t bb = b + (carryIn ? 0u : 1u);
            *carryOut = (a >= bb);
            uint32_t r = (uint32_t)(a - bb);
            *overflowOut = (((op1 ^ op2) & 0x80000000u) != 0) && (((op1 ^ r) & 0x80000000u) != 0);
            return r;
        }
        case 0b0111: { // RSC (op2 - op1 - (1-C))
            uint64_t aa = a + (carryIn ? 0u : 1u);
            *carryOut = (b >= aa);
            uint32_t r = (uint32_t)(b - aa);
            *overflowOut = (((op1 ^ op2) & 0x80000000u) != 0) && (((op2 ^ r) & 0x80000000u) != 0);
            return r;
        }
        case 0b1000: return op1 & op2;                 // TST
        case 0b1001: return op1 ^ op2;                 // TEQ
        case 0b1010: { // CMP (op1 - op2)
            *carryOut = (a >= b);
            uint32_t r = (uint32_t)(a - b);
            *overflowOut = (((op1 ^ op2) & 0x80000000u) != 0) && (((op1 ^ r) & 0x80000000u) != 0);
            return r;
        }
        case 0b1011: { // CMN (op1 + op2)
            uint64_t res = a + b;
            *carryOut = ((res >> 32) & 1) != 0;
            uint32_t r = (uint32_t)res;
            *overflowOut = (((op1 ^ op2) & 0x80000000u) == 0) && (((op1 ^ r) & 0x80000000u) != 0);
            return r;
        }
        case 0b1100: return op1 | op2;                 // ORR
        case 0b1101: return op2;                        // MOV
        case 0b1110: return op1 & ~op2;                 // BIC
        case 0b1111: return ~op2;                       // MVN
    }
    return op2;
}

// Decode operand2 (barrel-shifted). I = bit25 (1 = immediate).
static uint32_t operand2(Cpu& cpu, uint32_t w, bool I, uint32_t* shifterCarry) {
    if (I) {
        uint32_t rot = (w >> 8) & 0xF;
        uint32_t imm = w & 0xFF;
        *shifterCarry = cpu.flagC();          // immediate rotate: carry preserved
        return ror32(imm, rot * 2);
    }
    uint32_t rm = cpu.r[w & 0xF];
    int type = (w >> 5) & 3;
    if ((w >> 4) & 1) {
        // register-specified shift: amount = R[Rs] (bits[11:8])
        uint32_t rs = (w >> 8) & 0xF;
        uint32_t amt = cpu.r[rs];
        return barrelShift(rm, type, amt, cpu.flagC(), shifterCarry);
    }
    // immediate shift: amount = bits[11:7]. amount==0 => no shift (carry kept).
    uint32_t amt = (w >> 7) & 0x1F;
    return barrelShift(rm, type, amt, cpu.flagC(), shifterCarry);
}

uint32_t Cpu::stepArm() {
    uint32_t addr = r[15] - 8;
    uint32_t w = bus->read32(addr, addr, false);   // fetch, trace-bypassed
    uint32_t next = addr + 4;
    uint32_t cost = 1;

    if (traceInstr) traceInstr(addr, w, r, cpsr);

    uint32_t cond = (w >> 28) & 0xF;
    bool exec = condHolds(cond);
    uint32_t b27_24 = (w >> 24) & 0xF;
    uint32_t b7_4   = (w >> 4) & 0xF;

    if (exec) {
        if (b27_24 == 0 && b7_4 == 9) {
            // ================= multiply family =================
            // Field map verified against keystone+capstone (ARMv4T encoding):
            //   Rn=[3:0], Rm=[11:8].  32-bit MUL/MLA: Rd=[19:16], addend Ra=[15:12].
            //   64-bit UMULL/SMULL/UMLAL/SMLAL (bit23=1): RdLo=[15:12], RdHi=[19:16],
            //   bit22=signed, bit21=accumulate.  (Encoding-verified; not hardware-tested.)
            uint32_t rn = w & 0xF;              // [3:0]   multiplicand / Rn
            uint32_t rm = (w >> 8) & 0xF;       // [11:8]  multiplicand / Rm
            uint32_t f15_12 = (w >> 12) & 0xF;  // [15:12] 32-bit: addend | 64-bit: RdLo
            uint32_t f19_16 = (w >> 16) & 0xF;  // [19:16] 32-bit: Rd    | 64-bit: RdHi
            if ((w >> 23) & 1) {
                bool signed_ = (w >> 22) & 1, accum = (w >> 21) & 1;
                int64_t x = signed_ ? (int64_t)(int32_t)r[rn] : (int64_t)r[rn];
                int64_t y = signed_ ? (int64_t)(int32_t)r[rm] : (int64_t)r[rm];
                uint64_t prod = (uint64_t)(x * y);
                if (accum) {
                    uint64_t cur = ((uint64_t)r[f19_16] << 32) | r[f15_12];
                    cur += prod;
                    r[f15_12] = (uint32_t)cur; r[f19_16] = (uint32_t)(cur >> 32);
                } else {
                    r[f15_12] = (uint32_t)prod; r[f19_16] = (uint32_t)(prod >> 32);
                }
                cost = 2;
            } else {
                // 32-bit: bit21=A (accumulate), bit20=S (flags). C/V left unchanged
                // (UNPREDICTABLE on hardware for MUL/MLA with S).
                bool a = (w >> 21) & 1, s = (w >> 20) & 1;
                uint32_t res = (uint32_t)((uint64_t)r[rn] * (uint64_t)r[rm]);
                if (a) res += r[f15_12];
                r[f19_16] = res;
                if (s) setFlags((res >> 31) & 1, res == 0, flagC(), flagV());
                cost = 1;
            }
        }
        else if (((w >> 25) & 7) == 4) {
            // ================= LDM / STM =================
            // bit22 = S/^ : for LDM with PC in the register list the CPSR is loaded
            // from the PC memory word (LDM{...}^). The ^ == bit22 mapping is verified
            // via keystone/capstone; the S-bit + branch interaction is NOT
            // hardware-verified (flagged for Step 13).
            bool pre = (w >> 24) & 1, up = (w >> 23) & 1, sBit = (w >> 22) & 1,
                 wb = (w >> 21) & 1, load = (w >> 20) & 1;
            uint32_t rnIdx = (w >> 16) & 0xF, rn = r[rnIdx], list = w & 0xFFFF;
            int n = 0; for (uint32_t m = list; m; m >>= 1) n += (m & 1);
            uint32_t cur = pre ? (up ? rn + 4 : rn - 4) : rn;
            uint32_t pcVal = 0; bool pcIn = false;
            for (int reg = 0; reg < 16; reg++) {
                if (!(list & (1u << reg))) continue;
                if (load) {
                    uint32_t v = bus->read32(cur, addr, true);
                    if (reg == 15) { pcVal = v; pcIn = true; } else r[reg] = v;
                } else {
                    bus->write32(cur, (reg == 15) ? r[15] : r[reg], addr);
                }
                cur = up ? cur + 4 : cur - 4;
            }
            if (wb) r[rnIdx] = up ? rn + 4u * (uint32_t)n : rn - 4u * (uint32_t)n;
            if (load && pcIn) {
                next = pcVal;                 // standard LDM branch to the PC word
                if (sBit) cpsr = pcVal;       // LDM^: CPSR sourced from the PC word
            }
            cost = 1 + (uint32_t)n;
        }
        else if (((w >> 26) & 3) == 1) {
            // ============ single transfer: word / byte ============
            // bits[27:26]==01. bit25 selects immediate(0)/register(1) offset.
            bool U = (w >> 23) & 1, B = (w >> 22) & 1, Wb = (w >> 21) & 1,
                 L = (w >> 20) & 1, P = (w >> 24) & 1;
            uint32_t rnIdx = (w >> 16) & 0xF, rt = (w >> 12) & 0xF, rn = r[rnIdx];
            uint32_t offset = 0;
            uint32_t memAddr;
            if ((w >> 25) & 1) {
                // register offset: Rm=[3:0], shift type=[6:5], amount=[11:7]
                uint32_t rm = w & 0xF, type = (w >> 5) & 3, amt = (w >> 7) & 0x1F, dummy;
                offset = barrelShift(r[rm], (int)type, amt, flagC(), &dummy);
                memAddr = U ? rn + offset : rn - offset;
            } else {
                offset = w & 0xFFF;
                memAddr = P ? (U ? rn + offset : rn - offset) : rn;
            }
            uint32_t result = 0;
            if (L) {
                result = B ? bus->read8(memAddr, addr) : bus->read32(memAddr, addr, true);
                if (rt == 15) next = result; else r[rt] = result;
            } else {
                if (B) bus->write8(memAddr, (uint8_t)(r[rt] & 0xFF), addr);
                else   bus->write32(memAddr, r[rt], addr);
            }
            if (!((w >> 25) & 1)) {           // immediate-offset forms only
                if (!P) r[rnIdx] = U ? rn + offset : rn - offset;   // post: always
                else if (Wb) r[rnIdx] = memAddr;                     // pre: if W
            }
            cost = 2;
        }
        else if (b27_24 == 0xA || b27_24 == 0xB) {
            // ================= B / BL =================
            uint32_t imm24 = w & 0xFFFFFF;
            int32_t off = (int32_t)(imm24 << 2);
            if (imm24 & 0x800000u) off |= (int32_t)0xFF000000;   // sign-extend
            uint32_t target = r[15] + (uint32_t)off;             // r[15]==addr+8
            if (b27_24 == 0xB) r[14] = addr + 4;
            next = target;
            cost = (b27_24 == 0xB) ? 3 : 2;
        }
        else if (b27_24 == 0x1) {
            // ===== misc / halfword / signed (bits[27:24]==0001) =====
            if ((w & 0x0FFFFFF0u) == 0x012FFF10u) {
                uint32_t rm = w & 0xF, target = r[rm] & ~1u;
                thumb = r[rm] & 1; next = target; cost = 2;       // BX
            } else if ((w & 0x0FFFFFF0u) == 0x012FFF30u) {
                uint32_t rm = w & 0xF; r[14] = addr + 4;
                uint32_t target = r[rm] & ~1u; thumb = r[rm] & 1;
                next = target; cost = 2;                          // BLX (reg)
            } else if (b7_4 == 9) {
                // SWP / SWPB: Rd=[15:12], Rn=[19:16], Rm=[3:0]; B=bit22.
                // Atomic swap: Rd <- Mem[Rn]; Mem[Rn] <- Rm  (Rm left unchanged).
                // Encoding-verified (keystone/capstone); Rm-unchanged not hw-tested.
                uint32_t rd = (w >> 12) & 0xF, rn = (w >> 16) & 0xF, rm = w & 0xF;
                uint32_t memAddr = r[rn];
                uint32_t loaded;
                if ((w >> 22) & 1) { loaded = bus->read8(memAddr, addr);
                                     bus->write8(memAddr, (uint8_t)(r[rm] & 0xFF), addr); }
                else               { loaded = bus->read32(memAddr, addr, true);
                                     bus->write32(memAddr, r[rm], addr); }
                r[rd] = loaded; cost = 3;
            } else if (b7_4 == 0xB || b7_4 == 0xD || b7_4 == 0xF) {
                // ---- halfword / signed single transfer ----
                bool P = (w >> 24) & 1, U = (w >> 23) & 1, Wb = (w >> 21) & 1,
                     L = (w >> 20) & 1;
                uint32_t rnIdx = (w >> 16) & 0xF, rt = (w >> 12) & 0xF, rn = r[rnIdx];
                uint32_t offset = ((w >> 8) & 0xF) * 16u + (w & 0xF);
                uint32_t memAddr = P ? (U ? rn + offset : rn - offset) : rn;
                if (L) {
                    uint32_t result;
                    if (b7_4 == 0xB)      result = bus->read16(memAddr, addr);
                    else if (b7_4 == 0xD) result = (uint32_t)(int32_t)(int8_t)bus->read8(memAddr, addr);
                    else                  result = (uint32_t)(int32_t)(int16_t)bus->read16(memAddr, addr);
                    if (rt == 15) next = result; else r[rt] = result;
                } else {
                    if (b7_4 == 0xB) bus->write16(memAddr, (uint16_t)(r[rt] & 0xFFFF), addr);
                }
                if (!P) r[rnIdx] = U ? rn + offset : rn - offset;
                else if (Wb) r[rnIdx] = memAddr;
                cost = 2;
            } else if (((w >> 16) & 0xF) == 0xF && b7_4 == 0) {
                uint32_t rd = (w >> 12) & 0xF;                    // MRS Rd, cpsr/spsr
                r[rd] = cpsr;                                     // spsr not modeled yet
                cost = 1;
            } else if (((w >> 12) & 0xF) == 0xF && b7_4 == 0) {
                uint32_t rm = w & 0xF;                            // MSR cpsr_fc, Rm
                uint32_t maskField = (w >> 16) & 0xF;
                uint32_t mask = 0;
                if (maskField & 1) mask |= 0xF0000000u;           // c (flags) approx
                if (maskField & 2) mask |= 0x00000030u;           // x (mode/T) approx
                cpsr = (cpsr & ~mask) | (r[rm] & mask);
                cost = 1;
            } else {
                // fall through: register data-processing with bits[27:24]==0001
                // (TST/TEQ/CMP/CMN/ORR/MOV/BIC/MVN, I=0) handled by the block below
                // by re-dispatching:
                bool I = false;
                uint32_t op = (w >> 21) & 0xF, rd = (w >> 12) & 0xF,
                        rnIdx = (w >> 16) & 0xF;
                uint32_t shifterCarry, op2 = operand2(*this, w, I, &shifterCarry);
                uint32_t op1 = r[rnIdx];
                bool s = (w >> 20) & 1, cOut, vOut;
                uint32_t result = dataAlu(op, op1, op2, flagC(), &cOut, &vOut);
                bool flagsOnly = (op >= 0b1000 && op <= 0b1011);
                if (!flagsOnly && rd != 15) r[rd] = result;
                if (s) {
                    bool n = (result >> 31) & 1, z = (result == 0);
                    if (op == 0b1101 || op == 0b1111) setFlags(n, z, shifterCarry, flagV());
                    else if (op <= 0b0111 || op >= 0b1010) setFlags(n, z, cOut, vOut);
                    else setFlags(n, z, shifterCarry, flagV());
                }
                if (rd == 15 && !flagsOnly) next = result;
                cost = 1 + (s ? 1 : 0);
            }
        }
        else {
            // ================= data processing =================
            bool I = (w >> 25) & 1;
            uint32_t op = (w >> 21) & 0xF, rd = (w >> 12) & 0xF, rnIdx = (w >> 16) & 0xF;
            uint32_t shifterCarry, op2 = operand2(*this, w, I, &shifterCarry);
            uint32_t op1 = r[rnIdx];                 // Rn==15 reads r[15]==addr+8
            bool s = (w >> 20) & 1, cOut, vOut;
            uint32_t result = dataAlu(op, op1, op2, flagC(), &cOut, &vOut);
            bool flagsOnly = (op >= 0b1000 && op <= 0b1011);
            if (!flagsOnly && rd != 15) r[rd] = result;
            if (s) {
                bool n = (result >> 31) & 1, z = (result == 0);
                if (op == 0b1101 || op == 0b1111) setFlags(n, z, shifterCarry, flagV());
                else if (op <= 0b0111 || op >= 0b1010) setFlags(n, z, cOut, vOut);
                else setFlags(n, z, shifterCarry, flagV());
            }
            if (rd == 15 && !flagsOnly) next = result;   // PC write -> branch
            cost = 1 + (s ? 1 : 0);
        }
    }

    r[15] = next + 8;
    cycles += cost;
    return cost;
}

uint32_t Cpu::stepThumb() {
    // Step 05 implements Thumb. Reached only if a BX switched to Thumb.
    uint32_t addr = r[15] - 8;
    if (traceInstr) traceInstr(addr, 0, r, cpsr);
    r[15] = addr + 4 + 8;
    cycles += 1;
    return 1;
}

} // namespace gba
