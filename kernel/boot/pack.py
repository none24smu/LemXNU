#!/usr/bin/env python3
"""Make the image LK and QEMU start: shim + XNU + Apple-style device trees + RAM disk.
pack.py OUT [--disk FILE] [--args 'boot args'] [--dtb WATCH.dtb]"""
import argparse, os, struct, subprocess, sys
from pathlib import Path
K = Path(__file__).resolve().parent.parent; O = K / 'out'; O.mkdir(exist_ok=True)
ap = argparse.ArgumentParser(); ap.add_argument('out'); ap.add_argument('--disk'); ap.add_argument('--dtb')
ap.add_argument('--kernel', default=str(K / 'xnu/BUILD/obj/DEVELOPMENT_ARM_MT6739/mach.development.mt6739.unstripped'))
ap.add_argument('--kexts', help="Apple's, from the Series 3 kernelcache: IOSurface,IOHIDFamily,com.apple...")
ap.add_argument('--mem', type=int, default=320, help='MB for XNU')
ap.add_argument('--args', default='-v serial=3 debug=0x14e cpus=1 wdt=-1 keepsyms=1')
a = ap.parse_args()

# --- the kernel, flat from virt 0x80000000
d = Path(a.kernel).read_bytes(); VIRT = 0x80000000; img = bytearray(); entry = None; p = 28
for _ in range(struct.unpack_from('<I', d, 16)[0]):
    c, s = struct.unpack_from('<II', d, p)
    if c == 1:
        va, vs, fo, fs = struct.unpack_from('<4I', d, p + 24); o = va - VIRT
        if vs: img.extend(bytes(max(0, o + vs - len(img)))); img[o:o+fs] = d[fo:fo+fs]
    elif c == 5: entry = struct.unpack_from('<I', d, p + 16 + 15 * 4)[0]
    p += s
img.extend(bytes(-len(img) % 4096))
if a.kexts:
    sys.path.insert(0, str(K.parent / 'tools')); import kextlink
    kextlink.link(d, img, VIRT, [x if '.' in x else 'com.apple.iokit.' + x for x in a.kexts.split(',')])

# --- Apple's device tree format
def prop(k, v):
    if isinstance(v, str): v = v.encode() + b'\0'
    elif isinstance(v, int): v = struct.pack('<I', v)
    elif isinstance(v, (tuple, list)): v = struct.pack(f'<{len(v)}I', *v)
    return k.encode().ljust(32, b'\0') + struct.pack('<I', len(v)) + v + bytes(-len(v) % 4)
def node(name, props, kids=()):
    ps = [prop('name', name)] + [prop(k, v) for k, v in props.items()]
    return struct.pack('<II', len(ps), len(kids)) + b''.join(ps) + b''.join(kids)
SOC = 0x08000000
def apple_tree():
    """Apple's own tree for this watch (firmware/): its root's properties, and its top nodes as they are"""
    b = (K.parent / 'firmware/DeviceTree.n121bap.bin').read_bytes()
    def walk(p):
        np, nc = struct.unpack_from('<II', b, p); p += 8; props = {}; out = []
        for _ in range(np):
            k = b[p:p+32].split(b'\0')[0].decode(); n = struct.unpack_from('<I', b, p + 32)[0]; blank = n >> 31; n &= 0x7fffffff; v = b[p+36:p+36+n]; p += 36 + ((n + 3) & ~3)
            if blank: continue                          # (iBoot fills these in from the watch's own data)
            props[k] = v; out.append(prop(k, v))
        kids = []
        for _ in range(nc): k, raw, _k, p = walk(p); kids.append((k['name'].rstrip(b'\0').decode(), raw))
        return props, struct.pack('<II', len(out), nc) + b''.join(out) + b''.join(r for _, r in kids), kids, p
    props, _raw, kids, _ = walk(0); return props, dict(kids)
def tree(watch):
    gicd, gicr, uart = (0x0c000000, 0x0c080000, 0x5445f000) if watch else (0x08000000, 0x080a0000, 0x09000000)
    hz = 13000000 if watch else 62500000
    cpu = node('cpu0', {'device_type': 'cpu', 'state': 'running', 'reg': 0, 'cpu-id': 0, 'compatible': 'ARM,v7', 'timebase-frequency': hz, 'fixed-frequency': hz,
                        'bus-frequency': 100000000, 'memory-frequency': 100000000, 'peripheral-frequency': 26000000, 'clock-frequency': 1274000000})
    io = node('arm-io', {'device_type': 'mt6739-io', 'compatible': 'arm-io,mt6739', '#address-cells': 1, '#size-cells': 1, 'ranges': (0, SOC, 0x78000000), 'chip-revision': 0}, [
        node('gic', {'interrupt-controller': 'master', 'compatible': 'arm,gic-v3', 'reg': (gicd - SOC, 0x10000)}),
        node('timer', {'device_type': 'timer', 'compatible': 'arm,armv8-timer', 'reg': (gicr - SOC, 0x100000)}),
        node('uart0', {'device_type': 'uart', 'compatible': 'linux,ramoops' if watch else 'arm,pl011', 'reg': (uart - SOC, 0x40000 if watch else 0x1000)}),
        node('disp0', {'device_type': 'display-subsystem', 'compatible': 'lemx,framebuffer', 'dot-pitch': 302, 'display-default-color': 0}),
        *([node('toprgu', {'compatible': 'mediatek,toprgu', 'reg': (0x10007000 - SOC, 0x1000)})] if watch else [node('virtio', {'compatible': 'virtio,mmio'})])])
    chosen = node('chosen', {'random-seed': (0x5eed5eed,) * 16, 'debug-enabled': 1, 'display-scale': 2, 'display-rotation': 0, 'firmware-version': 'LEMX-shim-1', 'boot-args': ''}, [
        node('memory-map', {'DeviceTree': (0xad70add0, 0), **({'RAMDisk': (0xd15c0add, 0)} if a.disk else {})})])
    aprops, anodes = apple_tree(); apple_nodes = [anodes[n] for n in ('product',) if n in anodes]
    root = {k: v for k, v in aprops.items() if k in ('region-info', 'model-number', 'serial-number', 'platform-name', 'time-stamp', 'config-number', 'mlb-serial-number')}
    return node('device-tree', {'#address-cells': 1, '#size-cells': 1, 'compatible': ('N121bAP\0Watch3,4\0AppleARM\0').encode(), 'model': 'Watch3,4', 'device_type': 'bootrom',
                                'target-type': 'N121b', 'platform-name': 't8004', 'region-info': 'LL/A', 'model-number': 'MTF32', 'serial-number': 'LEMX00000001'},
                [chosen, node('cpus', {'#address-cells': 1, '#size-cells': 0}, [cpu]), node('defaults', {}), node('options', {}), io] + apple_nodes)

# --- the shim
def sh(*c): subprocess.run(c, check=True)
B = K / 'boot'; T = ['-target', 'armv7a-none-eabi', '-mcpu=cortex-a7', '-mfloat-abi=soft', '-marm', '-ffreestanding', '-fno-builtin', '-mno-unaligned-access', '-O2', '-Wall']
sh('clang', *T, '-c', str(B / 'shim.c'), '-o', str(O / 'shim.o'))
def link(size):
    sh('ld.lld', '-T', str(B / 'shim.ld'), f'--defsym=_file_size={size}', '-o', str(O / 'shim.elf'), str(O / 'shim.o'))
    sh('llvm-objcopy', '-O', 'binary', str(O / 'shim.elf'), str(O / 'shim.bin')); return (O / 'shim.bin').read_bytes()
n = len(link(0)); n += -n % 16
parts = [bytes(img), tree(False), tree(True), Path(a.disk).read_bytes() if a.disk else b'']
at = (n + 13 * 4 + 256 + 4095) & ~4095; offs = []
for x in parts: offs.append(at); at += (len(x) + 4095) & ~4095
total = at; shim = link(total); assert len(shim) <= n
head = struct.pack('<13I', 0x584e5521, offs[0], len(parts[0]), entry, VIRT, offs[1], offs[2], len(parts[1]), len(parts[2]), offs[3], len(parts[3]), total, a.mem << 20) + a.args.encode().ljust(256, b'\0')
out = bytearray(total); out[:len(shim)] = shim; out[n:n+len(head)] = head
for o, x in zip(offs, parts): out[o:o+len(x)] = x
if a.dtb: out += Path(a.dtb).read_bytes()
Path(a.out).write_bytes(out); print(f'{a.out}: {len(out)} bytes, kernel {len(img)}, entry {entry:#x}, args "{a.args}"')
