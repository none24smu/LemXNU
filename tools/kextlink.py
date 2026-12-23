#!/usr/bin/env python3
"""Put Apple's compiled kexts of the Series 3 kernelcache (xnu-6153.144.28) into our kernel image (6153.141.1), at the
addresses they were linked for; what they take from the kernel, by name, is pointed at ours. Used by kernel/boot/pack.py."""
import collections, os, struct, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import kexts as A
PAGE = 0x1000; up = lambda v: (v + PAGE - 1) & ~(PAGE - 1)

def our_symbols(d):
    n = struct.unpack_from('<I', d, 16)[0]; p = 28; r = {}
    for _ in range(n):
        c, s = struct.unpack_from('<II', d, p)
        if c == 2:
            so, k, st, _x = struct.unpack_from('<4I', d, p + 8)
            for i in range(k):
                x, t, se, de, v = struct.unpack_from('<IBBHI', d, so + 12 * i)
                if t & 0xe == 0xe and not t & 0xe0:
                    name = d[st+x:d.find(b'\0', st + x)].decode('latin1')
                    if name not in r or t & 1: r[name] = v | (1 if de & 8 else 0)
        p += s
    return r

def xml(v):
    if isinstance(v, dict): return '<dict>' + ''.join(f'<key>{esc(k)}</key>{xml(x)}' for k, x in v.items()) + '</dict>'
    if isinstance(v, list): return '<array>' + ''.join(map(xml, v)) + '</array>'
    if v is True or v is False: return '<true/>' if v else '<false/>'
    if isinstance(v, int): return f'<integer size="64">{v:#x}</integer>'
    if isinstance(v, bytes): import base64; return f'<data>{base64.b64encode(v).decode()}</data>'
    return f'<string>{esc(v)}</string>'
def esc(s): return s.replace('&', '&amp;').replace('<', '&lt;').replace('>', '&gt;')

def link(kernel, img, virt, names, skip_personalities=(), say=print):
    """kernel: our Mach-O; img: its flat image from virt (a bytearray, changed and grown). Adds the kexts NAMES."""
    ks = A.kext_list(); ours = our_symbols(kernel); by = collections.defaultdict(list)
    for s, (v, t, d) in A.symbols().items(): by[v & ~1].append(s)
    inset = {n: ks[n] for n in names}; own = sorted((k['addr'], k['end'], n) for n, k in ks.items() if k['addr'])
    lo = min(k['addr'] for k in inset.values()); hi = max(k['end'] for k in inset.values())
    # our own segments: where the kernel's memory ends, without its symbol table
    segs = {}; n = struct.unpack_from('<I', kernel, 16)[0]; p = 28
    for _ in range(n):
        c, s = struct.unpack_from('<II', kernel, p)
        if c == 1: segs[kernel[p+8:p+24].rstrip(b'\0').decode()] = p
        elif c == 2: symtab = p
        elif c == 11: dysym = p
        p += s
    end = max(up(sum(struct.unpack_from('<II', kernel, q + 24))) for nme, q in segs.items() if nme not in ('__LINKEDIT', '__PRELINK_TEXT', '__PRELINK_INFO'))
    le = end; assert le + PAGE <= lo, f'our kernel ({end:#x}) reaches into the kexts ({lo:#x})'
    del img[le - virt:]; img.extend(bytes(hi - virt - len(img)))
    missing = collections.Counter(); outside = collections.Counter(); done = 0
    for name, k in inset.items():
        for sn, va, vs, fo, fs, secs in k['segs']:
            o = A.v2o(va); m = min(vs, fs); img[va-virt:va-virt+m] = A.K[o:o+m]
        for sec, a, w in A.pointers(k):
            if w < 0x8059b000:
                c = by.get(w & ~1)
                if not c: continue
                t = next((ours[s] for s in c if s in ours), None)
                if t is None: missing[(name.split('.')[-1], c[0])] += 1; t = ours['_lemx_kext_missing']
                struct.pack_into('<I', img, a - virt, t); done += 1
            elif w >= 0x80604000 and sec == '__nl_symbol_ptr':
                o = next((n2 for l, h, n2 in own if l <= w < h), None)
                if o and o not in inset: outside[(name.split('.')[-1], o.split('.')[-1])] += 1; struct.pack_into('<I', img, a - virt, ours['_lemx_kext_missing'])
    infos = []
    for n2, k in ks.items():
        if n2 in inset or n2.startswith('com.apple.kpi.') or n2.startswith('com.apple.iokit.IO') and not k['addr'] or n2 == '__kernel__':
            d = dict(k['info'])
            if n2 in skip_personalities: d.pop('IOKitPersonalities', None)
            if n2 == 'com.apple.iokit.IOHIDFamily':     # a touch screen by the HID book (userland/lemxtouchd.c); Apple's own need AppleMultitouch
                d['IOKitPersonalities'] = {**d.get('IOKitPersonalities', {}), **{f'LEMX touch {u}': {'CFBundleIdentifier': n2, 'IOClass': 'IOHIDEventDriver',
                    'IOProviderClass': 'IOHIDInterface', 'DeviceUsagePairs': [{'DeviceUsagePage': pg, 'DeviceUsage': u}]} for pg, u in ((13, 4), (12, 1))}}
            if n2 in inset: d['OSBundleLibraries'] = {x: y for x, y in d.get('OSBundleLibraries', {}).items() if x.startswith('com.apple.kpi.') or x in inset}
            elif k['addr']:
                for x in list(d):
                    if x.startswith('_Prelink'): del d[x]
            infos.append(d)
    t = xml({'_PrelinkInfoDictionary': infos}).encode() + b'\0'; at = up(hi)
    img.extend(bytes(at - virt - len(img))); img.extend(t); img.extend(bytes(-len(img) % PAGE))
    def seg(nme, va, vs):
        q = segs[nme] + 0x1000 - 0  # the header is at virt + 0x1000 in the flat image
        struct.pack_into('<II', img, q + 24, va, vs)
        for i in range(struct.unpack_from('<I', img, q + 48)[0]): struct.pack_into('<II', img, q + 56 + 68 * i + 32, va, len(t) if nme == '__PRELINK_INFO' else vs)
    seg('__LINKEDIT', le, PAGE); seg('__PRELINK_TEXT', lo, up(hi) - lo); seg('__PRELINK_INFO', at, up(len(t)))
    struct.pack_into('<4I', img, symtab + 0x1000 + 8, 0, 0, 0, 0)
    say(f'kexts: {len(inset)}, {done} references to the kernel; {len(missing)} names it has not: {[f"{a}:{b}" for a, b in list(missing)[:30]]}; to kexts left out: {dict(outside)}')
    return img
