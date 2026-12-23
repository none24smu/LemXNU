#!/bin/bash
# Boot the packed kernel on an emulated 32-bit Cortex-A7 with a GICv3: qemu.sh [seconds] [more qemu options]
K=$(cd "$(dirname "$0")/.." && pwd); . "$K/../env.sh"; S=${1:-15}; shift
rm -f $K/out/serial.txt; timeout $S qemu-system-arm -L "$QEMU_DATA" -M virt,gic-version=3,highmem=off,virtualization=on -cpu cortex-a7 -smp 1 -m 1024 -nic none -display none -monitor none \
  -serial file:$K/out/serial.txt -global virtio-mmio.force-legacy=false $QEMU_EXTRA -kernel $K/out/xnu.img "$@" 2>$K/out/qemu.err; grep -v "terminating on" $K/out/qemu.err; cat $K/out/serial.txt
