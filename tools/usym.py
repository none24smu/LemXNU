#!/usr/bin/env python3
"""Address of a shared cache symbol: usym.py IMAGE SYMBOL; or names for addresses: usym.py -a ADDR..."""
import sys; sys.argv0 = sys.argv
from importlib import machinery, util
from pathlib import Path
l = machinery.SourceFileLoader('uc', str(Path(__file__).with_name('ucrash.py'))); s = util.spec_from_loader('uc', l); u = util.module_from_spec(s); l.exec_module(u)
if sys.argv[1] == '-a':
    for a in sys.argv[2:]: print(a, u.name(int(a, 16)))
else:
    for b, p in u.imgs:
        if p.split('/')[-1] == sys.argv[1]:
            for v, n in u.syms(b):
                if n == sys.argv[2]: print(hex(v))
