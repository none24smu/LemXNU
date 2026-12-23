#!/bin/bash
# Programs of ours for the watch: build.sh NAME... (NAME.c -> out/NAME), against the update RAM disk's libSystem
cd "$(dirname "$0")"; . ../env.sh; K=$WATCHOS_WS/kernel; export PATH=$K/deps/host/bin:$PATH; mkdir -p out
L=$WATCHOS_WS/firmware/ramdisk/GraceUpdate17U224.armv7kSURamDisk/usr/lib
for n in "$@"; do clang -target armv7k-apple-watchos6.3 -isysroot $K/deps/theos-sdks/iPhoneOS13.7.sdk -Os -Wall -Wno-incompatible-sysroot -c $n.c -o out/$n.o &&
 arm-apple-darwin11-ld -arch armv7k -watchos_version_min 6.3 -dylib_file /usr/lib/libSystem.B.dylib:$L/libSystem.B.dylib $(for d in $L/system/*.dylib; do echo -dylib_file /usr/lib/system/$(basename $d):$d; done) -e _main -o out/$n out/$n.o $L/libSystem.B.dylib 2>&1 | grep -v "directory not found"; cp out/$n out/$n.unsigned; python3 ../tools/adhoc.py out/$n com.lemx.$n $([ -f $n.ent ] && echo $n.ent); file out/$n | cut -c1-120; done
