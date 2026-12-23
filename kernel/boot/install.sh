#!/bin/bash
# The image for the watch's boot partition: starts by itself, no computer near. install.sh -> out/boot-install.img (writes nothing to the watch)
K=$(cd "$(dirname "$0")/.." && pwd); . "$K/../env.sh"; cd "$K"; N=$(( $(stat -c %s out/root.img) / 512 ))
python3 boot/pack.py out/xnu-install.img --dtb ../device/stock0.dtb --mem 672 --kexts IOSurface,IOHIDFamily --args "-v serial=3 debug=0x14e cpus=1 wdt=-1 rd=ld0 ld=mmc ldat=6782976 ldsectors=$N nulllog=1 ldsave=60 lemxboot=1 ${INSTALL_ARGS}" || exit 1
python3 - <<'P'
import struct
k = open('out/xnu-install.img', 'rb').read(); P = 2048
start, end = struct.unpack_from('<II', k, 0x28); assert k[0x24:0x28] == b'\x18\x28\x6f\x01' and k[end-start:end-start+4] == b'\xd0\x0d\xfe\xed'
KA = 0x40008000; assert KA + len(k) < 0x44000000                     # addresses as in the stock image
rd = b'\0' * 2048; pad = lambda b: b + b'\0' * (-len(b) % P)
h = b'ANDROID!' + struct.pack('<10I', len(k), KA, len(rd), 0x45000000, 0, 0x40f00000, 0x44000000, P, 0, 0) + b'watchOS'.ljust(16, b'\0') + b'bootopt=64S3,32S1,32S1'.ljust(512, b'\0')
o = pad(pad(h) + pad(k) + pad(rd)); assert len(o) <= 24 << 20, 'larger than the partition'
open('out/boot-install.img', 'wb').write(o); print('image', len(o), 'of', 24 << 20)
P
