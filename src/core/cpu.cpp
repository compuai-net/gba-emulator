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
#include <cstdio>
#include <cstdlib>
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
            if (a == 32) { *carryOut = val & 1u; return 0; }
            if (a > 32) { *carryOut = 0; return 0; }
            *carryOut = (val >> (32 - a)) & 1u;
            return val << a;
        case 1: // LSR
            if (a == 32) { *carryOut = (val >> 31) & 1u; return 0; }
            if (a > 32) { *carryOut = 0; return 0; }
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

// ARM7TDMI misaligned loads: the bus always transfers aligned data; LDR
// returns the aligned word rotated right by 8*(addr&3), LDRH the aligned
// halfword rotated by 8 when addr is odd, and a misaligned LDRSH behaves like
// LDRSB. (Previously the raw misaligned address went to the bus.)
static inline uint32_t loadWord(Bus& b, uint32_t a, uint32_t pc) {
    return ror32(b.read32(a & ~3u, pc, true), (a & 3u) * 8u);
}
static inline uint32_t loadHalf(Bus& b, uint32_t a, uint32_t pc) {
    return ror32(b.read16(a & ~1u, pc), (a & 1u) * 8u);
}
static inline uint32_t loadSHalf(Bus& b, uint32_t a, uint32_t pc) {
    if (a & 1u) return (uint32_t)(int32_t)(int8_t)b.read8(a, pc);
    return (uint32_t)(int32_t)(int16_t)b.read16(a, pc);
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
    for (int i = 0; i < 6; i++) r14Bank[i] = 0;   // fresh LR banks
    // Step 14b: seed every SP bank with the hardware reset value (GBATEK:
    // SP_irq = 0x03007FE0 at reset). Modes the game never initializes (SVC
    // for SWI, ...) still get a valid IWRAM stack for the shim's push.
    for (int i = 0; i < 6; i++) spBank[i] = 0x03007FE0u;
    // Boot mode: the GBA BIOS hands the game a non-SVC mode so a retail
    // `bl wrapper; swi; mov pc,lr` BIOS call does not clobber its own link
    // register (an SVC-mode SWI would overwrite LR_svc the bl just set). The
    // emulator's own CPU harnesses run main code in USER mode for the same
    // reason. GBA_BOOT_MODE (hex) overrides for A/B testing; default USER.
    uint32_t bootMode = 0x10;                     // USER (0x10) + IRQ/FIQ masked
    if (const char* e = getenv("GBA_BOOT_MODE")) {
        long v = strtol(e, nullptr, 0);
        if (v >= 0 && v <= 0x1F) bootMode = (uint32_t)v;
    }
    cpsr = bootMode | 0xC0u;      // boot mode + IRQ/FIQ masked (0xC0)
    thumb = false;
    cycles = 0;
    r[13] = 0x03007F00u;         // sp: top of EWRAM (documented choice)
    r[15] = romBase + 8;         // GBA boot: PC starts past the vector table
    ime = false;                  // fresh interrupt state (handRun reuses one
    eiPending = false;            // Cpu -- reset() must clear it, else a prior
    halted = false;               // case's ime/halted leak into the next one
    hleWaitAddr = 0xFFFFFFFFu;
}

// ---------------- Step 05/06: instruction-boundary semantics ---------------
// Every instruction boundary: (1) sync the IME register (0x04000208) into the
// ime member, (2) dispatch a pending IRQ if IME is set and CPSR.I is clear,
// (3) apply a deferred ei() raise and persist it to the register, (4) execute
// one instruction. The EI-delay models the gboy lesson: ei() does not raise
// IME until AFTER this boundary's poll, so an IRQ requested across the ei()
// boundary is delivered one boundary late (matches the observed gboy
// behaviour the plan calls out). A game writing 0x04000208=1 instead takes
// effect at the very next boundary's poll (Step 06: IME is a pure register).
uint32_t Cpu::step() {
    // Step 06: on the GBA, IME is a pure MMIO register (0x04000208) -- there
    // is no EI/DI instruction. Sync it first so a game's register write takes
    // effect at the very next boundary's poll; the ei() test hook still gets
    // exactly one deferred raise that lands after the poll (gboy lesson).
    if (bus) ime = (bus->read16(0x04000208u, r[15], false) & 1u) != 0;
    // Step 06: HALT mode. A write to HALTCNT (0x04000301, bit0=0) latches a
    // halt request on the Bus; the CPU picks it up at the next boundary and
    // pauses. While paused it advances the master clock in line-sized slices
    // (returning the slice so the frame loop steps the PPU) without executing
    // anything. An enabled, pending IRQ ((IE & IF) != 0) wakes it; on the wake
    // boundary pollIrq below then delivers the exception, and the shim's
    // `subs pc, lr, #4` resumes at the not-yet-executed instruction after the
    // HALTCNT write -- exactly the real-hardware behaviour.
    if (bus && bus->consumeHalt()) halted = true;
    if (halted) {
        uint32_t ie   = bus->read16(0x04000200u, r[15], false);
        uint32_t iflg = bus->read16(0x04000202u, r[15], false);
        static int dbg2 = -1;
        if (dbg2 < 0) { const char* e = std::getenv("GBA_IRQ_DEBUG"); dbg2 = (e && *e) ? 1 : 0; }
        if (dbg2) std::fprintf(stderr, "[halt] ie=0x%02x if=0x%02x wake=%d\n",
                               ie, iflg, (int)((ie & iflg) != 0));
        if ((ie & iflg) == 0) {
            const uint32_t kHaltSlice = 1232;   // one PPU line (Ppu::kLineCycles)
            cycles += kHaltSlice;
            return kHaltSlice;
        }
        halted = false;                          // woken: fall through to pollIrq
    }
    if (pollIrq(*bus)) { cycles += 3; return 3; }   // exception entry cost (documented choice)
    if (eiPending) {
        eiPending = false;
        ime = true;
        // Persist the raise into the register, or the next boundary's sync
        // (which reads MMIO=0) would cancel it before it is ever polled.
        if (bus) bus->write16(0x04000208u, 1, r[15]);
    }
    return thumb ? stepThumb() : stepArm();
}

// ---------------- Step 05: processor modes / banking -----------------------
int Cpu::bankIdx(int m) {
    switch (m) {
        case MODE_FIQ: return 1;
        case MODE_IRQ: return 2;
        case MODE_SVC: return 3;
        case MODE_ABT: return 4;
        case MODE_UND: return 5;
        default:        return 0;   // USR (0x10) and anything else -> slot 0
    }
}

void Cpu::ei() { eiPending = true; }
void Cpu::di() {
    eiPending = false;
    ime = false;
    // Mirror the disable into the IME register so the per-boundary sync in
    // step() cannot resurrect it (and a stale MMIO=1 from a previous test
    // case cannot leak into this one -- handRun reuses one Bus).
    if (bus) bus->write16(0x04000208u, 0, r[15]);
}

// IRQ dispatch. IE=0x04000200, IF=0x04000202 (GBATEK, IF write-1-to-clear).
// All GBA IRQ sources share the single 0x18 vector; the handler is expected to
// acknowledge (clear) the IF bit it services. LR_irq = (not-yet-executed addr)+4.
bool Cpu::pollIrq(Bus& bus) {
    if (!ime) return false;
    if (cpsr & 0x80u) return false;                 // CPSR.I masks IRQ
    uint32_t ie = bus.read16(0x04000200u, 0, false);
    uint32_t iflg = bus.read16(0x04000202u, 0, false);
    if ((ie & iflg) == 0) return false;
    uint32_t notExecuted = r[15] - 8;               // the instruction about to run
    enterException(vectorBase + 0x18u, MODE_IRQ, /*setI*/true, /*setF*/false,
                   notExecuted + 4);
    return true;
}

// Swap the active processor mode, banking the outgoing mode's r13/r14 and
// loading the incoming mode's r13/r14 (Step 06 fix: r14; Step 14b fix: r13).
// On real ARM every privileged mode owns its own SP -- without banking, the
// game's IRQ handler pushes onto the interrupted mode's stack and corrupts
// frames below SP (SpongeBob tile-copy corruption). No-op when unchanged.
void Cpu::switchMode(int newMode) {
    int old = mode();
    if (old == newMode) return;
    int ob = bankIdx(old), nb = bankIdx(newMode);
    spBank[ob] = r[13];                            // save outgoing SP
    r14Bank[ob] = r[14];                           // save outgoing LR
    cpsr = (cpsr & ~0x1Fu) | (uint32_t)newMode;    // switch mode bits
    r[13] = spBank[nb];                            // load incoming SP
    r[14] = r14Bank[nb];                           // load incoming LR
}

void Cpu::enterException(uint32_t vector, int newMode, bool setI, bool setF,
                        uint32_t retAddr) {
    uint32_t saved = cpsr;
    if (thumb) saved |= (1u << 24); else saved &= ~(1u << 24);  // T-bit convention
    spsrBank[bankIdx(newMode)] = saved;             // SPSR of the NEW mode
    switchMode(newMode);                            // bank outgoing r14 (Step 06 fix)
    cpsr &= ~(1u << 24);                             // T=0 (ARM state on entry)
    if (setI) cpsr |= 0x80u;
    if (setF) cpsr |= 0x40u;
    thumb = false;
    r[14] = retAddr;
    r[15] = vector + 8;                              // fetch resumes at `vector`
}

void Cpu::restoreCpsrOnReturn() {
    uint32_t v = spsrBank[bankIdx(mode())];
    int target = v & 0x1F;
    int cur = mode();
    if (cur != target) {                            // bank exception SP+LR back
        int cb = bankIdx(cur), tb = bankIdx(target);
        spBank[cb] = r[13];  r14Bank[cb] = r[14];   // save exception-mode SP+LR
        r[13] = spBank[tb];  r[14] = r14Bank[tb];   // restore target-mode SP+LR
    }
    cpsr = v;
    thumb = (v >> 24) & 1;                           // re-sync T state
}

// Native SWI #6 (Div) -- Step 06 BIOS-less bridge.
// Retail semantics (cross-checked against emibios src/swi/math/div.s and the
// retrointernals gba-bios-reference "SWI 0x06 -- Div"):
//   entry:  r0 = Number (dividend), r1 = Divisor
//   return: r0 = Number / Divisor  (signed, truncates toward zero)
//           r1 = Number % Divisor  (remainder takes the sign of Number)
//           r3 = |quotient|
// SpongeBob's IWRAM audio driver calls SWI #0x60000 (Div) while filling its
// sample ring during init; without a real result the ring chunk size stays 0
// and the resampler runs away (the IRQ-storm root cause). Div-by-zero: retail
// hangs for |Number| >= 2; we leave the registers unchanged instead (nothing
// under test divides by zero). INT32_MIN / -1 wraps to 0x80000000 like the
// hardware would. Flags are irrelevant: the shim's movs pc,lr restores the
// caller's CPSR from SPSR on return.
void Cpu::svcDiv() {
    const int32_t a = (int32_t)r[0];
    const int32_t b = (int32_t)r[1];
    if (b == 0) return;                              // simplification: retail hangs
    int32_t q, rem;
    if (a == (int32_t)0x80000000 && b == -1) {       // overflow wrap
        q = (int32_t)0x80000000; rem = 0;
    } else {
        q = a / b;                                   // truncates toward zero
        rem = a % b;                                 // sign of dividend
    }
    r[0] = (uint32_t)q;
    r[1] = (uint32_t)rem;
    r[3] = (q < 0) ? (uint32_t)(-(int64_t)q) : (uint32_t)q;   // |q|
}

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
        uint32_t v = ror32(imm, rot * 2);
        // rot == 0: carry preserved; otherwise carry = bit 31 of the result.
        *shifterCarry = rot ? ((v >> 31) & 1u) : cpu.flagC();
        return v;
    }
    uint32_t rm = cpu.r[w & 0xF];
    int type = (w >> 5) & 3;
    if ((w >> 4) & 1) {
        // register-specified shift: amount = R[Rs] (bits[11:8])
        uint32_t rs = (w >> 8) & 0xF;
        uint32_t amt = cpu.r[rs];
        return barrelShift(rm, type, amt, cpu.flagC(), shifterCarry);
    }
    // immediate shift: amount = bits[11:7]. amount==0 is special (ARM ARM):
    // LSL #0 = no shift (carry kept), LSR #0 / ASR #0 encode a shift by 32,
    // ROR #0 encodes RRX (rotate right by one through carry).
    uint32_t amt = (w >> 7) & 0x1F;
    if (amt == 0 && type != 0) {
        if (type == 3) {                                   // RRX
            *shifterCarry = rm & 1u;
            return (cpu.flagC() ? 0x80000000u : 0u) | (rm >> 1);
        }
        amt = 32;                                          // LSR/ASR #32
    }
    return barrelShift(rm, type, amt, cpu.flagC(), shifterCarry);
}

uint32_t Cpu::stepArm() {
    uint32_t addr = r[15] - 8;
    uint32_t w = bus->read32(addr, addr, false);   // fetch, trace-bypassed
    uint32_t next = addr + 4;
    uint32_t cost = 1;
    bool exceptionTaken = false;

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
            // ARM LDM/STM register<->address mapping (verified against the
            // canonical prologue/epilogue symmetry and the SpongeBob boot stub):
            // the register list (ascending) maps onto a contiguous block of N
            // words (ascending): the LOWEST-numbered register lives at the
            // LOWEST address in every variant.  P/U only select the block's
            // position relative to Rn:
            //   IA (P=0,U=1): [Rn,        Rn+4N)     writeback Rn+4N
            //   IB (P=1,U=1): [Rn+4,      Rn+4+4N)   writeback Rn+4N
            //   DA (P=0,U=0): [Rn-4(N-1), Rn]        writeback Rn-4(N-1)
            //   DB (P=1,U=0): [Rn-4N,     Rn-4)      writeback Rn-4N
            // (STMDB sp!,{r4-r10,lr} + LDMIA sp!,{r4-r10,pc} is slot-symmetric
            //  exactly under this rule: lr and pc share the highest slot.)
            uint32_t lo, wback;
            if (n == 0) {                     // empty list: UNPREDICTABLE, leave Rn
                lo = rn; wback = rn;
            } else if (up) {
                lo = pre ? rn + 4 : rn;
                wback = rn + 4u * (uint32_t)n;
            } else {
                lo = pre ? rn - 4u * (uint32_t)n
                         : rn - 4u * ((uint32_t)n - 1);
                wback = lo;
            }
            uint32_t cur = lo;
            uint32_t pcVal = 0; bool pcIn = false;
            for (int reg = 0; reg < 16; reg++) {
                if (!(list & (1u << reg))) continue;
                if (load) {
                    uint32_t v = bus->read32(cur, addr, true);
                    if (reg == 15) { pcVal = v; pcIn = true; } else r[reg] = v;
                } else {
                    bus->write32(cur, (reg == 15) ? r[15] : r[reg], addr);
                }
                cur += 4;                     // always ascending inside the block
            }
            if (wb) r[rnIdx] = wback;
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
                if (amt == 0 && type == 3)                         // RRX
                    offset = (flagC() ? 0x80000000u : 0u) | (r[rm] >> 1);
                else
                    offset = barrelShift(r[rm], (int)type,
                                         (amt == 0 && type != 0) ? 32u : amt, flagC(), &dummy);
                memAddr = U ? rn + offset : rn - offset;
            } else {
                offset = w & 0xFFF;
                memAddr = P ? (U ? rn + offset : rn - offset) : rn;
            }
            uint32_t result = 0;
            if (L) {
                result = B ? bus->read8(memAddr, addr) : loadWord(*bus, memAddr, addr);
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
        else if (((w >> 25) & 7) == 0 && ((w >> 22) & 1) &&
                 (b7_4 == 0xB || b7_4 == 0xD || b7_4 == 0xF)) {
            // ===== halfword / signed single transfer, IMMEDIATE offset =====
            // Class (keystone+capstone verified, ARMv4T): bits[27:25]=000, bit22=1,
            // bits[7:4]=1011/1101/1111 select LDRH/STRH (0xB), LDRSB (0xD), LDRSH (0xF).
            // bit24=P, bit23=U, bit21=W, bit20=L.  Offset = bits[11:8]*16 + bits[3:0]
            // (imm4H:imm4L, range 0x00-0xFF; bits[7:4] is a fixed 1011 marker, so
            // offsets >= 0x100 are not encodable -- keystone rejects them).
            // Step 06 bug: post-indexed (P=0) forms have bits[27:24]=0000 and were
            // previously gated inside the b27_24==1 block -> silently no-oped
            // (scroll.gba tilemap fill never stored).  Handled here instead.
            bool P = (w >> 24) & 1, U = (w >> 23) & 1, Wb = (w >> 21) & 1,
                 L = (w >> 20) & 1;
            uint32_t rnIdx = (w >> 16) & 0xF, rt = (w >> 12) & 0xF, rn = r[rnIdx];
            uint32_t offset = ((w >> 8) & 0xF) * 16u + (w & 0xF);
            uint32_t memAddr = P ? (U ? rn + offset : rn - offset) : rn;
            if (L) {
                uint32_t result;
                if (b7_4 == 0xB)      result = loadHalf(*bus, memAddr, addr);
                else if (b7_4 == 0xD) result = (uint32_t)(int32_t)(int8_t)bus->read8(memAddr, addr);
                else                  result = loadSHalf(*bus, memAddr, addr);
                if (rt == 15) next = result; else r[rt] = result;
            } else {
                if (b7_4 == 0xB) bus->write16(memAddr, (uint16_t)(r[rt] & 0xFFFF), addr);
            }
            if (!P) r[rnIdx] = U ? rn + offset : rn - offset;   // post: writeback
            else if (Wb) r[rnIdx] = memAddr;                     // pre: if W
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
                else               { loaded = loadWord(*bus, memAddr, addr);
                                     bus->write32(memAddr, r[rm], addr); }
                r[rd] = loaded; cost = 3;
            } else if (!((w >> 22) & 1) &&
                       (b7_4 == 0xB || b7_4 == 0xD || b7_4 == 0xF)) {
                // ---- halfword / signed single transfer, REGISTER offset ----
                // bits[27:24]=0001, bit22=0, bits[7:4]=1011/1101/1111.  ARMv4T
                // has NO shifted register offset for halfword forms (keystone
                // rejects `strh r0,[r1,r2,lsl #2]` in ARM mode): memAddr =
                // U ? Rn+Rm : Rn-Rm, U=bit23, L=bit20, Rm=[3:0].
                // Encoding-verified (keystone/capstone); not hardware-tested.
                // No collision with the dp fall-through below: register-form
                // operand2 has bit4==0, so bits[7:4] is always EVEN and can
                // never be 0xB/0xD/0xF.
                bool U = (w >> 23) & 1, L = (w >> 20) & 1;
                uint32_t rnIdx = (w >> 16) & 0xF, rt = (w >> 12) & 0xF;
                uint32_t rm = w & 0xF;
                uint32_t memAddr = U ? r[rnIdx] + r[rm] : r[rnIdx] - r[rm];
                if (L) {
                    uint32_t result;
                    if (b7_4 == 0xB)      result = loadHalf(*bus, memAddr, addr);
                    else if (b7_4 == 0xD) result = (uint32_t)(int32_t)(int8_t)bus->read8(memAddr, addr);
                    else                  result = loadSHalf(*bus, memAddr, addr);
                    if (rt == 15) next = result; else r[rt] = result;
                } else {
                    if (b7_4 == 0xB) bus->write16(memAddr, (uint16_t)(r[rt] & 0xFFFF), addr);
                }
                cost = 2;
            } else if (((w >> 24) & 0xF) == 0x1 && !((w >> 23) & 1) && !((w >> 21) & 1) &&
                       !((w >> 20) & 1) && ((w >> 16) & 0xF) == 0xF && ((w >> 4) & 0xFF) == 0) {
                // MRS Rd, cpsr  (0xE10F0000 | Rd; keystone-verified).  Strict pattern:
                // the old loose check (bits[19:16]==F && bits[7:4]==0) stole MOV-family
                // forms with Rn=15 (e.g. `mov r0, pc`-style encodings).  Note: the
                // encoding of `tst pc, r0` collides bit-identically (UNPREDICTABLE on
                // real ARM); MRS wins here.  spsr reads not modeled (Step 05).
                uint32_t rd = (w >> 12) & 0xF;
                // bit22=1 selects SPSR (of the current mode); else CPSR.
                if ((w >> 22) & 1) r[rd] = spsrBank[bankIdx(mode())];
                else               r[rd] = cpsr;
                cost = 1;
            } else if (((w >> 24) & 0xF) == 0x1 && !((w >> 23) & 1) && ((w >> 21) & 1) &&
                       !((w >> 20) & 1) && ((w >> 12) & 0xF) == 0xF && ((w >> 4) & 0xFF) == 0) {
                // MSR cpsr_fc, Rm  (keystone-verified: cpsr_c=0xE121F000,
                // cpsr=0xE129F000, spsr_c=0xE161F000; bit22=1 selects spsr).
                // The old loose check (Rd-field==F && bits[7:4]==0) stole
                // `movs pc, lr` (0xE1B0F00E) and `mov pc, r0` -- Step 05 bug:
                // exception returns never restored the CPSR.  spsr writes are
                // ignored (not modeled).  Field-mask approximation kept from Step 04.
                uint32_t rm = w & 0xF;
                // Field-specifier bits[19:16]: bit0=c control, bit1=x extension,
                // bit2=s status, bit3=f flags.  Correct ARMv4 CPSR masks:
                //   c -> CPSR[7:0], x -> CPSR[15:8], s -> CPSR[31:24], f -> CPSR[23:16].
                uint32_t maskField = (w >> 16) & 0xF;
                uint32_t mask = 0;
                if (maskField & 1) mask |= 0x000000FFu;   // c: control
                if (maskField & 2) mask |= 0x0000FF00u;   // x: extension
                if (maskField & 4) mask |= 0xFF000000u;   // s: status
                if (maskField & 8) mask |= 0x00FF0000u;   // f: flags
                uint32_t src = r[rm] & mask;
                if ((w >> 22) & 1) {
                    // MSR spsr_*: write the SPSR bank of the current mode.
                    uint32_t& sp = spsrBank[bankIdx(mode())];
                    sp = (sp & ~mask) | src;
                } else {
                    uint32_t next = (cpsr & ~mask) | src;
                    int newMode = next & 0x1F;
                    if (newMode != mode()) {
                        // MSR wrote mode bits (e.g. the handler's
                        // `msr cpsr_fc, #0x1f`): swap SP+LR banks exactly
                        // like switchMode() -- Step 14b fix.
                        int ob = bankIdx(mode()), nb = bankIdx(newMode);
                        spBank[ob] = r[13]; r14Bank[ob] = r[14];
                        cpsr = next;
                        r[13] = spBank[nb]; r[14] = r14Bank[nb];
                    } else {
                        cpsr = next;
                    }
                }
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
                if (rd == 15 && !flagsOnly) {
                    if (s && mode() != MODE_USR) restoreCpsrOnReturn();  // MOVS PC,lr
                    next = result;
                }
                cost = 1 + (s ? 1 : 0);
            }
        }
        else if (b27_24 == 0xF) {
            // ================= SWI / SVC (Step 05/06) =================
            // Software interrupt -> SVC exception. LR_svc = addr + 4.
            // ARM SWI = bits[27:24] 1111 (word 0xEFxxxxxx). The old 0xE gate
            // let EVERY SWI fall through into data processing and be silently
            // ignored -- fixed in Step 06 (root cause of the SpongeBob IRQ
            // storm: the audio driver's SVC #0x60000 = Div never computed).
            enterException(vectorBase + 0x08u, MODE_SVC, /*setI*/true, false, addr + 4);  // ARM7: SWI masks IRQ
            exceptionTaken = true;
            cost = 1;
            // Step 06: BIOS-less native SWI service. The SWI number is the
            // byte at [lr-2] == imm24 >> 16 (retail convention `swi #(n<<16)`;
            // cross-checked against emibios dispatcher.s + the retrointernals
            // gba-bios-reference SWI map). SWI #6 = Div -> compute it here;
            // the shim's 0x08 (movs pc,lr) then returns without disturbing
            // r0/r1/r3. Every other number is a no-op (full BIOS = Step 13).
            hleSwi((w >> 16) & 0xFF, addr);   // HLE BIOS (bios_hle.cpp)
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
            if (rd == 15 && !flagsOnly) {
                if (s && mode() != MODE_USR) restoreCpsrOnReturn();      // MOVS PC,lr
                next = result;
            }
            cost = 1 + (s ? 1 : 0);
        }
    }

    // PC writes ignore the low bits for the (possibly new) state: ARM
    // word-aligned, Thumb halfword-aligned (ARM7TDMI drops them on fetch).
    if (!exceptionTaken) r[15] = (next & (thumb ? ~1u : ~3u)) + 8;
    cycles += cost;
    return cost;
}

// ---------------- Thumb-mode interpreter (Step 05) -------------------------
// 16-bit ARMv4T Thumb only (the GBA has no Thumb-2). Encodings derived with
// keystone-engine 0.9.2 + capstone 5.0.7 and round-trip verified; keystone's
// default wide (Thumb-2) forms are NOT used. PC model: r[15] == addr + 8, so
// the real Thumb PC (addr + 4) is r[15] - 4.
uint32_t Cpu::stepThumb() {
    uint32_t addr = r[15] - 8;                     // address of this halfword
    uint32_t hw = bus->read16(addr, addr, false);  // fetch, trace-bypassed
    uint32_t next = addr + 2;
    uint32_t cost = 1;
    bool exceptionTaken = false;
    if (traceInstr) traceInstr(addr, hw, r, cpsr);

    const uint32_t pcBase = r[15] - 4;             // real Thumb PC = addr + 4
    auto ovfSub = [](uint32_t a, uint32_t b, uint32_t res) {
        return (((a ^ b) & 0x80000000u) != 0) && (((a ^ res) & 0x80000000u) != 0);
    };

    uint32_t op11 = hw >> 11;                      // bits[15:11]

    // ---- MOV imm8 (00100): flags unchanged ----
    if ((hw & 0xF800) == 0x2000) {
        r[(hw >> 8) & 7] = hw & 0xFF;
    }
    // ---- CMP imm8 (00101): Rn - imm8, flags ----
    else if ((hw & 0xF800) == 0x2800) {
        uint32_t rn = (hw >> 8) & 7, imm = hw & 0xFF;
        uint32_t a = r[rn], res = a - imm;
        setFlags((res >> 31) & 1, res == 0, a >= imm, ovfSub(a, imm, res));
    }
    // ---- ADD imm8 (00110): Rd + imm8, sets N/Z/C/V (ARM7TDMI ADDS) ----
    else if ((hw & 0xF800) == 0x3000) {
        uint32_t rd = (hw >> 8) & 7, imm = hw & 0xFF;
        uint32_t a = r[rd];
        uint64_t t = (uint64_t)a + imm;
        uint32_t res = (uint32_t)t;
        bool v = ((a & 0x80000000u) == 0) && ((res & 0x80000000u) != 0);
        setFlags((res >> 31) & 1, res == 0, (t >> 32) & 1, v);
        r[rd] = res;
    }
    // ---- SUB imm8 (00111): Rd - imm8, flags ----
    else if ((hw & 0xF800) == 0x3800) {
        uint32_t rd = (hw >> 8) & 7, imm = hw & 0xFF;
        uint32_t a = r[rd], res = a - imm;
        setFlags((res >> 31) & 1, res == 0, a >= imm, ovfSub(a, imm, res));
        r[rd] = res;
    }
    // ---- LSL/LSR/ASR imm5 (op11 = 00000/00001/00010) ----
    else if (op11 <= 2) {
        uint32_t type = op11, imm5 = (hw >> 6) & 0x1F, rn = (hw >> 3) & 7, rd = hw & 7;
        uint32_t val = r[rn];
        uint32_t carry;
        if (type == 0) {            // LSL
            if (imm5 == 0) { carry = flagC(); }
            else if (imm5 >= 32) { carry = 0; val = 0; }
            else { carry = (val >> (32 - imm5)) & 1; val <<= imm5; }
        } else if (type == 1) {     // LSR (imm5 == 0 encodes LSR #32)
            if (imm5 == 0) { carry = (val >> 31) & 1; val = 0; }
            else { carry = (val >> (imm5 - 1)) & 1; val >>= imm5; }
        } else {                    // ASR (imm5 == 0 encodes ASR #32)
            if (imm5 == 0) { carry = (val >> 31) & 1; val = (val & 0x80000000u) ? 0xFFFFFFFFu : 0; }
            else { carry = (val >> (imm5 - 1)) & 1; val = (uint32_t)((int32_t)val >> imm5); }
        }
        r[rd] = val;
        setFlags((val >> 31) & 1, val == 0, carry, flagV());
    }
    // ---- ADD/SUB (format 2, 00011 I op Rn/imm3 Rs Rd): Rd = Rs (+-) (Rn | imm3)
    //      0x1800 ADD reg, 0x1A00 SUB reg, 0x1C00 ADD imm3, 0x1E00 SUB imm3.
    //      Previously decoded as Rd = Rd +- Rm (wrong source field) and the
    //      imm3 forms -- incl. `adds rd, rs, #0`, the usual low-reg MOV -- fell
    //      through to the NOP fallback.
    else if (op11 == 0x03) {
        bool imm = (hw & 0x0400) != 0;             // bit10: immediate operand
        bool sub = (hw & 0x0200) != 0;             // bit9 selects SUB
        uint32_t f = (hw >> 6) & 7, rs = (hw >> 3) & 7, rdn = hw & 7;
        uint32_t a = r[rs], b = imm ? f : r[f], res; bool c, v;
        if (!sub) {
            uint64_t t = (uint64_t)a + b;
            res = (uint32_t)t; c = (t >> 32) & 1;
            v = (((a ^ b) & 0x80000000u) == 0) && (((a ^ res) & 0x80000000u) != 0);
        } else {
            res = a - b; c = (a >= b); v = ovfSub(a, b, res);
        }
        r[rdn] = res;
        setFlags((res >> 31) & 1, res == 0, c, v);
    }
    // ---- 0x4000-0x47FF group ----
    else if (op11 == 8) {
        if (hw < 0x4400) {
            // misc ops: Rdn = Rdn op Rm (op = bits[9:6]); all set flags.
            uint32_t op = (hw >> 6) & 0xF, rm = (hw >> 3) & 7, rdn = hw & 7;
            uint32_t a = r[rdn], b = r[rm], res = a;
            bool c = flagC(), v = flagV();          // logical/MUL leave C/V untouched
            switch (op) {
                case 0:  res = a & b; break;                       // AND (N/Z)
                case 1:  res = a ^ b; break;                       // EOR (N/Z)
                case 2: { uint32_t n = b & 0xFF;                   // LSL (by Rm)
                          if (n == 0) { res = a; }
                          else if (n == 32) { res = 0; c = a & 1; }
                          else if (n > 32) { res = 0; c = 0; }
                          else { c = (a >> (32 - n)) & 1; res = a << n; } break; }
                case 3: { uint32_t n = b & 0xFF;                   // LSR
                          if (n == 0) { res = a; }
                          else if (n == 32) { res = 0; c = (a >> 31) & 1; }
                          else if (n > 32) { res = 0; c = 0; }
                          else { c = (a >> (n - 1)) & 1; res = a >> n; } break; }
                case 4: { uint32_t n = b & 0xFF;                   // ASR
                          if (n == 0) { res = a; }
                          else if (n >= 32) { c = (a >> 31) & 1; res = (a & 0x80000000u) ? 0xFFFFFFFFu : 0; }
                          else { c = (a >> (n - 1)) & 1; res = (uint32_t)((int32_t)a >> n); } break; }
                case 5: { uint64_t t = (uint64_t)a + b + (c ? 1 : 0);  // ADC
                          res = (uint32_t)t; c = (t >> 32) & 1;
                          v = (((a ^ b) & 0x80000000u) == 0) && (((a ^ res) & 0x80000000u) != 0); break; }
                case 6: { uint32_t bb = b + (c ? 0u : 1u); uint64_t t = (uint64_t)a - bb;  // SBC
                          res = (uint32_t)t; c = ((uint64_t)a >= bb);
                          v = (((a ^ b) & 0x80000000u) != 0) && (((a ^ res) & 0x80000000u) != 0); break; }
                case 7: { uint32_t n8 = b & 0xFF, n = b & 31;     // ROR
                          if (n8 == 0) { res = a; }                    // C unchanged
                          else if (n == 0) { res = a; c = (a >> 31) & 1; }
                          else { c = (a >> (n - 1)) & 1; res = (a >> n) | (a << (32 - n)); } break; }
                case 8:  res = a & b; break;                       // TST (flags-only)
                case 9:  res = 0u - b; c = (0u >= b); v = ovfSub(0u, b, res); break;  // NEG/RSB
                case 10: res = a - b; c = (a >= b); v = ovfSub(a, b, res); break;     // CMP (flags-only)
                case 11: { uint64_t t = (uint64_t)a + b; res = (uint32_t)t;  // CMN
                           c = (t >> 32) & 1; v = (((a ^ b) & 0x80000000u) == 0) && (((a ^ res) & 0x80000000u) != 0); break; }
                case 12: res = a | b; break;                       // ORR (N/Z)
                case 13: res = a * b; break;                       // MUL (N/Z only)
                case 14: res = a & ~b; break;                      // BIC (N/Z)
                case 15: res = ~b; break;                          // MVN (N/Z)
            }
            bool flagOnly = (op == 8 || op == 10 || op == 11);
            if (!flagOnly) r[rdn] = res;
            setFlags((res >> 31) & 1, res == 0, c, v);
        }
        else if ((hw >> 8) >= 0x44 && (hw >> 8) <= 0x46) {
            // Hi-register ops (format 5): 0x44 ADD, 0x45 CMP, 0x46 MOV.
            // Rd = H1:Rd[2:0] (bit7), Rm = H2:Rm[2:0] (bits 6:3). Reading R15
            // yields the Thumb PC (addr+4); writing R15 branches (bit 0 cleared,
            // no state change). 0x45 used to be executed as ADD (register
            // clobber, no flags) and MOV ignored H1 (`mov pc,lr` wrote R7).
            uint32_t sub = (hw >> 8) & 3;
            uint32_t rm = (hw >> 3) & 0xF, rd = ((hw >> 4) & 8) | (hw & 7);
            uint32_t a = (rd == 15) ? pcBase : r[rd];
            uint32_t b = (rm == 15) ? pcBase : r[rm];
            if (sub == 1) {                                    // CMP Rd, Rm
                uint32_t res = a - b;
                setFlags((res >> 31) & 1, res == 0, a >= b, ovfSub(a, b, res));
            } else {
                uint32_t res = (sub == 0) ? a + b : b;         // ADD / MOV
                if (rd == 15) { next = res & ~1u; cost = 2; }
                else r[rd] = res;
            }
        }
        else if ((hw >> 8) == 0x47 && !((hw >> 7) & 1)) {
            // BX: switch instruction set; T = Rm bit0. `bx pc` reads addr+4.
            uint32_t rm = (hw >> 3) & 0xF;
            uint32_t rmv = (rm == 15) ? pcBase : r[rm];
            thumb = (rmv & 1) != 0;
            next = thumb ? (rmv & ~1u) : (rmv & ~3u);
            cost = 2;
        }
        else if ((hw >> 8) == 0x47 && ((hw >> 7) & 1)) {
            // BLX (register): link (LR = (addr+2)|1, Thumb return) + switch
            uint32_t rm = (hw >> 3) & 0xF;
            uint32_t rmv = (rm == 15) ? pcBase : r[rm];  // read before LR write
            r[14] = (addr + 2) | 1u;
            thumb = (rmv & 1) != 0;
            next = thumb ? (rmv & ~1u) : (rmv & ~3u);
            cost = 2;
        }
        else {
            cost = 1;   // undefined within 0x4000-0x47FF -> NOP
        }
    }
    // ---- LDR literal (PC-relative) (01001): Rt = [PC&~3 + imm8*4] ----
    else if ((hw & 0xF800) == 0x4800) {
        uint32_t rt = (hw >> 8) & 7, imm8 = hw & 0xFF;
        uint32_t base = (pcBase & ~3u) + imm8 * 4u;
        r[rt] = bus->read32(base, addr, true);
    }
    // ---- LDR/STR [Rn, Rm] (0101x) ----
    else if (op11 == 0xA || op11 == 0xB) {
        uint32_t rm = (hw >> 6) & 7, rn = (hw >> 3) & 7, rt = hw & 7;
        uint32_t base = r[rn] + r[rm];
        uint32_t op = (hw >> 9) & 7;       // bits[11:9] select the transfer
        switch (op) {
            case 0: bus->write32(base, r[rt], addr); break;                         // 0x5000 STR
            case 1: bus->write16(base, (uint16_t)(r[rt] & 0xFFFF), addr); break;    // 0x5200 STRH
            case 2: bus->write8(base, (uint8_t)(r[rt] & 0xFF), addr); break;        // 0x5400 STRB
            case 3: { int8_t sb = (int8_t)bus->read8(base, addr);                    // 0x5600 LDRSB
                      r[rt] = (uint32_t)(int32_t)sb; } break;
            case 4: r[rt] = loadWord(*bus, base, addr); break;                       // 0x5800 LDR
            case 5: r[rt] = loadHalf(*bus, base, addr); break;                       // 0x5A00 LDRH
            case 6: r[rt] = bus->read8(base, addr); break;                           // 0x5C00 LDRB
            case 7: r[rt] = loadSHalf(*bus, base, addr); break;                      // 0x5E00 LDRSH
        }
        cost = 2;
    }
    // ---- LDR/STR [Rn, #imm5*size] (op11 12..17; kind=op11>>1: 6 word,7 byte,8 half)
    //      offset scale = access size (word *4, byte *1, half *2); bytes and
    //      halfwords were previously scaled *4.
    else if (op11 >= 0xC && op11 <= 0x11) {
        uint32_t imm5 = (hw >> 6) & 0x1F, rn = (hw >> 3) & 7, rt = hw & 7;
        uint32_t kind = op11 >> 1;            // 6=word, 7=byte, 8=half
        uint32_t scale = (kind == 6) ? 4u : (kind == 7) ? 1u : 2u;
        uint32_t base = r[rn] + imm5 * scale;
        bool isLoad = (op11 & 1) != 0;
        if (!isLoad) {
            if (kind == 7)     bus->write8(base, (uint8_t)(r[rt] & 0xFF), addr);
            else if (kind == 8)bus->write16(base, (uint16_t)(r[rt] & 0xFFFF), addr);
            else               bus->write32(base, r[rt], addr);
        } else {
            uint32_t val;
            if (kind == 7)     val = bus->read8(base, addr);
            else if (kind == 8)val = loadHalf(*bus, base, addr);
            else               val = loadWord(*bus, base, addr);
            r[rt] = val;
        }
        cost = 2;
    }
    // ---- ADD Rd, PC/SP, #imm8*4 (format 12: 10100 PC / 10101 SP) ----
    //      (was missing: fell through to the NOP fallback)
    else if (op11 == 0x14 || op11 == 0x15) {
        uint32_t rd = (hw >> 8) & 7, imm8 = hw & 0xFF;
        uint32_t base = (op11 == 0x15) ? r[13] : (pcBase & ~3u);
        r[rd] = base + imm8 * 4u;
    }
    // ---- LDR/STR [SP, #imm8*4] (10010/10011) ----
    else if ((hw & 0xF800) == 0x9000 || (hw & 0xF800) == 0x9800) {
        uint32_t rt = (hw >> 8) & 7, imm8 = hw & 0xFF;
        uint32_t base = r[13] + imm8 * 4u;
        bool isLoad = (hw & 0x0800) != 0;
        if (isLoad) r[rt] = loadWord(*bus, base, addr);
        else        bus->write32(base, r[rt], addr);
        cost = 2;
    }
    // ---- ADD/SUB SP (0xB0xx) + PUSH (0xB4xx/0xB5xx) ----
    else if (op11 == 0x16) {   // 0xB000-0xB7FF
        uint32_t hi = (hw >> 8) & 0xFF;
        if (hi == 0xB0) {      // ADD SP (bit7=0) / SUB SP (bit7=1)
            bool sub = (hw >> 7) & 1;
            uint32_t imm7 = hw & 0x7F;
            r[13] = sub ? (r[13] - imm7 * 4u) : (r[13] + imm7 * 4u);
        } else if (hi == 0xB4 || hi == 0xB5) {   // PUSH {Rlist[, lr]}
            uint32_t M = (hw >> 8) & 1, Rlist = hw & 0xFF;
            int n = 0; for (uint32_t m = Rlist; m; m >>= 1) n += (m & 1);
            n += M ? 1 : 0;
            uint32_t sp = r[13] - 4u * (uint32_t)n;
            uint32_t cur = sp;
            for (uint32_t reg = 0; reg < 8; reg++)
                if (Rlist & (1u << reg)) { bus->write32(cur, r[reg], addr); cur += 4; }
            if (M) { bus->write32(cur, r[14], addr); cur += 4; }
            r[13] = sp;
            cost = 1 + (uint32_t)n;
        } else { cost = 1; }  // undefined -> NOP
    }
    // ---- POP (0xBCxx no pc / 0xBDev with pc): bit8 selects PC ----
    else if (op11 == 0x17) {   // 0xB800-0xBFFF
        uint32_t hi = (hw >> 8) & 0xFF;
        if (hi != 0xBC && hi != 0xBD) { cost = 1; }   // undefined -> NOP
        else {
            uint32_t P = (hw >> 8) & 1, Rlist = hw & 0xFF;
            int n = 0; for (uint32_t m = Rlist; m; m >>= 1) n += (m & 1);
            uint32_t sp = r[13];
            uint32_t cur = sp, pcVal = 0; bool pcIn = false;
            for (uint32_t reg = 0; reg < 8; reg++)
                if (Rlist & (1u << reg)) { uint32_t v = bus->read32(cur, addr, true); r[reg] = v; cur += 4; }
            if (P) { pcVal = bus->read32(cur, addr, true); cur += 4; pcIn = true; }
            r[13] = sp + 4u * (uint32_t)(n + (P ? 1 : 0));
            // ARMv4T POP {pc} does not interwork: stay Thumb, clear bit 0
            // (LR pushed by BL now carries bit 0).
            if (pcIn) { next = pcVal & ~1u; cost = 1 + (uint32_t)(n + 1); }
            else cost = 1 + (uint32_t)n;
        }
    }
    // ---- STMIA (11000) / LDMIA (11001) ----
    else if (op11 == 0x18 || op11 == 0x19) {
        bool load = (op11 == 0x19);
        uint32_t rn = (hw >> 8) & 0x7, Rlist = hw & 0xFF;
        uint32_t cur = r[rn];
        int n = 0; for (uint32_t m = Rlist; m; m >>= 1) n += (m & 1);
        uint32_t pcVal = 0; bool pcIn = false;
        for (uint32_t reg = 0; reg < 8; reg++)
            if (Rlist & (1u << reg)) {
                if (load) { uint32_t v = bus->read32(cur, addr, true); r[reg] = v; }
                else      { bus->write32(cur, r[reg], addr); }
                cur += 4;
            }
        // ARM7TDMI: LDMIA with Rn in the list keeps the loaded value (no writeback)
        if (!(load && (Rlist & (1u << rn)))) r[rn] = cur;
        cost = 1 + (uint32_t)n;
        (void)pcVal; (void)pcIn;
    }
    // ---- B<cond> / UDF / SWI (1101x) ----
    else if ((hw >> 12) == 0xD) {
        uint32_t cond = (hw >> 8) & 0xF, imm8 = hw & 0xFF;
        if (cond == 0xF) {        // SWI / SVC (Thumb: 1101 1111 imm8)
            enterException(vectorBase + 0x08u, MODE_SVC, /*setI*/true, false, addr + 2);  // ARM7: SWI masks IRQ
            exceptionTaken = true;
            cost = 1;
            // Step 06: Thumb SWI number = imm8 (bits[7:0]). SWI #6 = Div.
            hleSwi(imm8, addr);               // HLE BIOS (bios_hle.cpp)
        } else if (cond == 0xE) { // UDF (permanently undefined) -- treat as NOP
            cost = 1;
        } else if (condHolds(cond)) {
            int32_t off = (int32_t)((int8_t)imm8) * 2;   // imm8 sign-extended *2
            next = pcBase + (uint32_t)off;
            cost = 2;
        } else {
            cost = 1;
        }
    }
    // ---- B (unconditional) (11100): imm11 sign-extended, *2 ----
    else if (op11 == 0x1C) {      // 0xE000-0xE7FF
        uint32_t imm11 = hw & 0x7FF;
        int32_t imm11s = (imm11 & 0x400) ? ((int32_t)imm11 - 0x800) : (int32_t)imm11;
        next = pcBase + (uint32_t)(imm11s << 1);
        cost = 2;
    }
    // ---- BL / BLX-immediate (32-bit, hw1 prefix 11110 = 0xF000..0xF7FF) ----
    // Encodings verified against keystone 0.9.2 + capstone 5.0.7 (2 BL and
    // 2 BLX samples, forward and backward, all matched):
    //   hw1:        11110 S imm10            S = bit10, imm10 = bits[9:0]
    //   hw2 (BL):   11111 J1 J2 imm11        hw2 (BLX): 11101 J1 J2 imm11
    //               J1 = bit10, J2 = bit9, imm11 = bits[8:0]
    //   offset = SignExtend22(imm10<<12 | J1<<11 | J2<<10 | imm11<<1)
    //   target = (hw1addr + 4) + offset;   LR = hw1addr + 4 (next halfword).
    // BL stays in Thumb; BLX switches to ARM. J1/J2 are used as-is (the ~S
    // convention is an assembler-side invariant, not a decode requirement).
    else if (op11 == 0x1E) {
        uint32_t hw2 = bus->read16(addr + 2, addr, false);   // trace-bypassed
        // ARMv4T (ARM7TDMI) form: hw1 = 11110 offHi[10:0], hw2 = 1x111 offLo[10:0];
        // offset = SignExtend23(offHi<<12 | offLo<<1) -> +/-4 MB. The sign is
        // hw1 bit 10 (raw bit 22): sign-extending from bit 21 broke calls
        // farther than 2 MB in 8 MB ROMs.
        uint32_t raw = ((uint32_t)(hw & 0x7FF) << 12) | ((hw2 & 0x7FF) << 1);
        int32_t off = (raw & 0x400000u) ? (int32_t)(raw | 0xFF800000u) : (int32_t)raw;
        uint32_t target = (addr + 4) + (uint32_t)off;
        // LR = return address | 1 (Thumb): ARM7TDMI sets bit 0 so a callee
        // returning via `bx lr` stays in Thumb state. Without it, every
        // `bx lr`/`pop {r1}; bx r1` return switched to ARM inside Thumb code.
        r[14] = (addr + 4) | 1u;
        if ((hw2 & 0xF800) == 0xF800) {                      // BL (11111): Thumb
            next = target;
        } else if ((hw2 & 0xF800) == 0xE800) {               // BLX (11101): ARM
            thumb = false;
            next = target & ~3u;
        } else {                                             // unknown pair: skip
            next = addr + 4;
        }
        cost = 2;
    }
    // ---- fallback: unknown -> NOP ----
    else {
        cost = 1;
    }

    // PC writes ignore the low bits for the (possibly new) state: ARM
    // word-aligned, Thumb halfword-aligned (ARM7TDMI drops them on fetch).
    if (!exceptionTaken) r[15] = (next & (thumb ? ~1u : ~3u)) + 8;
    cycles += cost;
    return cost;
}

} // namespace gba
