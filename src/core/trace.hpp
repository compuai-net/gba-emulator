#pragma once
// Step 02: trace plumbing (gboy-lesson infrastructure).
//
// Two record kinds:
//   MEM/MMIO  - every Bus access (addr, size, val, pc, R/W). Works TODAY,
//               even without a CPU, because the scripted EWRAM self-test
//               in gba_run() drives the Bus.
//   I         - instruction trace (PC, thumb, CPSR, full r0..r15 dump).
//               The format is defined here; the CPU (Steps 04/05) will call
//               instr() via Cpu::traceInstr once execution exists.
#include <cstdint>
#include <string>
#include <fstream>
#include <streambuf>

namespace gba {

struct TraceInfo {
    std::string romName;   // basename of the ROM, for the header line
    uint32_t frames = 0;
};

class TraceSink {
public:
    bool open(const std::string& path, const TraceInfo& info) {
        out_.open(path, std::ios::out | std::ios::trunc);
        if (!out_) return false;
        out_ << "# gba-trace v1 rom=" << info.romName << " frames=" << info.frames << "\n";
        return true;
    }
    void close() { if (out_.is_open()) out_.flush(); }
    bool ok() const { return out_.is_open(); }

    // kind: "MEM" or "MMIO"
    void mem(const char* kind, bool isWrite, uint32_t addr, int size,
             uint32_t val, uint32_t pc) {
        if (!out_) return;
        out_ << kind << (isWrite ? " W " : " R ")
             << "addr=0x" << std::hex << addr
             << " size=" << std::dec << size
             << " val=0x" << std::hex << val
             << " pc=0x" << std::hex << pc << std::dec << "\n";
    }

    // Instruction trace: full register dump (used from Step 04 onward).
    void instr(uint32_t pc, bool thumb, uint32_t cpsr, const uint32_t r[16]) {
        if (!out_) return;
        out_ << "I pc=0x" << std::hex << pc
             << " thumb=" << std::dec << (thumb ? 1 : 0)
             << " cpsr=0x" << std::hex << cpsr;
        for (int i = 0; i < 16; i++)
            out_ << " r" << (i < 10 ? "0" : "") << i << "=0x" << std::hex << r[i];
        out_ << std::dec << "\n";
    }

private:
    std::ofstream out_;
};

} // namespace gba
