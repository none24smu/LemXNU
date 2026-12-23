#!/usr/bin/env python3
"""Disassemble shared cache code with names: udis.py IMAGE SYMBOL|0xADDR [BYTES]"""
import struct, sys
from importlib import machinery, util
from pathlib import Path
from capstone import *
l = machinery.SourceFileLoader('uc', str(Path(__file__).with_name('ucrash.py'))); s = util.spec_from_loader('uc', l); u = util.module_from_spec(s); l.exec_module(u); m = u.m
def w(a): o = u.off(a); return struct.unpack_from('<I', m, o)[0] if o is not None else None
def text(a):
    o = u.off(a)
    if o is None: return None
    e = m.find(b'\0', o, o + 200); t = m[o:e]
    return t.decode() if len(t) > 2 and all(31 < c < 127 for c in t) else None
def arm_stub(a):
    """where an ARM stub goes: ldr ip,[pc,#x]; add ip,pc,ip; ldr/bx ... or movw/movt ip; add ip,pc; ldr pc"""
    v = None
    try:
        for k in range(5):
            i = w(a + 4 * k); pc = a + 4 * k + 8
            if i & 0xfffff000 == 0xe59fc000: v = w(pc + (i & 0xfff))
            elif i & 0xfff0f000 == 0xe300c000: v = (i >> 4 & 0xf000) | i & 0xfff
            elif i & 0xfff0f000 == 0xe340c000: v |= ((i >> 4 & 0xf000) | i & 0xfff) << 16
            elif i == 0xe08ff00c: return (v + pc) & 0xffffffff
            elif i in (0xe08fc00c, 0xe08cc00f): v = (v + pc) & 0xffffffff
            elif i & 0xfffff000 == 0xe59cf000 or i & 0xfffff000 == 0xe59cc000:
                v = w((v + (i & 0xfff)) & 0xffffffff)
                if i & 0xf000 == 0xf000: return v
            elif i & 0xfffff000 == 0xe51ff000 or i & 0xfffff000 == 0xe59ff000: return w(pc + (i & 0xfff) * (1 if i >> 23 & 1 else -1))
            elif i in (0xe12fff1c, 0xe1a0f00c): return v
            elif i & 0xff000000 == 0xea000000: return arm_stub((pc + (((i & 0xffffff) ^ 0x800000) - 0x800000) * 4) & 0xffffffff) or (pc + (((i & 0xffffff) ^ 0x800000) - 0x800000) * 4)
    except Exception: pass
def dis(a, n, say=print):
    a &= ~1; md = Cs(CS_ARCH_ARM, CS_MODE_THUMB); r = {}; out = []
    for i in md.disasm(m[u.off(a):u.off(a) + n], a):
        q = i.op_str.split(', '); note = ''
        if i.mnemonic == 'movw': r[q[0]] = int(q[1][1:], 0)
        elif i.mnemonic == 'movt': r[q[0]] = (r.get(q[0], 0) & 0xffff) | int(q[1][1:], 0) << 16
        elif i.mnemonic == 'add' and q[-1] == 'pc' and q[0] in r:
            v = r[q[0]] = (r[q[0]] + i.address + 4) & 0xffffffff; t = text(v)
            if t: note = repr(t)
            else:
                p = w(v); t = p and (text(p) or (u.name(p) if p > 0x10000000 else None)); note = f'-> {t}' if t else ''
        elif i.mnemonic in ('bl', 'blx', 'b.w', 'b') and op(i):
            t = op(i); f = arm_stub(t) if i.mnemonic == 'blx' else None; note = u.name(f or t)
        out.append((i, note)); say(f'{i.address:x} {i.mnemonic:8} {i.op_str:32} {note}') if say else None
    return out
def op(i):
    try: return int(i.op_str.lstrip('#'), 0)
    except ValueError: return 0
if __name__ == '__main__':
    b, p = next((b, p) for b, p in u.imgs if p.split('/')[-1] == sys.argv[1]); sy = u.syms(b)
    a = int(sys.argv[2], 0) if sys.argv[2][0] == '0' else next(v for v, n in sy if n == sys.argv[2])
    n = int(sys.argv[3], 0) if len(sys.argv) > 3 else next((v for v, _ in sy if v > a + 1), a + 200) - a
    dis(a, n)
