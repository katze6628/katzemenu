#!/usr/bin/env python3
"""Fidelity check: compare large immediates (game addresses, hashes, magic numbers >= 0x10000) used by each function
of the original menu (raw/LeonidaMenu.elf) and the rebuilt one (LeonidaMenu/LeonidaMenu.elf).

Static helpers that clang inlines differently are folded into the original host function via HOST_OF, so totals are
compared per original top-level function. Prints, per function, immediates missing from the rebuild and extra ones.
Usage: python3 tools/compare_consts.py [orig.elf] [rebuilt.elf] [--all]
"""
import collections, os, re, subprocess, sys

R = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
args = [a for a in sys.argv[1:] if not a.startswith('--')]
ORIG = args[0] if args else os.path.join(R, 'raw/LeonidaMenu.elf')
NEW = args[1] if len(args) > 1 else os.path.join(R, 'LeonidaMenu/LeonidaMenu.elf')
OBJDUMP = '/opt/homebrew/opt/llvm@22/bin/llvm-objdump'
IMM = re.compile(r'(?<![\w+\-\[])(?:0x)([0-9a-f]+)\b')


def per_function(path):
    out = subprocess.run([OBJDUMP, '-d', '--no-show-raw-insn', '-M', 'intel', path], capture_output=True, text=True,
                         check=True).stdout
    funcs = collections.defaultdict(collections.Counter)
    calls = collections.defaultdict(collections.Counter)
    names = set()
    cur = None
    for line in out.splitlines():
        m = re.match(r'^[0-9a-f]+ <(.+)>:$', line)
        if m:
            cur = m.group(1)
            names.add(cur)
            continue
        if cur is None or ':' not in line:
            continue
        ins = line.split(':', 1)[1].split('#')[0]
        if 'rip' in ins:
            continue
        parts = ins.strip().split(None, 1)
        if len(parts) < 2 or parts[0].startswith('j') or parts[0] == 'call':
            # direct branch targets are image-relative; indirect ones carry no immediate
            m = re.search(r'<([^+>]+)>', parts[1] if len(parts) > 1 else '')
            if parts and parts[0] in ('call', 'jmp') and m and m.group(1) != cur:
                calls[cur][m.group(1)] += 1
            continue
        for v in IMM.findall(parts[1]):
            n = int(v, 16)
            if 0x10000 <= n < (1 << 63):
                funcs[cur][n] += 1
    return funcs, calls, names


def expand(funcs, calls, keep):
    """Add, per call site, the constants of called functions that do not exist in the original (reconstruction-only
    helpers, which the original had inlined). Recursive; cycles are cut."""
    memo = {}

    def total(f, stack=()):
        if f in memo: return memo[f]
        c = collections.Counter(funcs.get(f, {}))
        for g, k in calls.get(f, {}).items():
            if g not in keep and g not in stack:
                sub = total(g, stack + (f,))
                for _ in range(k): c += sub
        memo[f] = c
        return c

    return {f: total(f) for f in funcs if f in keep}


# reconstruction-only helper -> original host function (extend as needed; unknown helpers stay separate)
HOST_OF = {}
import glob
for hp in sorted(glob.glob(os.path.join(R, 'LeonidaMenu/notes/host_map*.txt'))):
    for line in open(hp):
        p = line.split()
        if len(p) == 2 and not line.startswith('#'):
            HOST_OF[p[0]] = p[1]

o, _, orig_names = per_function(ORIG)
nf, nc, _ = per_function(NEW)
for helper, host in HOST_OF.items():  # helpers the rebuild keeps out of line but never calls from the host
    if not nc[host][helper]: nc[host][helper] = 1
# every original function (even one without large immediates) is compared on its own, never folded into callers
n = expand(nf, nc, orig_names)
show_all = '--all' in sys.argv
tot_miss = tot_extra = 0
for f in sorted(set(o) | set(n)):
    miss = o.get(f, collections.Counter()) - n.get(f, collections.Counter())
    extra = n.get(f, collections.Counter()) - o.get(f, collections.Counter())
    tot_miss += sum(miss.values())
    tot_extra += sum(extra.values())
    if miss or extra or show_all:
        print(f'== {f}: orig {sum(o.get(f, {}).values())} rebuilt {sum(n.get(f, {}).values())}')
        if miss: print('   missing:', ' '.join(f'{k:#x}x{v}' if v > 1 else f'{k:#x}' for k, v in sorted(miss.items())))
        if extra: print('   extra:  ', ' '.join(f'{k:#x}x{v}' if v > 1 else f'{k:#x}' for k, v in sorted(extra.items())))
print(f'TOTAL missing {tot_miss} extra {tot_extra}')
