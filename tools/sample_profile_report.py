#!/usr/bin/env python3
"""Resolve a DYNA_SAMPLE_PROFILE dump against the exact binary.

usage: sample_profile_report.py DUMP BINARY [--top N] [--llvm-bin DIR] [--thread main|all|TID]

Prints self samples per function (and per caller for the leaf, from LR) for
the executable only; samples in shared libraries are grouped by library.
"""
import argparse, collections, os, re, subprocess, sys
from pathlib import Path

def tool(bin_dir, name):
    for c in ([Path(bin_dir) / (name + '.exe'), Path(bin_dir) / name] if bin_dir else []):
        if c.exists(): return str(c)
    return name

def exec_delta(readobj, binary):
    """vaddr - file offset of the executable PT_LOAD segment."""
    out = subprocess.run([readobj, '--program-headers', binary], capture_output=True, text=True, check=True).stdout
    segs = re.findall(r'Type: PT_LOAD.*?Offset: (0x[0-9A-Fa-f]+).*?VirtualAddress: (0x[0-9A-Fa-f]+).*?Flags \[ \((0x[0-9A-Fa-f]+)\)', out, re.S)
    for off, va, flags in segs:
        if int(flags, 16) & 1:
            return int(va, 16) - int(off, 16)
    return 0

def main():
    a = argparse.ArgumentParser()
    a.add_argument('dump'); a.add_argument('binary')
    a.add_argument('--top', type=int, default=40)
    a.add_argument('--llvm-bin', default=r'C:/Program Files/LLVM/bin')
    a.add_argument('--thread', default='main')
    a.add_argument('--exe-name', help='mapped file name when the binary ran under another name')
    args = a.parse_args()
    name = args.exe_name or os.path.basename(args.binary)
    main_tid = None; maps = []; samples = []; guests = []
    for line in open(args.dump, encoding='utf-8', errors='replace'):
        if line.startswith('# '):
            m = re.search(r'main_tid=(\d+)', line); main_tid = int(m.group(1)) if m else None
        elif line.startswith('MAP '):
            p = line[4:].split()
            lo, hi = (int(x, 16) for x in p[0].split('-'))
            maps.append((lo, hi, int(p[2], 16), p[5] if len(p) > 5 else '[anon]'))
        elif line.startswith('S '):
            f = line.split()
            samples.append((int(f[1]), int(f[2], 16), int(f[3], 16)))
            guests.append((int(f[1]), int(f[4], 16) if len(f) > 4 else 0))
    threads = collections.Counter(t for t, _, _ in samples)
    print(f'samples={len(samples)} threads=' + ', '.join(f'{t}{"(main)" if t == main_tid else ""}:{n}' for t, n in threads.most_common()))
    if args.thread == 'main': want = {main_tid}
    elif args.thread == 'all': want = set(threads)
    else: want = {int(args.thread)}
    delta = exec_delta(tool(args.llvm_bin, 'llvm-readobj'), args.binary)
    def locate(addr):
        for lo, hi, off, path in maps:
            if lo <= addr < hi:
                if os.path.basename(path) == name: return None, addr - lo + off + delta
                return os.path.basename(path), None
        return '[unmapped]', None
    own = []; libs = collections.Counter(); callers = []
    for tid, pc, lr in samples:
        if tid not in want: continue
        lib, va = locate(pc)
        if va is None: libs[lib] += 1; continue
        own.append(va); _, lva = locate(lr); callers.append(lva)
    uniq = sorted(set(own) | {c for c in callers if c is not None})
    sym = {}
    if uniq:
        res = subprocess.run([tool(args.llvm_bin, 'llvm-symbolizer'), '--obj=' + args.binary, '--functions=linkage', '--no-inlines', '--demangle'],
                             input='\n'.join(hex(x) for x in uniq), capture_output=True, text=True).stdout
        blocks = [b.strip().splitlines() for b in res.strip().split('\n\n')]
        for addr, b in zip(uniq, blocks):
            sym[addr] = b[0] if b else '??'
    total = sum(1 for t, _, _ in samples if t in want)
    funcs = collections.Counter(sym.get(v, '??') for v in own)
    pairs = collections.Counter((sym.get(v, '??'), sym.get(c, '??') if c is not None else '-') for v, c in zip(own, callers))
    print(f'thread samples={total} in {name}={len(own)} elsewhere={sum(libs.values())}')
    for f, n in funcs.most_common(args.top):
        print(f'{100.0 * n / max(total, 1):6.2f}% {n:7d}  {f}')
    print('-- shared objects')
    for l, n in libs.most_common(12):
        print(f'{100.0 * n / max(total, 1):6.2f}% {n:7d}  {l}')
    g = collections.Counter(pc for t, pc in guests if t in want and pc)
    if g:
        print('-- guest 68000 PC (main thread samples)')
        for pc, n in g.most_common(args.top):
            print(f'{100.0 * n / max(total, 1):6.2f}% {n:7d}  ${pc:06X}')
    print('-- leaf <- caller (LR)')
    for (f, c), n in pairs.most_common(25):
        print(f'{100.0 * n / max(total, 1):6.2f}% {n:7d}  {f}  <-  {c}')

if __name__ == '__main__':
    main()
