#!/bin/bash
# The system on the watch's userdata, started from TWRP, the kernel from RAM: run.sh SECONDS [boot-args]
# (672 MB: from 0x6a000000 on it is the modem's, which writes there: memtest, 22 December)
# After SECONDS the watchdog is no longer kept quiet: some 30 s later the watch starts again, into TWRP. Then boot/watchlog.sh.
K=$(cd "$(dirname "$0")/.." && pwd); N=$(( $(stat -c %s $K/out/root.img) / 512 ))
exec $K/boot/watch.sh --mem 672 --kexts IOSurface,IOHIDFamily --args "-v serial=3 debug=0x14e cpus=1 wdt=-1 rd=ld0 ld=mmc ldat=6782976 ldsectors=$N nulllog=1 ldsave=60 epoch=$(( $(date +%s) + 40 )) lemxwdt=${1:-300} $2"
