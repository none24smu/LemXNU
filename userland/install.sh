#!/bin/bash
# Build the helpers and put them in overlay/, under the names and signatures launchd expects.
# keybagd.apple is Apple's own keybagd, taken from your copy of the system.
set -e; cd "$(dirname "$0")"; O=overlay; mkdir -p $O/usr/libexec $O/sbin
./build.sh lemxshd lemxtouchd lemx_keybagd lemx_mount
cp out/lemxshd out/lemxtouchd $O/usr/libexec/
sign() { cp out/$1.unsigned $O/$2; python3 ../tools/adhoc.py $O/$2 $3; }
sign lemx_keybagd usr/libexec/keybagd com.apple.keybagd
sign lemx_mount sbin/mount com.apple.mount
sign lemx_mount sbin/fsck com.apple.fsck
cp ../rootfs/usr/libexec/keybagd $O/usr/libexec/keybagd.apple
