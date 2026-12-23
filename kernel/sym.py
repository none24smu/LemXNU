#!/usr/bin/env python3
"""Addresses to kernel functions: sym.py ADDR... or text on stdin (0x80...... words get names)"""
import bisect, re, subprocess, sys
from pathlib import Path
K = Path(__file__).resolve().parent; f = K / 'xnu/BUILD/obj/DEVELOPMENT_ARM_MT6739/mach.development.mt6739.unstripped'
s = sorted((int(l[0], 16) & ~1, l[2]) for l in (x.split() for x in subprocess.run([K / 'deps/host/bin/nm', f], capture_output=True, text=True).stdout.splitlines()) if len(l) == 3 and l[1] in 'tTsSdDbB')
a = [x[0] for x in s]
def name(v):
    i = bisect.bisect_right(a, v) - 1
    return f'{s[i][1]}+{v - s[i][0]:#x}' if i >= 0 and v - s[i][0] < 0x20000 else '?'
if len(sys.argv) > 1:
    for x in sys.argv[1:]: print(x, name(int(x, 16)))
else:
    for l in sys.stdin: print(re.sub(r'\b(?:0x)?(80[0-9a-f]{6})\b', lambda m: f'{m[0]}<{name(int(m[1], 16))}>', l), end='')
