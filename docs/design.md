# How it works

**Boot.** The image looks like an ARM Linux zImage. The loader starts `boot/shim.c`, which stands in for iBoot: it moves XNU into place, builds
the boot arguments and hands over an Apple device tree. Each start sets the fastboot flag and the running system clears it, so a failed start
ends in fastboot. Holding the button for five seconds gets there too.

**Closed parts.** Apple's AMFI, Sandbox, corecrypto and platform kexts are not open source; small replacements take their place. They are there
to make the system run and are not a security boundary. IOSurface and IOHIDFamily are Apple's own, linked from the Series 3 kernelcache by
`tools/kextlink.py`.

**Display.** `LEMXDisplay.cpp` answers the IOMobileFramebuffer calls and blends the layers onto the panel's framebuffer.

**Input.** `lemxtouch_hw.c` polls the touch chip and the button. `lemxtouchd` turns the events into HID devices. When watchOS has switched the
screen off, a tap is sent as the button, because that is what wakes it.

**Disk.** The system image is read-only. Changed pages are kept in memory and written as whole snapshots behind the image every minute, so an
interrupted write leaves the previous one intact.

**Battery.** Readings go to powerd through `LEMXBattery.cpp`. Charging is limited to 450 mA and 4.3 V, between 5 and 44 degrees.

**USB.** While watchOS runs, the watch is a USB device with a live log and a command channel. On the computer:

```sh
tools/w listen          # live log
tools/w log on          # add the system's own log
tools/w get PATH FILE
tools/w '!fastboot'
```
