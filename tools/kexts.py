#!/usr/bin/env python3
"""The kexts inside the Series 3 kernelcache: kexts.py [NAME] (list, or one's segments and imports)"""
import mmap, plistlib, re, struct, sys
from pathlib import Path
W = Path(__file__).resolve().parent.parent; raw = (W / 'firmware/kernelcache.macho').read_bytes()
off = struct.unpack_from('>I', raw, 8 + 8)[0] if raw[:4] == b'\xca\xfe\xba\xbe' else 0; K = raw[off:]
def macho(b, at=0):
    n = struct.unpack_from('<I', b, at + 16)[0]; p = at + 28; seg = []; sym = None
    for _ in range(n):
        c, s = struct.unpack_from('<II', b, p)
        if c == 1:
            va, vs, fo, fs = struct.unpack_from('<4I', b, p + 24); ns = struct.unpack_from('<I', b, p + 48)[0]
            secs = [(b[p+56+68*i:p+72+68*i].rstrip(b'\0').decode(), b[p+72+68*i:p+88+68*i].rstrip(b'\0').decode(), *struct.unpack_from('<9I', b, p + 88 + 68 * i)) for i in range(ns)]
            seg.append((b[p+8:p+24].rstrip(b'\0').decode(), va, vs, fo, fs, secs))
        elif c == 2: sym = struct.unpack_from('<4I', b, p + 8)
        p += s
    return seg, sym
SEG, SYM = macho(K)
def v2o(v):
    for _, va, vs, fo, fs, _s in SEG:
        if va <= v < va + fs: return v - va + fo
def info():
    s = next(x for x in SEG if x[0] == '__PRELINK_INFO'); t = K[s[3]:s[3]+s[4]].rstrip(b'\0')
    t = re.sub(rb'<(dict|array|string|integer|data|true|false)([^>]*?) ID="\d+"', rb'<\1\2', t)
    return t
def symbols():
    so, n, st, _ = SYM; r = {}
    for i in range(n):
        x, t, se, d, v = struct.unpack_from('<IBBHI', K, so + 12 * i); r[K[st+x:K.find(b'\0', st+x)].decode('latin1')] = (v, t, d)
    return r
def kext_list():
    """bundle id -> dict(addr, end, segs, dict)"""
    t = info().decode('latin1'); ids = {}
    # numbers and strings may be references to earlier ones: IDREF -> ID
    raw_t = K[next(x for x in SEG if x[0] == '__PRELINK_INFO')[3]:][:next(x for x in SEG if x[0] == '__PRELINK_INFO')[4]].rstrip(b'\0').decode('latin1')
    class P:
        def __init__(s, t): s.t, s.p, s.ref = t, 0, {}
        tag = re.compile(r'\s*<(/?)(\w+)([^>]*?)(/?)>')
        def val(s):
            m = s.tag.match(s.t, s.p); s.p = m.end(); _, n, at, empty = m.groups()
            r = re.search(r'IDREF="(\d+)"', at)
            if r: return s.ref[r[1]]
            i = re.search(r'\bID="(\d+)"', at); v = None
            if n == 'dict':
                v = {}
                if i: s.ref[i[1]] = v
                if not empty:
                    while True:
                        m = s.tag.match(s.t, s.p)
                        if m[1]: s.p = m.end(); break
                        e = s.t.index('</key>', m.end()); k = s.t[m.end():e]; s.p = e + 6; v[k] = s.val()
            elif n == 'array':
                v = []
                if i: s.ref[i[1]] = v
                if not empty:
                    while True:
                        m = s.tag.match(s.t, s.p)
                        if m[1]: s.p = m.end(); break
                        v.append(s.val())
            elif n in ('true', 'false'): v = n == 'true'
            else:
                if empty: x = ''
                else: e = s.t.index(f'</{n}>', s.p); x = s.t[s.p:e]; s.p = e + len(n) + 3
                if n == 'integer': v = int(x, 0)
                elif n == 'data': import base64; v = base64.b64decode(x)
                else: v = x.replace('&lt;', '<').replace('&gt;', '>').replace('&quot;', '"').replace('&amp;', '&')
            if i: s.ref[i[1]] = v
            return v
    d = P(raw_t).val(); out = {}
    for k in d['_PrelinkInfoDictionary']:
        a = k.get('_PrelinkExecutableLoadAddr')
        if a:
            seg, sym = macho(K, v2o(a)); out[k['CFBundleIdentifier']] = dict(addr=a, end=max(s[1] + s[2] for s in seg), segs=seg, sym=sym, info=k)
        else: out[k['CFBundleIdentifier']] = dict(addr=None, info=k)
    return out
def pointers(k):
    """(address, value) of each word of a kext's data that points into the kernel or a kext"""
    for s in k['segs']:
        for x in s[5]:
            if x[0] in ('__nl_symbol_ptr', '__const', '__data', '__mod_init_func', '__mod_term_func'):
                o = v2o(x[2]); 
                for i in range(0, x[3] & ~3, 4):
                    w = struct.unpack_from('<I', K, o + i)[0]
                    if 0x80001000 <= w < 0x81b11000: yield x[0], x[2] + i, w
