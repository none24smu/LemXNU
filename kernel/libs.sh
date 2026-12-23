#!/bin/bash
# The kernel's own static libraries, from Apple's open libdispatch and libpthread, for armv7k
set -e; K=$(cd "$(dirname "$0")" && pwd); . "$K/../env.sh"; D=$K/deps; export PATH=$D/host/bin:$PATH
X=$K/xnu; E=$X/BUILD/obj/EXPORT_HDRS; SL=$D/sdk/usr/local; O=$D/build; mkdir -p $O; HB=$WATCHOS_WS/upstream/hackios-xnu-kernel/kernel/deps/build/pthread/inc
I="-I$E/osfmk -I$E/bsd -I$E/libkern -I$E/pexpert -I$E/iokit -I$E/security -I$E/san -I$X/EXTERNAL_HEADERS -I$HB"
F="-arch armv7k -c -Os -mkernel -nostdinc -fno-builtin -fno-common -Wno-int-conversion -Wno-implicit-function-declaration -DKERNEL=1 -DKERNEL_PRIVATE=1 -DPRIVATE=1 -D__DARWIN_64_BIT_INO_T=1 -DARM_BOARD_CONFIG_MT6739 -DAPPLE"
L=$D/libdispatch; xnu-clang $F -DDISPATCH_USE_DTRACE=0 -DOS_FIREHOSE_SPI=1 -DOS_ATOMIC_CONFIG_MEMORY_ORDER_DEPENDENCY=1 -DOS_ATOMIC_CONFIG_STARVATION_FREE_ONLY=0 -I$L -I$L/src -I$L/src/firehose -I$D/libplatform/private/os -I$D/libplatform/private $I -I$X/libkern/firehose -I$SL/include/kernel -o $O/firehose_buffer.o $L/src/firehose/firehose_buffer.c
rm -f $SL/lib/kernel/*.a; libtool -static -o $SL/lib/kernel/libfirehose_kernel.a $O/firehose_buffer.o
P=$D/libpthread; for f in kern_init kern_support kern_synch; do xnu-clang $F -D__PTHREAD_EXPOSE_INTERNALS__=1 -Dpthread_kern=pthread_kext_kern -Dcurrent_uthread=pthread_kext_current_uthread $I -I$P -I$P/include -I$P/private -idirafter $X/bsd -idirafter $D/sdk/usr/include -idirafter $D/inc -o $O/pthread_$f.o $P/kern/$f.c; done
libtool -static -o $SL/lib/kernel/libpthread_kext.a $O/pthread_kern_*.o; ls -l $SL/lib/kernel
# libcc_kext: the compiler's helper routines (64-bit division and the like), from LLVM's compiler-rt
B=$D/llvm-project/compiler-rt/lib/builtins; rm -rf $O/rt; mkdir -p $O/rt
for f in ashldi3 ashrdi3 lshrdi3 divdi3 divmoddi4 moddi3 muldi3 udivdi3 udivmoddi4 umoddi3 cmpdi2 ucmpdi2 clzdi2 ctzdi2 ffsdi2 popcountdi2 popcountsi2 negdi2 divsi3 udivsi3 modsi3 umodsi3 divmodsi4 udivmodsi4 bswapsi2 bswapdi2 paritydi2 paritysi2 fixdfdi fixunsdfdi floatdidf floatundidf; do
  xnu-clang -arch armv7k -c -Os -mkernel -ffreestanding -I$B -isystem $(clang -print-resource-dir)/include -isystem $D/theos-sdks/iPhoneOS13.7.sdk/usr/include -o $O/rt/$f.o $B/$f.c || echo "rt: $f not built"
done
libtool -static -o $SL/lib/kernel/libcc_kext.a $O/rt/*.o; ls $SL/lib/kernel
