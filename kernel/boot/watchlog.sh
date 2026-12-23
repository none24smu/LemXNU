#!/bin/bash
# After a run: wait for Android, fetch the kept log
K=$(cd "$(dirname "$0")/.." && pwd); for i in $(seq 1 ${1:-55}); do [ "$(adb devices | sed -n 2p | awk '{print $2}')" = device ] && s=$(adb exec-out 'cat /sys/fs/pstore/console-ramoops' 2>/dev/null | head -c 20 | wc -c) && [ "$s" -gt 0 ] && break; sleep 1; done
echo "back $(date +%T)"; adb shell getprop ro.boot.bootreason; adb exec-out 'cat /sys/fs/pstore/console-ramoops' > $K/out/watch.log; wc -c $K/out/watch.log; tr -d '\r' < $K/out/watch.log | head -c ${2:-5000}
