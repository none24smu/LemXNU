# Building

Linux, x86-64. The scripts expect these next to them; none of it is in the repository:

| | |
|---|---|
| `toolchain/` | LLVM 18, bison, flex, QEMU, and [cctools-port](https://github.com/tpoechtrager/cctools-port) for `arm-apple-darwin11`; `env.sh` has the paths |
| `kernel/deps/host/bin` | links to the cctools programs under their plain names, and `migcom` from [bootstrap_cmds](https://github.com/markmentovai/bootstrap_cmds) |
| `firmware/ota.zip` | the watchOS 6.3.1 update for Watch3,4 |
| `firmware/kernelcache.macho`, `DeviceTree.n121bap.bin` | from that update, unwrapped with `tools/im4p.py` |
| `device/stock0.dtb` | the watch's device tree: `tools/extract_dtb.py boot.img device/stock` |

There is no one-step setup for the toolchain yet.

```sh
kernel/prepare.sh                      # sources, at pinned versions, with the changes applied
kernel/build.sh -j8                    # exports the headers; the link needs the next step
kernel/libs.sh && kernel/hfs.sh        # static libraries the kernel links
kernel/build.sh -j8
tools/extract_rootfs.py firmware/ota.zip rootfs firmware/full-manifest.tsv
userland/install.sh
```

The build ends with an error in the dSYM step, after the kernel has been linked. That is harmless.

## Changes to the system

Two edits to the shared cache in `rootfs/`: `maxSlide` is lowered so that it fits in memory, and `PBNanoSetupNeedsToRun` (offset 0x15bfae5c)
returns 0, which skips the pairing screen. Nothing is made to look activated.

## Running

```sh
IMAGE=1 KEXTS=IOSurface,IOHIDFamily RW=new RUN=boot/shots.sh kernel/boot/full.sh 480   # QEMU, with screenshots; also makes the image
kernel/boot/run.sh 600                                                                # on the watch from RAM, for 600 seconds
kernel/boot/install.sh && tools/update-watch.sh                                       # install; erases Android
```

The first start of a new image takes several minutes, later ones two to three.
