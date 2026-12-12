// Step 05 -- Thumb-mode + Exceptions acceptance harness (headless).
//
// Part 1 runs every case in the generated table (tests/asm/cpu_thumb_cases.inc,
// produced by tests/asm/gen_cpu_thumb_tests.py from manual ARMv4T encodings +
// capstone round-trip). Part 2 adds three hand-coded sections that need
// multi-instruction / multi-mode control flow the flat table can't express:
//   hand_bx  : ARM --BX--> Thumb --BX--> ARM interworking.
//   hand_svc : Thumb SWI -> SVC exception -> ARM handler -> MOVS PC,LR return.
//   hand_irq : IE/IF + IME + EI-delay -> IRQ dispatch -> handler -> return.
//   hand_ei_irq: ei() delay -- a pending IRQ must wait for the NEXT boundary.
// Deterministic stdout + FNV-1a checksum => golden-comparable via
// scripts/run-tests.sh (tests/golden/cpu_thumb.txt). NOTHING here is verified
// against real ARM hardware -- flagged for Step 13 (see WORKSTATE.md).
#include "core/cpu.hpp"
#include "core/bus.hpp"
#include "asm/cpu_thumb_cases.inc"
#include <cstdio>
#include <cstring>
#include <cstdint>
#include <cstdlib>
#include <functional>

using namespace gba;
using namespace gba::test;

static const uint32_t EWRAM_BASE = 0x02000000u;   // bus routes this to ewram_
static const char* g_trace_case = "";

static uint64_t fnv1a(uint64_t h, const void* data, size_t n) {
    const uint8_t* p = static_cast<const uint8_t*>(data);
    for (size_t i = 0; i < n; i++) { h ^= p[i]; h *= 0x100000001b3ULL; }
    return h;
}

// assert kinds (match gen_cpu_thumb_tests.py / cpu_arm_test.cpp)
enum { A_REG, A_N, A_Z, A_C, A_V, A_MEM32, A_MEM8, A_MEM16 };

static bool evalAssert(Cpu& cpu, Bus& bus, uint32_t kind, uint32_t idx,
                       uint32_t val, uint32_t& got) {
    switch (kind) {
        case A_REG:  got = cpu.r[idx];          return got == val;
        case A_N:    got = cpu.flagN() ? 1 : 0; return got == val;
        case A_Z:    got = cpu.flagZ() ? 1 : 0; return got == val;
        case A_C:    got = cpu.flagC() ? 1 : 0; return got == val;
        case A_V:    got = cpu.flagV() ? 1 : 0; return got == val;
        case A_MEM32:got = bus.read32(idx, 0, false); return got == val;
        case A_MEM8: got = bus.read8(idx, 0);   return got == val;
        case A_MEM16:got = bus.read16(idx, 0);  return got == val;
    }
    return false;
}

int main() {
    Bus bus;
    Cpu cpu;
    cpu.bus = &bus;

    int totalPass = 0, totalFail = 0, assertFails = 0;
    uint64_t checksum = 0xcbf29ce484222325ULL;

    // ================= Part 1: generated table =================
    for (int c = 0; c < g_num_cpu_thumb_cases; c++) {
        const CpuThumbCase& k = g_cpu_thumb_cases[c];

        std::memset(bus.ewram(), 0, 0x40000);
        for (uint32_t i = 0; i < k.progLen; i++)
            bus.write16(EWRAM_BASE + 2u * i, k.prog[i], 0);
        for (uint32_t i = 0; i < k.npreset; i++)
            bus.write32(k.preset[i].addr, k.preset[i].val, 0);

        cpu.reset(EWRAM_BASE);                  // r[15]=EWRAM_BASE+8, SVC, regs 0
        for (int i = 0; i < 15; i++) cpu.r[i] = k.initR[i];   // r[15] untouched
        cpu.cpsr = k.initCpsr;
        cpu.thumb = k.thumb;
        g_trace_case = k.name;
        if (std::getenv("CPU_TRACE")) {
            cpu.traceInstr = [](uint32_t pc, uint32_t raw, const uint32_t* r, uint32_t) {
                std::printf("    [%s] pc=%08x hw=%04x r0=%08x r1=%08x r2=%08x r13=%08x r14=%08x r15=%08x\n",
                            g_trace_case, pc, raw, r[0], r[1], r[2], r[13], r[14], r[15]);
            };
        }

        // Step exactly the program's halfwords: the table cases are straight-line,
        // and running the zero padding after the program would clobber flags
        // (padding 0x0000 = LSL Rd,Rs,#0 -> setFlags(N=0,Z=0)), breaking flag asserts.
        for (uint32_t s = 0; s < k.progLen; s++) cpu.step();
        cpu.traceInstr = nullptr;

        int nOK = 0;
        for (uint32_t a = 0; a < k.na; a++) {
            const TAssert& as = k.asserts[a];
            uint32_t got = 0;
            bool ok = evalAssert(cpu, bus, as.kind, as.idx, as.val, got);
            if (ok) nOK++; else assertFails++;
            checksum = fnv1a(checksum, &as.kind, sizeof(as.kind));
            checksum = fnv1a(checksum, &got, sizeof(got));
            checksum = fnv1a(checksum, &ok, sizeof(ok));
        }
        checksum = fnv1a(checksum, k.name, std::strlen(k.name));
        checksum = fnv1a(checksum, &nOK, sizeof(nOK));

        bool casePass = (nOK == (int)k.na);
        if (casePass) totalPass++; else totalFail++;
        std::printf("[cpu-thumb] %-22s %s  (%d/%d asserts)\n",
                    k.name, casePass ? "PASS" : "FAIL", nOK, (int)k.na);
    }

    // ================= Part 2: hand-coded sections =================
    // Each section: fresh EWRAM + Cpu, install code, run, assert. A single
    // PASS/FAIL line + detail is folded into the checksum.
    auto handRun = [&](const char* name, std::function<void(Cpu&, Bus&)> setup,
                       std::function<bool(Cpu&, Bus&, uint32_t&)> check) {
        std::memset(bus.ewram(), 0, 0x40000);
        cpu.reset(EWRAM_BASE);
        setup(cpu, bus);
        g_trace_case = name;   // traceInstr is a raw fn-pointer (gba_core stays dep-free),
        if (std::getenv("CPU_TRACE")) {   // so the hook must be non-capturing like Part 1's
            cpu.traceInstr = [](uint32_t pc, uint32_t raw, const uint32_t* r, uint32_t) {
                std::printf("    [%s] pc=%08x raw=%08x r0=%08x r1=%08x r2=%08x r3=%08x "
                            "r13=%08x r14=%08x r15=%08x\n",
                            g_trace_case, pc, raw, r[0], r[1], r[2], r[3], r[13], r[14], r[15]);
            };
        }
        uint32_t detail = 0;
        bool ok = check(cpu, bus, detail);
        cpu.traceInstr = nullptr;
        checksum = fnv1a(checksum, name, std::strlen(name));
        checksum = fnv1a(checksum, &ok, sizeof(ok));
        checksum = fnv1a(checksum, &detail, sizeof(detail));
        if (ok) totalPass++; else { totalFail++; assertFails++; }
        std::printf("[cpu-thumb] %-22s %s  (detail=%08x)\n",
                    name, ok ? "PASS" : "FAIL", detail);
    };

    // ---- hand_bx: ARM --BX--> Thumb --BX--> ARM ----
    handRun("hand_bx",
        [&](Cpu& cpu, Bus& bus) {
            const uint32_t THUMB = EWRAM_BASE + 0x100;
            const uint32_t ARM_AFTER = EWRAM_BASE + 0x200;
            bus.write32(EWRAM_BASE,        0xE12FFF10u, 0);   // ARM: bx r0
            bus.write16(THUMB,             0x2142,      0);   // Thumb: movs r1,#0x42
            bus.write16(THUMB + 2,         0x4710,      0);   // Thumb: bx r2
            bus.write32(ARM_AFTER,         0xE3A03077u, 0);   // ARM: mov r3,#0x77
            cpu.r[0] = THUMB | 1;            // T bit set -> BX into Thumb
            cpu.r[2] = ARM_AFTER;            // T bit clear -> BX back into ARM
            cpu.thumb = false;               // start in ARM
        },
        [&](Cpu& cpu, Bus&, uint32_t& detail) {
            for (int i = 0; i < 6; i++) cpu.step();
            bool ok = (cpu.r[1] == 0x42) && (cpu.r[3] == 0x77) && !cpu.thumb;
            detail = (cpu.r[1] << 24) | (cpu.r[3] & 0xFFFFFF) | (cpu.thumb ? 0x100 : 0);
            return ok;
        });

    // ---- hand_svc: Thumb SWI -> SVC -> ARM handler -> MOVS PC,LR ----
    handRun("hand_svc",
        [&](Cpu& cpu, Bus& bus) {
            const uint32_t VEC = EWRAM_BASE + 0x8000;
            bus.write16(EWRAM_BASE,     0xDF12,     0);   // Thumb: swi #0x12
            bus.write16(EWRAM_BASE + 2, 0x2099,     0);   // Thumb: movs r0,#0x99
            bus.write32(VEC + 0x08,     0xE3A07053u, 0);  // SVC handler: mov r7,#0x53
            bus.write32(VEC + 0x0C,     0xE1B0F00Eu, 0);  //            movs pc,lr
            cpu.vectorBase = VEC;
            cpu.cpsr = 0x10;                  // USER mode so SWI switches to SVC
            cpu.thumb = true;                 // main code is Thumb
        },
        [&](Cpu& cpu, Bus&, uint32_t& detail) {
            for (int i = 0; i < 8; i++) cpu.step();
            bool ok = (cpu.r[7] == 0x53) && (cpu.r[0] == 0x99) &&
                       cpu.thumb && (cpu.mode() == Cpu::MODE_USR);
            detail = (cpu.r[7] << 24) | (cpu.r[0] & 0xFFFFFF) |
                     (cpu.thumb ? 0x100 : 0) | ((cpu.mode() == Cpu::MODE_USR) ? 0x200 : 0);
            return ok;
        });

    // ---- hand_irq: IE/IF + IME -> IRQ dispatch -> handler -> return ----
    handRun("hand_irq",
        [&](Cpu& cpu, Bus& bus) {
            const uint32_t VEC = EWRAM_BASE + 0x8000;
            bus.write16(EWRAM_BASE, 0x2011, 0);            // Thumb: movs r0,#0x11
            bus.write32(VEC + 0x18, 0xE3A060EEu, 0);      // IRQ handler: mov r6,#0xEE
            bus.write32(VEC + 0x1C, 0xE25EF000u, 0);      //            subs pc,lr,#0 (keystone-verified;
                                                   // 0xE25EE000 would be subs LR,LR,#0 -- no branch!)
            cpu.vectorBase = VEC;
            cpu.cpsr = 0x10;                  // USER, I clear (unmasked)
            cpu.thumb = true;                 // main code is Thumb
            // Step 06: IME is the MMIO register 0x04000208 -- enable it via
            // the register (step()'s per-boundary sync reads it from there);
            // writing the cpu.ime member directly would be wiped by the sync.
            bus.write16(0x04000208u, 1, 0);   // master enable on
            bus.write16(0x04000200u, 0x0001, 0);   // IE  = timer0
            bus.raiseIrq(0x0001);                  // IF  = timer0 pending (device hook:
                                                   // a plain write16 would be W1C-cleared)
        },
        [&](Cpu& cpu, Bus&, uint32_t& detail) {
            // Step 1: IRQ taken at the boundary (main instruction not executed).
            cpu.step();
            bool enteredIRQ = (cpu.mode() == Cpu::MODE_IRQ) && (cpu.cpsr & 0x80u);
            // Acknowledge: clear the IF bit (write-1-to-clear), then run handler.
            bus.write16(0x04000202u, 0x0001, 0);   // ack IF via captured bus
            cpu.step();      // handler[0]: mov r6,#0xEE
            cpu.step();      // handler[1]: subs pc,lr,#0 -> restore + return
            bool retOK = (cpu.r[6] == 0xEE) && (cpu.mode() == Cpu::MODE_USR) &&
                         cpu.thumb && !(cpu.cpsr & 0x80u);
            bool ok = enteredIRQ && retOK;
            detail = (cpu.r[6] << 24) | (enteredIRQ ? 0x100 : 0) |
                     (retOK ? 0x200 : 0) | (cpu.mode() & 0xFF);
            return ok;
        });

    // ---- hand_ei_irq: ei() delay -- pending IRQ waits for the NEXT boundary ----
    // step() order: pollIrq() runs BEFORE the eiPending->ime raise, so an IRQ
    // pending across the ei() boundary must NOT fire there (gboy EI-delay
    // lesson); it fires at the following boundary. detail bits: 1=no-early,
    // 2=entered-IRQ, 4=restored.
    handRun("hand_ei_irq",
        [&](Cpu& cpu, Bus& bus) {
            const uint32_t VEC = EWRAM_BASE + 0x8000;
            bus.write16(EWRAM_BASE, 0x2011, 0);            // Thumb: movs r0,#0x11
            bus.write32(VEC + 0x18, 0xE25EF000u, 0);      // IRQ handler: subs pc,lr,#0
            cpu.vectorBase = VEC;
            cpu.cpsr = 0x10;                  // USER, I clear (unmasked)
            cpu.thumb = true;                 // main code is Thumb
            cpu.di();                        // belt-and-braces: ime=false
            cpu.ei();                        // ei() schedules the raise
            bus.write16(0x04000200u, 0x0001, 0);   // IE  = timer0
            bus.raiseIrq(0x0001);                  // IF  = timer0 pending
        },
        [&](Cpu& cpu, Bus& bus, uint32_t& detail) {
            // Boundary 1: pollIrq sees ime==false -> NO irq (EI delay); the
            // raise lands after the check, then the main instruction runs.
            cpu.step();
            bool noEarlyIRQ = (cpu.mode() == Cpu::MODE_USR) && (cpu.r[0] == 0x11);
            // Boundary 2: ime==true now -> IRQ fires.
            cpu.step();
            bool enteredIRQ = (cpu.mode() == Cpu::MODE_IRQ) && (cpu.cpsr & 0x80u);
            bus.write16(0x04000202u, 0x0001, 0);   // ack IF (write-1-to-clear)
            cpu.step();      // handler: subs pc,lr,#0 -> restore CPSR + return
            bool retOK = (cpu.mode() == Cpu::MODE_USR) && cpu.thumb && !(cpu.cpsr & 0x80u);
            bool ok = noEarlyIRQ && enteredIRQ && retOK;
            detail = (noEarlyIRQ ? 1 : 0) | (enteredIRQ ? 2 : 0) | (retOK ? 4 : 0);
            return ok;
        });

    // ---- hand_svc_div_arm: ARM SWI #6 (Div) -> native quotient/remainder ----
    // Retail `swi #(n<<16)`: word 0xEF060000 = Div (number byte at [lr-2]).
    // r0=65536, r1=126 -> r0=520, r1=16, r3=520. The SVC handler at VEC+0x08
    // is movs pc,lr (no-op); the native service in the CPU computes the result
    // at trap time, so r0/r1/r3 survive the return. This is the exact call
    // SpongeBob's IWRAM audio driver makes during ring init.
    handRun("hand_svc_div_arm",
        [&](Cpu& cpu, Bus& bus) {
            const uint32_t VEC = EWRAM_BASE + 0x8000;
            bus.write32(EWRAM_BASE,     0xEF060000u, 0);  // ARM: swi #0x60000 (Div)
            bus.write32(EWRAM_BASE + 4, 0xE1A00000u, 0);  // ARM: nop (sentinel)
            bus.write32(VEC + 0x08,     0xE1B0F00Eu, 0);  // SVC handler: movs pc,lr
            cpu.vectorBase = VEC;
            cpu.cpsr = 0x10;                  // USER mode so SWI switches to SVC
            cpu.thumb = false;                // main code is ARM
            cpu.r[0] = 65536;
            cpu.r[1] = 126;
        },
        [&](Cpu& cpu, Bus&, uint32_t& detail) {
            for (int i = 0; i < 6; i++) cpu.step();
            bool ok = (cpu.r[0] == 520) && (cpu.r[1] == 16) && (cpu.r[3] == 520) &&
                       (cpu.mode() == Cpu::MODE_USR);
            detail = (cpu.r[0] & 0xFFFF) | ((cpu.r[1] & 0xFF) << 16) |
                     ((cpu.r[3] == 520) ? 0x10000 : 0) |
                     ((cpu.mode() == Cpu::MODE_USR) ? 0x20000 : 0);
            return ok;
        });

    // ---- hand_svc_div_thumb: Thumb SWI #6 (Div) -> same native result ----
    // Thumb `swi #6` = 0xDF06 (capstone-verified); number = imm8.
    // -7 / 2 = -3 (truncate toward zero), rem = -1 (sign of dividend), |q| = 3.
    handRun("hand_svc_div_thumb",
        [&](Cpu& cpu, Bus& bus) {
            const uint32_t VEC = EWRAM_BASE + 0x8000;
            bus.write16(EWRAM_BASE,     0xDF06, 0);   // Thumb: swi #6 (Div)
            bus.write16(EWRAM_BASE + 2, 0x2277, 0);   // Thumb: movs r2,#0x77 (sentinel)
            bus.write32(VEC + 0x08,     0xE1B0F00Eu, 0);  // SVC handler: movs pc,lr
            cpu.vectorBase = VEC;
            cpu.cpsr = 0x10;                  // USER
            cpu.thumb = true;                 // main code is Thumb
            cpu.r[0] = (uint32_t)(int32_t)-7;
            cpu.r[1] = 2;
        },
        [&](Cpu& cpu, Bus&, uint32_t& detail) {
            for (int i = 0; i < 4; i++) cpu.step();
            bool ok = (cpu.r[0] == (uint32_t)(int32_t)-3) &&
                       (cpu.r[1] == (uint32_t)(int32_t)-1) &&
                       (cpu.r[3] == 3) && (cpu.r[2] == 0x77) &&
                       cpu.thumb && (cpu.mode() == Cpu::MODE_USR);
            detail = (cpu.r[0] & 0xFFFFFF) | ((cpu.r[3] & 0xF) << 24) |
                     (cpu.thumb ? 0x100 : 0) |
                     ((cpu.mode() == Cpu::MODE_USR) ? 0x200 : 0);
            return ok;
        });

    // ---- hand_svc_noop: an unassigned SWI is a no-op (registers survive) --
    // ARM swi #0x2F0000 (number 0x2F, no BIOS function) -> the HLE side does
    // nothing; r0/r1 are unchanged and execution returns cleanly. (SWI 5 used
    // to serve here, but it is VBlankIntrWait and now really waits.)
    handRun("hand_svc_noop",
        [&](Cpu& cpu, Bus& bus) {
            const uint32_t VEC = EWRAM_BASE + 0x8000;
            bus.write32(EWRAM_BASE,     0xEF2F0000u, 0);  // ARM: swi #0x2F0000
            bus.write32(EWRAM_BASE + 4, 0xE3A03077u, 0);  // ARM: mov r3,#0x77
            bus.write32(VEC + 0x08,     0xE1B0F00Eu, 0);  // SVC handler: movs pc,lr
            cpu.vectorBase = VEC;
            cpu.cpsr = 0x10;
            cpu.thumb = false;
            cpu.r[0] = 0x1234;
            cpu.r[1] = 0x5678;
        },
        [&](Cpu& cpu, Bus&, uint32_t& detail) {
            for (int i = 0; i < 5; i++) cpu.step();
            bool ok = (cpu.r[0] == 0x1234) && (cpu.r[1] == 0x5678) &&
                       (cpu.r[3] == 0x77) && (cpu.mode() == Cpu::MODE_USR);
            detail = (cpu.r[0] & 0xFFFF) | ((cpu.r[3] & 0xFF) << 16) |
                     ((cpu.mode() == Cpu::MODE_USR) ? 0x1000000 : 0);
            return ok;
        });

    std::printf("[cpu-thumb] TOTAL %d/%d cases passed, %d assert failures\n",
                totalPass, g_num_cpu_thumb_cases + 7, assertFails);
    std::printf("[cpu-thumb] CHECKSUM %016llx\n", (unsigned long long)checksum);
    return (totalFail == 0 && assertFails == 0) ? 0 : 1;
}
