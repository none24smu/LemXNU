# Hardware

| | Series 3 | LEMX |
|---|---|---|
| CPU | Apple S3, armv7k | 4x Cortex-A53, run in 32-bit mode |
| RAM | 768 MB at 0x80000000 | 1 GB at 0x40000000, 672 MB used |
| Interrupts | Apple AIC | GICv3, 0x0c000000 |
| Timer | Apple | ARM virtual timer, 13 MHz |
| Screen | 312x390 | 640x640, round; 572 lines visible |
| Storage | Apple NAND | eMMC, MSDC at 0x11230000 |
| USB | Synopsys OTG | MUSB at 0x11200000, PHY at 0x11cc0000 |
| Power chip | Apple PMU | MT6357, through pwrap at 0x1000d000 |

- **RAM:** 0x54400000-0x54800000 belongs to the firmware, and everything from 0x6a000000 to the modem. Both are left alone.
- **Screen:** the loader leaves a 32-bit framebuffer at 0x7f830000, 2560 bytes a line.
- **Touch:** ITE IT7250 on I2C bus 0 at address 0x46 (the stock device tree says 0x5d). Reset is GPIO 119, power is VLDO28.
- **Button:** MT6357 register 0x24, bit 1; 0 is pressed.
- **Battery:** MT6357 ADC and linear charger. The charger stops unless software resets its 32 second watchdog.
- **USB:** a bus reset does not clear the controller's device address; the driver has to.

## Boot loader

- `fastboot boot` starts 32-bit images only. They need a zImage header with a device tree behind it.
- "boot-recovery" at the start of `para` makes the next start go to recovery.
- Bit 13 of MT6357 register 0x5b4 makes the next start go to fastboot, once.
