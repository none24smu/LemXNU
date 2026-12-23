#!/bin/bash
# The new system and kernel onto the watch: update-watch.sh. From wherever it is: watchOS with the USB link (tools/w), fastboot, or TWRP.
# Nothing is started unless both read back right. Writes: userdata, boot, and the note in para.
cd "$(dirname "$0")/.."; . env.sh; . tools/watch.sh; IMG=kernel/out/boot-install.img; say() { echo "### $(date +%T) $*"; }
say "waiting for the watch"
until [ -n "$(fastboot devices)" ] || adb devices | sed -n 2p | grep -q recovery; do W_WAIT=0 tools/w '!fastboot' 2>/dev/null; sleep 1; done
if [ -n "$(fastboot devices)" ]; then say "fastboot: on to TWRP"; fastboot oem reboot-recovery; fi
wait_for recovery 150 || { say "FAILED: no TWRP"; exit 1; }; sleep 8
note | head -1                                     # whatever goes wrong from here: TWRP again
adb exec-out 'cat /sys/fs/pstore/console-ramoops* 2>/dev/null' > kernel/logs/watch-$(date +%m%d-%H%M).log
say "system"; python3 tools/put-system.py kernel/out/root.img || { say "FAILED: system"; exit 1; }
say "start image"; W=$(sha256sum < $IMG | cut -c1-64); N=$(( $(stat -c %s $IMG) / 2048 )); S=$(mktemp -d); split -b 1000000 -d -a 3 $IMG $S/b
[ "$(adb shell readlink -f '/dev/block/platform/*/by-name/boot')" = /dev/block/mmcblk0p25 ] || { say "FAILED: boot is not where it was"; exit 1; }
adb shell 'rm -f /tmp/b[0-9]* /tmp/boot.img'
for p in $S/b*; do for t in 1 2 3 4 5; do timeout 10 adb push $p /tmp/$(basename $p) >/dev/null 2>&1 && break; adb reconnect >/dev/null; sleep 4; done; done
adb shell 'cat /tmp/b[0-9]* > /tmp/boot.img; rm /tmp/b[0-9]*'; rm -r $S
[ "$(adb shell sha256sum /tmp/boot.img | cut -c1-64)" = "$W" ] || { say "FAILED: the copy is damaged; boot is untouched"; exit 1; }
adb shell 'dd if=/tmp/boot.img of=/dev/block/mmcblk0p25 bs=2048 2>/dev/null; sync; echo 3 > /proc/sys/vm/drop_caches'
[ "$(adb shell "dd if=/dev/block/mmcblk0p25 bs=2048 count=$N 2>/dev/null | sha256sum" | cut -c1-64)" = "$W" ] || { say "FAILED: boot does not read back right"; exit 1; }
adb shell 'dd if=/dev/zero of=/dev/block/mmcblk0p3 bs=512 count=1 2>/dev/null; sync'
say "both are on the watch and right; starting watchOS"; timeout 10 adb reboot
for i in $(seq 1 90); do sleep 1; [ -n "$(fastboot devices)" ] && { say "FAILED: the start was not good, fastboot"; exit 1; }; lsusb | grep -q 0e8d:4c58 && { say "THE LINK IS UP after $i s"; exit 0; }; done
say "FAILED: no link after 90 s"; exit 1
