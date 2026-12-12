#include "machine.hpp"
#include <cstdio>

namespace gba {

Machine::Machine() : ppu(&bus), apu(&bus) {
    bus.attachPpu(&ppu);
    bus.attachApu(&apu);
    cpu.bus = &bus;
}

bool Machine::boot(const std::string& path, const SavOpts& sav) {
    romPath = path;
    if (!bus.loadRom(path)) return false;
    cart.parse(bus.romPtr(), bus.romSize());

    // Step 11: cartridge backup (.sav).  Media selection order: existing .sav
    // (authoritative) > --save force > lazy sniff on the first cart write.
    savPath = sav.path.empty() ? (path + ".sav") : sav.path;
    const bool forceValid = !sav.forceType.empty() && sav.forceType != "auto";
    if (forceValid) bus.cartSave().forceMedia(cartMediaParse(sav.forceType), sav.forceSize);
    savLoaded = bus.cartSave().loadFile(savPath);

    // Step 06: real boot, BIOS-less hand-off (exact former gba_run sequence):
    // regs 0, SVC, IRQ/FIQ masked, sp=IWRAM; GBATEK SP_svc 0x03007FE0; PC =
    // cart entry branch; IME off; CPSR.I unmasked -- commercial carts never
    // clear CPSR.I themselves and rely on VBlank IRQs from the first frame
    // (verified against SpongeBob).
    cpu.reset(0x08000000u);
    cpu.r[13] = 0x03007FE0u;
    // KNOWN LATENT BUG (documented 2026-12-12, root-cause session Option a):
    // the core convention is r[15] == fetch_addr + 8 (stepArm fetches at
    // r[15]-8), and reset() already set r[15] = romBase + 8 = 0x08000008, so
    // the FIRST fetch should land on the cart entry branch at 0x08000000.
    // This overwrite to 0x08000000 instead makes the first two fetches hit
    // unmapped 0x07fffff8/0x07fffffc; OPEN_BUS=0 -> andeq NOPs, harmless on
    // every platform (deterministic), but wrong and fragile.  REMOVING the
    // overwrite was tested 2026-12-12: all golden PNGs stay byte-identical,
    // but scroll/affine trace logs and the fifo_stress WAV pick up a 2-cycle
    // phase shift -> deferred (needs golden re-record + user sign-off).
    cpu.r[15] = 0x08000000u;
    cpu.ime = false;
    cpu.cpsr &= ~0x80u;
    booted = true;
    return true;
}

void Machine::runToCycle(uint64_t target, uint64_t hbEvery) {
    if (!booted) {
        // Never step a CPU that was never reset: r[] would be zero and the
        // first fetch would land at 0xfffffff8 (the Windows parked-CPU
        // signature).  Loud refusal instead.
        std::fprintf(stderr, "Machine::runToCycle: boot() has not succeeded -- refusing to step an un-reset CPU\n");
        return;
    }
    uint64_t lastHb = 0;
    while (cpu.cycles < target) {
        uint32_t c = cpu.step();
        if (c == 0) break;               // defensive: never spin forever
        if (hbEvery && cpu.cycles - lastHb >= hbEvery) {
            lastHb = cpu.cycles;
            uint32_t pc = cpu.r[15] - 8;   // r[15] == fetch_addr + 8
            bool in_stub = (pc >= 0x3000000u && pc < 0x3000400u);
            uint16_t ie = bus.read16(0x04000200u, 0, false);
            uint16_t iff = bus.read16(0x04000202u, 0, false);
            uint16_t im = bus.read16(0x04000208u, 0, false);
            std::fprintf(stderr,
                "[hb] cyc=%llu pc=0x%08x stub=%d r0=0x%08x r1=0x%08x sp=0x%08x "
                "cpsr=0x%02x ie=0x%02x if=0x%02x im=%d\n",
                (unsigned long long)cpu.cycles, pc, (int)in_stub,
                cpu.r[0], cpu.r[1], cpu.r[13],
                cpu.cpsr & 0xFFu, ie, iff, im);
        }
        ppu.step(c);
        bus.stepTimers(c);               // Step 06: timers run on the master clock
        // Audio: target ~cycles/350 samples (~802/frame at 48 kHz / ~59.73
        // Hz), CAPPED at the ring capacity (2 s = 96000): pending() is
        // min(total,capacity), so an uncapped larger target is unreachable
        // and this loop would spin forever (the Step 10 frame-120 stall fix).
        const uint64_t audioTarget = cpu.cycles / 350ull;
        const uint64_t audioCap = ring.capacity();
        while (ring.pending() < (audioTarget < audioCap ? audioTarget : audioCap))
            ring.push(apu.sampleTick());   // Step 10: APU drives the ring
        // Step 10: sound-FIFO refill -- run queued special-timing (sound) DMA
        // channels when the APU FIFO drops below the refill threshold.
        if (apu.fifoLow()) bus.dma().triggerSpecial();
    }
}

uint64_t Machine::runFrame() {
    const uint64_t start = cpu.cycles;
    runToCycle(start + Ppu::kFrameCycles);
    return cpu.cycles - start;
}

} // namespace gba
