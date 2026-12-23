# LemXNU

watchOS 6.3.1 (Apple Watch Series 3) on a Lemfo LEMX, a round Android smartwatch with a MediaTek MT6739.

It is a port of Apple's open source XNU kernel (xnu-6153.141.1) to that chip, with drivers for the watch's hardware, a small boot shim, and the
tools to put a system image together and install it. The watch starts watchOS from its own flash, without a computer.

<img src="docs/img/watch-face.png" width="320" alt="The watch face, in the emulator">

*The watch face, running on this kernel in QEMU.*

## Status

| | |
|---|---|
| Boot from flash | works |
| Display | works, software rendering, 312x390 scaled into the round panel |
| Touch, button | work; a tap or the button wakes the screen |
| Storage (eMMC) | works; writes are saved as snapshots behind the system image |
| Clock | works |
| Battery level, charging | written, being tested on the watch |
| USB link (live log, files, restart) | written, being tested on the watch |
| CPU | one of the four cores |
| Bluetooth, pairing, Wi-Fi, sound, sensors | not supported |

Without pairing and Apple's secure hardware there is no iCloud, Apple Pay or App Store.

## Layout

| | |
|---|---|
| `kernel/src` | new kernel files: drivers, platform code, replacements for Apple's closed parts |
| `kernel/patches` | changes to existing XNU, HFS and libdispatch files |
| `kernel/boot` | boot shim, image packer, scripts for QEMU and the watch |
| `userland` | helpers that run inside watchOS: touch input, log and file access |
| `tools` | firmware extraction, image building, kext linking, flashing, debugging |
| `docs` | [hardware](docs/hardware.md), [building](docs/building.md), [how it works](docs/design.md) |

## You need your own firmware

No Apple or vendor files are in this repository. You need a watchOS 6.3.1 (17U224) update for Watch3,4 and your watch's stock firmware.

## Warning

Installing replaces Android and erases the watch. Back up every partition first, have a working recovery
([TWRP for the LEMX](https://github.com/none24smu/Lemfo-LemX-TWRP)), and never write to `preloader`, `lk`, `tee`, `nvram`, `nvdata`, `proinfo` or
`protect1/2`.

## Credits

- Apple's [xnu](https://github.com/apple-oss-distributions/xnu), hfs, libdispatch, libplatform and libpthread
- [HakiOS](https://github.com/oosexgang/hackios-xnu-kernel): the AMFI and Sandbox replacements, the crypto code and the platform expert started from theirs

Not affiliated with Apple. Licences: see [NOTICE](NOTICE).
