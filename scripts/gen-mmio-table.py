#!/usr/bin/env python3
"""Regenerates src/core/mmio_table.inc from a parsed GBATEK I/O map JSON.

Input JSON: list of {addr:int, size:int, acc:"R/W"|"R"|"W", name:str, desc:str}
(as extracted from the 'GBA I/O Map' section of gbatek.htm).
Usage: python3 scripts/gen-mmio-table.py io_regs.json > src/core/mmio_table.inc
"""
import json, sys
regs = json.load(open(sys.argv[1]))
acc_map = {'R/W': 'RW', 'R': 'RO', 'W': 'WO'}
reset_over = {0x04000300: 0x0001,  # POSTFLG: GBATEK "BIOS initializes to 01h"
              0x04000130: 0x03FF}  # KEYINPUT idle state (GBATEK bit semantics)
print('// GENERATED from GBATEK GBA I/O Map (problemkaputt.de/gbatek.htm), %d entries.' % len(regs))
print('#include "mmio.hpp"')
print('// Included inside namespace gba (see mmio.cpp) — no namespace wrapper here.')
print('const MmioReg Mmio::kTable[] = {')
for r in regs:
    name = r['name'] if r['name'] and r['name'] != '-' else ''
    print('    {0x%08Xu, %d, MmioAccess::%s, "%s", 0x%04X},' % (
        r['addr'], r['size'], acc_map[r['acc']], name, reset_over.get(r['addr'], 0)))
print('};')
