#!/bin/bash
# Fetch the sources this port builds on, at the versions it was made with, and apply our changes.
# XNU_URL= overrides where XNU comes from (a local clone, for instance).
set -e
K=$(cd "$(dirname "$0")" && pwd); D=$K/deps; A=https://github.com/apple-oss-distributions; mkdir -p "$D"
get() { [ -d "$3/.git" ] && return; git init -q "$3"; git -C "$3" fetch -q --depth 1 "$1" "$2"; git -C "$3" checkout -q FETCH_HEAD; }

if [ ! -d "$K/xnu/.git" ]; then
	get "${XNU_URL:-$A/xnu}" 5cb76f887b8ac23dc3d7148ff12064726dff7413 "$K/xnu"      # xnu-6153.141.1
	cp -r "$K/src/." "$K/xnu/"
	git -C "$K/xnu" apply "$K/patches/xnu.patch"
fi
[ -n "$XNU_ONLY" ] && exit 0
while read -r name url commit; do echo "$name"; get "$url" "$commit" "$D/$name"; done <<L
AvailabilityVersions $A/AvailabilityVersions 8bd3774e67032d7a75a53df46664b4231829976e
hfs $A/hfs 129eb27875dc8197b55314672b97e72dffdc9c49
libdispatch $A/libdispatch 007e3cc2e720293070b6e93b6541595f601cc1d3
libplatform $A/libplatform 1989985f6372528981ce27ef0152c42b1ca71d2c
libpthread $A/libpthread 2b59ad9dc8e0840629200acd34a2251a9abcf900
llvm-project https://github.com/llvm/llvm-project c13b7485b87909fcf739f62cfa382b55407433c0
theos-sdks https://github.com/theos/sdks 0222fd5413cf4b9af096f37b4621afa2688572f7
L
get https://github.com/oosexgang/hackios-xnu-kernel af2c28996adea7dabcc63fe323a8170e1e8b9dd3 "$K/../upstream/hackios-xnu-kernel"
git -C "$D/hfs" apply "$K/patches/hfs.patch"
git -C "$D/libdispatch" apply "$K/patches/libdispatch.patch"
cp -r "$K"/support/{hfsinc,hostinc,inc,iig-impl} "$D/"
mkdir -p "$D/host/bin"; cp "$K"/support/bin/* "$D/host/bin/"
