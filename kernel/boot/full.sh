#!/bin/bash
# The full system in QEMU: full.sh SECONDS [boot-args]; IMAGE=1 makes the disk image again first
K=$(cd "$(dirname "$0")/.." && pwd); . "$K/../env.sh"; cd "$K"
[ -n "$IMAGE" ] && python3 ../tools/mkhfs.py ../rootfs out/root.img --manifest ../firmware/full-manifest.tsv --free 700 --overlay ../userland/overlay
python3 boot/pack.py out/xnu.img --mem 768 ${KEXTS:+--kexts $KEXTS} --args "-v serial=3 debug=0x14e cpus=1 wdt=-1 rd=ld0 ld=virtio nulllog=1 ${RW:+ldsave=30 ldsectors=$(( $(stat -c %s out/root.img) / 512 ))} $2" | grep kexts
# RW=1: a copy with room for saves (ldsave=), kept from run to run; RW=new: a fresh copy
D=$K/out/root.img; RO=,readonly=on; if [ -n "$RW" ]; then D=$K/out/rw.img; RO=; [ "$RW" = new ] && { cp --reflink=auto out/root.img $D; truncate -s 11G $D; }; fi
export QEMU_EXTRA="-drive file=$D,if=none,id=d,format=raw$RO -device virtio-blk-device,drive=d"
${RUN:-boot/qemu.sh} $1 > out/run.txt; wc -l out/serial.txt
