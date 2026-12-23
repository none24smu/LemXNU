#!/bin/bash
# Apple's HFS+ (hfs-522) as part of the kernel: libhfs.a. Shows each file's first error.
K=$(cd "$(dirname "$0")" && pwd); . "$K/../env.sh"; D=$K/deps; export PATH=$D/host/bin:$PATH; X=$K/xnu; E=$X/BUILD/obj/EXPORT_HDRS; SL=$D/sdk/usr/local
O=$D/build/hfs; mkdir -p $O; HB=$WATCHOS_WS/upstream/hackios-xnu-kernel/kernel/deps/build/pthread/inc
F="-arch armv7k -c -O2 -mkernel -nostdinc -fno-builtin -fno-common -Wno-int-conversion -Wno-implicit-function-declaration -DKERNEL=1 -DKERNEL_PRIVATE=1 -DPRIVATE=1 -D__DARWIN_64_BIT_INO_T=1 -DAPPLE -DNeXT -DARM_BOARD_CONFIG_MT6739 -DHFS=1 -DJOURNALING=1 -DMACH_ASSERT=0 -include $D/hfsinc/lemx-hfs-config.h
 -I$E/osfmk -I$E/bsd -I$E/libkern -I$E/pexpert -I$E/iokit -I$E/security -I$E/san -I$X/EXTERNAL_HEADERS -I$HB -I$D/hfsinc -I$D/hfs/core -I$D/hfs"
one() { f=$1; o=$O/$(basename ${f%.*}).o; [ $o -nt $f ] && [ $o -nt $D/hfsinc/lemx-hfs-config.h ] && return; case $f in *.cpp) c="xnu-clang++ -std=gnu++1z -fno-rtti -fno-exceptions -fapple-kext";; *) c="xnu-clang -std=gnu11";; esac
  $c $F -o $o $f 2>$o.err || { rm -f $o; grep -m${N:-3} -E "error" $o.err | sed "s|$D/||;s|$X/||" | cut -c1-210; }; }
for f in $D/hfs/core/*.c $D/hfs/core/hfs_iokit.cpp; do case $f in *hfs_cprotect.c|*hfs_quota.c|*hfs_key_roll.c|*hfs_search.c) ;; *) one $f & ;; esac; done; wait
rm -f $SL/lib/kernel/libhfs.a; libtool -static -o $SL/lib/kernel/libhfs.a $O/*.o 2>&1 | grep -v "no symbols"; ls $O/*.o | wc -l
