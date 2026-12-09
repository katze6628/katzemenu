#!/usr/bin/env python3
"""Disassemble GTA VI eboot (PPSA38500 01.002.001) code at a RUNTIME address (= ELF vaddr + 0x400000).
Usage: /tmp/leo/venv/bin/python tools/gamedis.py <runtime_addr_hex> [nbytes=0x200] [--eboot /tmp/leo/eboot.bin]
Annotates call targets that are native handlers (tools/game/native_handlers.tsv)."""
import sys, struct, os, capstone
args = [a for a in sys.argv[1:] if not a.startswith('--')]
eb = '/tmp/leo/eboot.bin'
if '--eboot' in sys.argv: eb = sys.argv[sys.argv.index('--eboot') + 1]; args.remove(eb)
addr = int(args[0], 16); n = int(args[1], 16) if len(args) > 1 else 0x200
d = open(eb, 'rb').read()
phoff = struct.unpack_from('<Q', d, 0x20)[0]; ph = struct.unpack_from('<H', d, 0x38)[0]
segs = []
for i in range(ph):
    t, f, off, va, pa, fs, ms, al = struct.unpack_from('<IIQQQQQQ', d, phoff + i * 56)
    if t == 1: segs.append((va + 0x400000, off, fs))
nat = {}
here = os.path.dirname(os.path.abspath(__file__))
for l in open(os.path.join(here, 'game/native_handlers.tsv')):
    if l.startswith('#'): continue
    p = l.rstrip('\n').split('\t'); nat[int(p[0], 16)] = p[2]
def rd(va, nb):
    for s, o, fs in segs:
        if s <= va < s + fs: return d[o + va - s:o + va - s + nb]
    raise SystemExit('address not in a file-backed segment')
md = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_64)
for ins in md.disasm(rd(addr, n), addr):
    extra = ''
    if ins.op_str.startswith('0x'):
        t = int(ins.op_str.split()[0], 16)
        if t in nat: extra = '  ; native ' + nat[t]
    print(f'{ins.address:#x}: {ins.mnemonic} {ins.op_str}{extra}')
