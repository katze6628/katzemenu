#!/usr/bin/env python3
"""Per-function match report: original raw/LeonidaMenu.elf vs a rebuilt menu ELF.

exact   = identical bytes
norm    = identical instructions once branch/call targets and RIP-relative operands are replaced by
          symbol+offset (i.e. matches except for layout/addresses)
size    = same size only
Usage: python3 tools/match_funcs.py [rebuilt.elf] [-v]
"""
import os, re, subprocess, sys

R = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
BIN = '/opt/homebrew/opt/llvm@22/bin/'
ORIG = os.path.join(R, 'raw/LeonidaMenu.elf')
args = [a for a in sys.argv[1:] if not a.startswith('-')]
NEW = args[0] if args else os.path.join(R, 'LeonidaMenu/LeonidaMenu.elf')


def funcs(path):
    syms = {}
    for line in subprocess.run([BIN + 'llvm-nm', '-S', path], capture_output=True, text=True).stdout.splitlines():
        p = line.split()
        if len(p) == 4 and p[2] in 'tT':
            syms[p[3]] = (int(p[0], 16), int(p[1], 16))
    return syms


def text_bytes(path):
    """.text contents; .text starts at vaddr 0 in both images, so function vaddr = offset."""
    import tempfile
    with tempfile.NamedTemporaryFile(suffix='.bin') as tmp:
        subprocess.run([BIN + 'llvm-objcopy', '-O', 'binary', '--only-section=.text', path, tmp.name], check=True)
        data = open(tmp.name, 'rb').read()
    assert data, f'no .text bytes from {path}'
    return data


def norm_listing(path, func_names):
    """Instructions per function with addresses abstracted: branch labels stay (<L3>), calls/jumps to functions keep
    the function name, every data reference (rip-relative / literal pool, which moves with layout) becomes <data>."""
    dis = subprocess.run([BIN + 'llvm-objdump', '-d', '--no-show-raw-insn', '-M', 'intel', '--symbolize-operands',
                          path], capture_output=True, text=True, check=True).stdout
    res, cur = {}, None

    def ref(m):
        sym = m.group(1)
        if re.fullmatch(r'L\d+', sym): return '<' + sym + '>'
        base = sym.split('+')[0]
        return '<' + base + '>' if base in func_names and '+' not in sym else '<data>'

    for line in dis.splitlines():
        m = re.match(r'^[0-9a-f]+ <(.+)>:$', line)
        if m:
            cur = res.setdefault(m.group(1), [])
            continue
        if cur is None or not re.match(r'^\s+[0-9a-f]+:', line):
            continue
        ins = line.split(':', 1)[1]
        ins = re.sub(r'0x[0-9a-f]+ (<[^>]+>)', r'\1', ins)
        ins = re.sub(r'\[rip \+ 0x[0-9a-f]+\]', '[rip]', ins)
        ins = re.sub(r'#.*', '', ins)
        ins = re.sub(r'<([^>]+)>', ref, ins)
        cur.append(' '.join(ins.split()))
    assert res, f'no disassembly from {path}'
    return res


o, n = funcs(ORIG), funcs(NEW)
ob, nb = text_bytes(ORIG), text_bytes(NEW)
ol, nl = norm_listing(ORIG, set(o)), norm_listing(NEW, set(o))
exact = norm = size = 0
rows = []
for f, (a, s) in sorted(o.items(), key=lambda x: x[1][0]):
    if f not in n:
        rows.append((f, s, None, 'missing'))
        continue
    b, t = n[f]
    if s == t and ob[a:a + s] == nb[b:b + t]:
        exact += 1; st = 'EXACT'
    elif s == t and ol.get(f) and ol.get(f) == nl.get(f):
        norm += 1; st = 'match-except-addresses'
    elif s == t:
        size += 1; st = 'same-size'
    else:
        st = f'{t - s:+d} B'
    rows.append((f, s, t, st))
if '-v' in sys.argv:
    for r in rows: print(f'{r[0]:22s} {r[1]:6d} {str(r[2]):>6s}  {r[3]}')
print(f'{NEW}: {len(o)} functions; byte-exact {exact}; same code except addresses {norm}; '
      f'same size only {size}; differ {len(o) - exact - norm - size}')
