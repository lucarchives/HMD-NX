#!/usr/bin/env python3
"""Resolve the PROF_PC / PROF_IN lines of boot.log (0.6.4 profiler) to
function names and sum them per function.
usage: prof_resolve.py boot.log libyoyo.so hmd.elf"""
import bisect, re, subprocess, sys
from collections import defaultdict

NM = '/opt/devkitpro/devkitA64/bin/aarch64-none-elf-nm'

def symbols(path, dynamic):
    args = [NM, '-C', '--defined-only'] + (['-D'] if dynamic else []) + [path]
    out = subprocess.run(args, capture_output=True, text=True).stdout
    syms = []
    for line in out.splitlines():
        parts = line.split(' ', 2)
        if len(parts) == 3 and parts[1] in 'TtWw':
            syms.append((int(parts[0], 16), parts[2]))
    syms.sort()
    return [a for a, _ in syms], [n for _, n in syms]

def main():
    log, yoyo, elf = sys.argv[1:4]
    tables = {'Y': symbols(yoyo, True), 'H': symbols(elf, False)}
    def name(where):
        mod = where[0]
        if mod not in tables:
            return '?'
        off = int(where[2:], 16)
        addrs, names = tables[mod]
        i = bisect.bisect_right(addrs, off) - 1
        return f'{mod}:{names[i]}' if i >= 0 else where
    total = 0
    per = {'PROF_PC': defaultdict(int), 'PROF_IN': defaultdict(int)}
    for line in open(log, errors='replace'):
        m = re.match(r'PROFILE samples=(\d+)', line)
        if m:
            total = int(m.group(1))
        m = re.match(r'(PROF_PC|PROF_IN) (\S+) (\d+)', line)
        if m:
            per[m.group(1)][name(m.group(2))] += int(m.group(3))
    print(f'samples={total}')
    for tag, title in (('PROF_PC', 'self time'), ('PROF_IN', 'inclusive (callers)')):
        print(f'\n== {title} ==')
        for n, c in sorted(per[tag].items(), key=lambda kv: -kv[1])[:60]:
            print(f'{100.0 * c / max(total, 1):6.2f}%  {n[:150]}')

main()
