// Step 04 -- ARM-mode CPU acceptance harness (headless).
//
// Runs every case in the generated table (tests/asm/cpu_cases.inc, produced by
// tests/asm/gen_cpu_tests.py from keystone-engine encodings) on a fresh Cpu and
// checks registers / CPSR flags / EWRAM contents against hand-computed
// expected values. Deterministic stdout + FNV-1a checksum => golden-comparable
// via scripts/run-tests.sh (tests/golden/cpu_arm.txt).
#include "core/cpu.hpp"
#include "core/bus.hpp"
#include "asm/cpu_cases.inc"
#include <cstdio>
#include <cstring>
#include <cstdint>
#include <cstdlib>

using namespace gba;

static const uint32_t EWRAM_BASE = 0x02000000u;   // bus routes this to ewram_
static const char* g_trace_case = "";

static uint64_t fnv1a(uint64_t h, const void* data, size_t n) {
    const uint8_t* p = static_cast<const uint8_t*>(data);
    for (size_t i = 0; i < n; i++) { h ^= p[i]; h *= 0x100000001b3ULL; }
    return h;
}

int main() {
    Bus bus;
    Cpu cpu;
    cpu.bus = &bus;

    int totalPass = 0, totalFail = 0, assertFails = 0;
    uint64_t checksum = 0xcbf29ce484222325ULL;

    for (int c = 0; c < g_num_cpu_cases; c++) {
        const CpuCase& k = g_cpu_cases[c];

        // hermetic EWRAM: zero, load program, apply presets
        std::memset(bus.ewram(), 0, 0x40000);
        for (int i = 0; i < k.progLen; i++)
            bus.write32(EWRAM_BASE + 4u * (uint32_t)i, k.prog[i], 0);
        for (int i = 0; i < k.npreset; i++)
            bus.write32(k.preset[i].addr, k.preset[i].val, 0);

        cpu.reset(EWRAM_BASE);                 // r[15]=EWRAM_BASE+8, SVC, regs 0
        for (int i = 0; i < 15; i++) cpu.r[i] = k.initR[i];   // r[15] untouched
        cpu.cpsr = k.initCpsr;
        cpu.thumb = false;
        g_trace_case = k.name;
        if (std::getenv("CPU_TRACE")) {
            cpu.traceInstr = [](uint32_t pc, uint32_t raw, const uint32_t* r, uint32_t) {
                std::printf("    [%s] pc=%08x w=%08x r0=%08x r1=%08x r2=%08x r14=%08x r15=%08x\n",
                            g_trace_case, pc, raw, r[0], r[1], r[2], r[14], r[15]);
            };
        }

        for (int s = 0; s < k.maxSteps; s++) cpu.step();
        cpu.traceInstr = nullptr;

        int nOK = 0;
        for (int a = 0; a < k.na; a++) {
            const CpuAssert& as = k.asserts[a];
            bool ok = false; uint32_t got = 0;
            switch (as.kind) {
                case 0: got = cpu.r[as.idx];            ok = (got == as.val); break; // A_REG
                case 1: got = cpu.flagN() ? 1 : 0;      ok = (got == as.val); break; // A_N
                case 2: got = cpu.flagZ() ? 1 : 0;      ok = (got == as.val); break; // A_Z
                case 3: got = cpu.flagC() ? 1 : 0;      ok = (got == as.val); break; // A_C
                case 4: got = cpu.flagV() ? 1 : 0;      ok = (got == as.val); break; // A_V
                case 5: got = bus.read32(as.idx, 0, false); ok = (got == as.val); break; // A_MEM32
                case 6: got = bus.read8(as.idx, 0);    ok = (got == as.val); break; // A_MEM8
                case 7: got = bus.read16(as.idx, 0);   ok = (got == as.val); break; // A_MEM16
                default: ok = false; break;
            }
            if (ok) nOK++; else assertFails++;
            checksum = fnv1a(checksum, &as.kind, sizeof(as.kind));
            checksum = fnv1a(checksum, &got, sizeof(got));
            checksum = fnv1a(checksum, &ok, sizeof(ok));
        }
        checksum = fnv1a(checksum, k.name, std::strlen(k.name));
        checksum = fnv1a(checksum, &nOK, sizeof(nOK));

        bool casePass = (nOK == k.na);
        if (casePass) totalPass++; else totalFail++;
        std::printf("[cpu-arm] %-22s %s  (%d/%d asserts)\n",
                    k.name, casePass ? "PASS" : "FAIL", nOK, k.na);
    }

    std::printf("[cpu-arm] TOTAL %d/%d cases passed, %d assert failures\n",
                totalPass, g_num_cpu_cases, assertFails);
    std::printf("[cpu-arm] CHECKSUM %016llx\n", (unsigned long long)checksum);
    return (totalFail == 0 && assertFails == 0) ? 0 : 1;
}
