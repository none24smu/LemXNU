#!/bin/bash
# Start the kernel on the watch from RAM (nothing is written), wait for Android to come back, fetch the kept log.
# watch.sh [pack.py options]  -> out/watch.log
K=$(cd "$(dirname "$0")/.." && pwd); . "$K/../env.sh"; cd "$K" || exit 1
python3 boot/pack.py out/xnu-watch.img --dtb ../device/stock0.dtb "$@" || exit 1
python3 - <<'P' || exit 1
import struct
k = open('out/xnu-watch.img', 'rb').read(); P = 2048
start, end = struct.unpack_from('<II', k, 0x28); assert k[0x24:0x28] == b'\x18\x28\x6f\x01' and k[end-start:end-start+4] == b'\xd0\x0d\xfe\xed', 'LK would not find the device tree'
KA = 0x48000000; assert KA + len(k) < 0x4d000000 and end < 0x54000000 - 0x4d000000 and len(k) < 0x7f00000, 'too big'
rd = b'\0' * 2048; pad = lambda b: b + b'\0' * (-len(b) % P)
h = b'ANDROID!' + struct.pack('<10I', len(k), KA, len(rd), 0x45000000, 0, 0, 0x44000000, P, 0, 0) + b'xnu'.ljust(16, b'\0') + b'bootopt=64S3,32S1,32S1'.ljust(512, b'\0')
open('out/boot-watch.img', 'wb').write(pad(h) + pad(k) + pad(rd)); print('boot image', len(k))
P
if [ -z "$(timeout 3 fastboot devices)" ]; then
	# from TWRP: whatever happens next, the start after it is TWRP again
	adb devices | grep -q recovery && { . ../tools/watch.sh; note | grep -q 'boot-recovery' || { echo "the note for the boot loader was not kept"; exit 1; }; }
	adb reboot bootloader; for i in $(seq 1 25); do [ -n "$(timeout 2 fastboot devices 2>/dev/null)" ] && break; sleep 1; done; fi
timeout 5 fastboot getvar product 2>&1 | grep -q DMN640_36_N1 || { echo "not in fastboot"; exit 1; }
timeout 60 fastboot boot out/boot-watch.img 2>&1; echo "started $(date +%T)"
