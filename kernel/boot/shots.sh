#!/bin/bash
# As screen.sh, with a picture every minute: shots.sh SECONDS -> out/shot-1.png, -2, ... (all the same: only the last kept)
K=$(cd "$(dirname "$0")/.." && pwd); . "$K/../env.sh"; rm -f $K/out/shot-* $K/out/serial.txt; S=${SHOT:-60}; N=$(( ${1:-600} / S ))
( for i in $(seq 1 $N); do sleep $S; echo "pmemsave 0x7f830000 1638400 \"$K/out/shot-$i.raw\""; done; sleep 2; echo quit ) | qemu-system-arm -L "$QEMU_DATA" -M virt,gic-version=3,highmem=off,virtualization=on -cpu cortex-a7 -smp 1 -m 1024 -nic none -display none -monitor stdio -serial file:$K/out/serial.txt -global virtio-mmio.force-legacy=false $QEMU_EXTRA -kernel $K/out/xnu.img >/dev/null 2>&1
