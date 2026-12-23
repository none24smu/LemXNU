#!/bin/bash
# Build xnu-6153 for 32-bit ARM on Linux: kernel/build.sh [make args]. Log: kernel/logs/make.log
set -o pipefail
K=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd); . "$K/../env.sh"; D=$K/deps
export PATH=$D/host/bin:$PATH XNU_SDK_VERSION=6.3 XNU_SDK_PATH=$D/sdk XNU_PLATFORM_PATH=$D/Platforms/WatchOS.platform
if [ ! -d "$D/sdk/usr/include" ]; then
  mkdir -p "$XNU_PLATFORM_PATH"; cp -rs "$D/theos-sdks/iPhoneOS13.7.sdk" "$D/sdk"
  SL=$D/sdk/usr/local; mkdir -p $SL/include/kernel/os $SL/include/os $SL/lib/kernel $SL/libexec
  cp $D/AvailabilityVersions/availability.pl $SL/libexec/; chmod +x $SL/libexec/availability.pl
  unifdef -DOS_FIREHOSE_SPI=1 -DKERNEL=1 $D/libdispatch/os/firehose_buffer_private.h > $SL/include/kernel/os/firehose_buffer_private.h
  cp $D/libdispatch/src/firehose/firehose_types.defs $SL/include/kernel/os/
fi
HOST_CC="clang -include $D/hostinc/hostcompat.h -I$D/hostinc -I$WATCHOS_WS/toolchain/root/usr/include -Wno-unused-command-line-argument -Wno-error=implicit-function-declaration -w"
cd "$K/xnu" && make DEFAULT_TARGET=build SDKROOT=watchos PLATFORM=WatchOS ARCH_CONFIGS=ARM MACHINE_CONFIGS=${MACHINE:-MT6739} KERNEL_CONFIGS=${CONFIG:-DEVELOPMENT} \
  RC_DARWIN_KERNEL_VERSION=19.6.0 BUILD_WERROR=0 BUILD_LTO=0 DO_CTFMERGE=0 DO_CTFCONVERT=0 BUILD_DSYM=0 PLUTIL=plutil HOST_CC="$HOST_CC" \
  HOST_FLEX=flex HOST_BISON=bison HOST_GM4=m4 CC=xnu-clang CXX=xnu-clang++ IIG=iig LOGCOLORS=n ARCH_STRING_FOR_CURRENT_MACHINE_CONFIG=armv7k SHELL=/bin/bash "$@" 2>&1 | tee "$K/logs/make.log"
