/*
 * MediaTek MT6739 (LEMX watch) platform support: GICv3 through its CP15 interface and the ARM virtual timer.
 *
 * Apple's 32-bit chips raise the timer as an FIQ. A GICv3 gives a non-secure kernel IRQs only, so the timer (PPI 27)
 * comes through fleh_irq to mt6739_irq, which stands where Apple's AIC driver would be.
 * Device tree: the "master" interrupt-controller's reg is the distributor, the "timer" node's the redistributors.
 */
#include <pexpert/pexpert.h>
#include <pexpert/protos.h>
#include <pexpert/arm/protos.h>
#include <pexpert/arm/board_config.h>
#include <arm/machine_routines.h>
#include <kern/debug.h>
#include <pexpert/device_tree.h>
#include <kern/clock.h>

#ifdef ARM_BOARD_CLASS_MT6739

#define GIC_TIMER_INTID         27              /* CNTV, the virtual timer's PPI */
#define GIC_SPURIOUS            1020

#define GICD_CTLR               0x0000
#define GICD_CTLR_ARE_NS        (1u << 4)
#define GICD_CTLR_EN_G1NS       (1u << 1)
#define GICD_CTLR_RWP           (1u << 31)
#define GICR_WAKER              0x0014
#define GICR_WAKER_SLEEP        (1u << 1)
#define GICR_WAKER_ASLEEP       (1u << 2)
#define GICR_SGI                0x10000
#define GICR_IGROUPR0           (GICR_SGI + 0x080)
#define GICR_ISENABLER0         (GICR_SGI + 0x100)
#define GICR_ICENABLER0         (GICR_SGI + 0x180)
#define GICR_IPRIORITYR         (GICR_SGI + 0x400)

#define rd32(a)                 (*(volatile uint32_t *)(a))
#define wr32(a, v)              (*(volatile uint32_t *)(a) = (v))

#define cp15_read(op1, crn, crm, op2) ({ uint32_t _v; \
	__asm__ volatile ("mrc p15, " #op1 ", %0, " #crn ", " #crm ", " #op2 : "=r"(_v)); _v; })
#define cp15_write(op1, crn, crm, op2, v) \
	__asm__ volatile ("mcr p15, " #op1 ", %0, " #crn ", " #crm ", " #op2 "\n\tisb" :: "r"((uint32_t)(v)))

#define ICC_IAR1()              cp15_read(0, c12, c12, 0)
#define ICC_EOIR1(v)            cp15_write(0, c12, c12, 1, v)
#define ICC_SRE()               cp15_read(0, c12, c12, 5)
#define ICC_SRE_W(v)            cp15_write(0, c12, c12, 5, v)
#define ICC_IGRPEN1(v)          cp15_write(0, c12, c12, 7, v)
#define ICC_PMR(v)              cp15_write(0, c4, c6, 0, v)

extern void rtclock_intr(unsigned int);

static uint32_t mt6739_stray;

/*
 * The SoC's watchdog (TOPRGU), left running by LK: some 30 s without a kick, then the watch starts again from flash.
 * Kicked twice a second; for boot-arg lemxwdt=SECONDS only, if given: a trial ends by itself, whatever became of it.
 */
int lemx_watch;                         /* the real one: for later, when the device tree is gone */
static volatile uint32_t *mt6739_wdt;
static uint64_t mt6739_wdt_next, mt6739_wdt_step, mt6739_wdt_last;

static void
mt6739_wdt_kick(void)
{
	uint64_t now = mach_absolute_time();

	if (mt6739_wdt != NULL && now >= mt6739_wdt_next && (mt6739_wdt_last == 0 || now < mt6739_wdt_last)) {
		mt6739_wdt[2] = 0x1971;
		mt6739_wdt_next = now + mt6739_wdt_step;
	}
}

void mt6739_reset(void);
void
mt6739_reset(void)
{
	if (mt6739_wdt != NULL) {
		mt6739_wdt[5] = 0x1209;
	}
}

void mt6739_wdt_init(void);
void
mt6739_wdt_init(void)
{
	uint32_t seconds = 0;
	uint64_t hz = gPEClockFrequencyInfo.timebase_frequency_hz;

	DTEntry node;

	if (DTFindEntry("name", "toprgu", &node) != kSuccess) {
		return;                 /* QEMU */
	}
	lemx_watch = 1;
	PE_parse_boot_argn("lemxwdt", &seconds, sizeof(seconds));
	mt6739_wdt_step = hz / 2;
	mt6739_wdt_last = seconds ? mach_absolute_time() + seconds * hz : 0;
	mt6739_wdt = (volatile uint32_t *)ml_io_map(0x10007000, 0x1000);
	kprintf("mt6739: watchdog kept quiet %s %u\n", seconds ? "for seconds:" : "always", seconds);
}

static void
mt6739_irq(__unused void *target, __unused void *refcon, __unused void *nub, __unused int source)
{
	uint32_t id;

	while ((id = ICC_IAR1() & 0xffffff) < GIC_SPURIOUS) {
		if (id == GIC_TIMER_INTID) {
			mt6739_wdt_kick();
			rtclock_intr(0);
		} else if (mt6739_stray++ < 8) {
			kprintf("mt6739: interrupt %u with nobody to take it\n", id);
		}
		ICC_EOIR1(id);
	}
}

/* The boot CPU's side, and the distributor. gicd, gicr: mapped. */
void
mt6739_init_interrupts(vm_offset_t gicd, vm_offset_t gicr)
{
	int tries;

	wr32(gicd + GICD_CTLR, GICD_CTLR_ARE_NS | GICD_CTLR_EN_G1NS);
	for (tries = 0; tries < 100000 && (rd32(gicd + GICD_CTLR) & GICD_CTLR_RWP); tries++) {
	}
	wr32(gicr + GICR_WAKER, rd32(gicr + GICR_WAKER) & ~GICR_WAKER_SLEEP);
	for (tries = 0; tries < 100000 && (rd32(gicr + GICR_WAKER) & GICR_WAKER_ASLEEP); tries++) {
	}
	wr32(gicr + GICR_ICENABLER0, 0xffffffff);
	wr32(gicr + GICR_IGROUPR0, 0xffffffff);
	wr32(gicr + GICR_IPRIORITYR + (GIC_TIMER_INTID & ~3), 0xa0a0a0a0);
	wr32(gicr + GICR_ISENABLER0, 1u << GIC_TIMER_INTID);

	mt6739_wdt_init();
	ICC_SRE_W(ICC_SRE() | 1);
	ICC_PMR(0xff);
	ICC_IGRPEN1(1);

	ml_install_interrupt_handler(NULL, 0, NULL, (IOInterruptHandler)mt6739_irq, NULL);
	kprintf("mt6739: GICv3 ready, virtual timer on interrupt %u\n", GIC_TIMER_INTID);
}

/* where Apple's kexts are pointed for what this kernel, or the set of kexts, has not (tools/kextlink.py) */
void lemx_kext_missing(void);
void
lemx_kext_missing(void)
{
	panic("a kext called something that is not there, from %p", __builtin_return_address(0));
}

#endif /* ARM_BOARD_CLASS_MT6739 */
