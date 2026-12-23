# source me: the watch's ways in. to_twrp: from Android; note: next starts are recovery (LK reads "boot-recovery" at the start of para)
wait_for() { for i in $(seq 1 ${2:-90}); do adb devices | sed -n 2p | grep -q "$1" && return 0; sleep 1; done; return 1; }
note() { printf 'boot-recovery\0' > /tmp/lemx-bcb; dd if=/dev/zero bs=1 count=498 >> /tmp/lemx-bcb 2>/dev/null; adb push /tmp/lemx-bcb /tmp/bcb >/dev/null; adb shell 'dd if=/tmp/bcb of=/dev/block/mmcblk0p3 bs=512 count=1 && sync; echo 3 > /proc/sys/vm/drop_caches; dd if=/dev/block/mmcblk0p3 bs=16 count=1 2>/dev/null | xxd'; }
to_twrp() { adb devices | sed -n 2p | grep -q recovery || { adb reboot recovery; sleep 8; wait_for recovery; sleep 6; }; adb devices | sed -n 2p; }
