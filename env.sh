# source env.sh
export WATCHOS_WS="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
_R="$WATCHOS_WS/toolchain/root/usr"
export PATH="$WATCHOS_WS/.venv/bin:$WATCHOS_WS/toolchain/cctools/bin:$_R/lib/llvm-18/bin:$_R/bin:$PATH"
export LD_LIBRARY_PATH="$_R/lib/x86_64-linux-gnu:$_R/lib/llvm-18/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
export XNU_SRC="$WATCHOS_WS/upstream/xnu-6153"
export LD_LIBRARY_PATH="$WATCHOS_WS/toolchain/cctools/lib:$LD_LIBRARY_PATH"
export QEMU_DATA="$_R/share/qemu"
unset _R
