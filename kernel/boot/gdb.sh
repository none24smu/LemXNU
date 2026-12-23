#!/bin/bash
# Boot under gdb: gdb.sh FUNCTION [gdb commands...]: stops at FUNCTION, runs the commands
K=$(cd "$(dirname "$0")/.." && pwd); . "$K/../env.sh"; A=$("$K/deps/host/bin/nm" "$K/xnu/BUILD/obj/DEVELOPMENT_ARM_MT6739/mach.development.mt6739.unstripped" | awk -v f="_$1" '$3==f{print "0x"$1; exit}'); shift
qemu-system-arm -L "$QEMU_DATA" -M virt,gic-version=3,highmem=off,virtualization=on -cpu cortex-a7 -smp 1 -m 1024 -nic none -display none -monitor none -serial file:$K/out/gdbserial.txt -global virtio-mmio.force-legacy=false $QEMU_EXTRA -kernel $K/out/xnu.img -S -gdb tcp::3344 2>/dev/null & Q=$!
c=(-ex "set architecture arm" -ex "set pagination off" -ex "target remote :3344" -ex "hbreak *$A" -ex "continue"); for x in "$@"; do c+=(-ex "$x"); done
timeout ${T:-25} gdb-multiarch -q -nx -batch "${c[@]}" 2>&1 | python3 "$K/sym.py"; kill $Q 2>/dev/null
