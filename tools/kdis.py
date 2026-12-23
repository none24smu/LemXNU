#!/usr/bin/env python3
"""Disassemble Apple's kernelcache with names: kdis.py 0xADDR [BYTES] (stops at the function's end without BYTES)"""
import struct, sys, os
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from kexts import *
from capstone import *
N = {v & ~1: s for s, (v, t, d) in symbols().items() if t & 0xe == 0xe and v}
def r(a):
    o = v2o(a); return struct.unpack_from('<I', K, o)[0] if o is not None and o + 4 <= len(K) else None
def text(a):
    o = v2o(a)
    if o is None: return None
    t = K[o:o+100].split(b'\0')[0]
    return t.decode() if len(t) > 3 and all(31 < c < 127 for c in t) else None
def stub(a):
    o = v2o(a); reg = None
    if o is None: return a
    for i in Cs(CS_ARCH_ARM, CS_MODE_THUMB).disasm(K[o:o+16], a):
        q = i.op_str.split(', ')
        if i.mnemonic == 'movw' and q[0] == 'ip': reg = int(q[1][1:], 0)
        elif i.mnemonic == 'movt' and q[0] == 'ip' and reg is not None: reg |= int(q[1][1:], 0) << 16
        elif i.mnemonic == 'add' and i.op_str == 'ip, pc' and reg is not None: reg = (reg + i.address + 4) & 0xffffffff
        elif i.mnemonic.startswith('ldr') and 'pc, [ip' in i.op_str or i.mnemonic.startswith('ldr') and i.op_str == 'ip, [ip]': return r(reg) or a
        else: return a
    return a
def dis(a, n=0):
    a &= ~1; o = v2o(a); g = {}; far = a
    for i in Cs(CS_ARCH_ARM, CS_MODE_THUMB).disasm(K[o:o+(n or 1600)], a):
        q = i.op_str.split(', '); note = ''
        if i.mnemonic == 'movw': g[q[0]] = int(q[1][1:], 0)
        elif i.mnemonic == 'movt': g[q[0]] = g.get(q[0], 0) & 0xffff | int(q[1][1:], 0) << 16; note = text(g[q[0]]) or N.get(g[q[0]] & ~1, '')
        elif i.mnemonic == 'add' and q[-1] == 'pc' and q[0] in g:
            v = g[q[0]] = (g[q[0]] + i.address + 4) & 0xffffffff; w = r(v); note = repr(text(v)) if text(v) else f'={v:#x} -> {N.get((w or 0) & ~1, hex(w or 0))}'
        elif i.mnemonic[0] == 'b' or i.mnemonic[:2] == 'cb':
            try:
                t = int(q[-1][1:], 0)
                if i.mnemonic[:2] == 'bl': s = stub(t); note = N.get(s & ~1, hex(s))
                elif t < a + 1600: far = max(far, t)
            except ValueError: pass
        print(f'{i.address:x} {i.mnemonic:8} {i.op_str:30} {note}')
        if not n and i.address >= far and (i.mnemonic.startswith('pop') and 'pc' in i.op_str or i.mnemonic in ('b', 'b.w') or i.op_str == 'lr' and i.mnemonic == 'bx'): break
if __name__ == '__main__': dis(int(sys.argv[1], 0), int(sys.argv[2], 0) if len(sys.argv) > 2 else 0)
