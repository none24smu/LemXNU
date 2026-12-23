/*
 * /dev/lemxtouch: the watch's touch screen (ITE IT7250 on I2C bus 0, address 0x46) as events for userland/lemxtouchd.c.
 * Boot-arg faketap=SECONDS: no hardware; from then on a tap, then a swipe up, every few seconds (fakex=, fakey= the tap's place).
 */
#include <sys/param.h>
#include <sys/systm.h>
#include <sys/conf.h>
#include <sys/uio.h>
#include <sys/proc.h>
#include <miscfs/devfs/devfs.h>
#include <kern/thread.h>
#include <pexpert/pexpert.h>
extern void IOSleep(unsigned milliseconds);

struct lemx_event { uint8_t type, down; uint16_t x, y, code; };
#define RING 64
static struct lemx_event ring[RING];
static volatile unsigned head, tail;
static lck_grp_t *grp;
static lck_mtx_t *lock;

void lemxtouch_init(void);
extern void lemxtouch_hw_init(void);
void lemxtouch_post(uint8_t type, uint8_t down, uint16_t x, uint16_t y, uint16_t code);


extern volatile int lemx_dark;          /* LEMXDisplay.cpp: watchOS has switched the screen off */

void
lemxtouch_post(uint8_t type, uint8_t down, uint16_t x, uint16_t y, uint16_t code)
{
	static int waking;

	lck_mtx_lock(lock);
	if (type == 0 && (waking || (lemx_dark && down))) {
		/* a finger on the dark screen: the button, as that is what wakes it; nothing else until it is lifted */
		int before = waking;

		waking = down;
		if (before == waking) {
			lck_mtx_unlock(lock);
			return;
		}
		type = 1;
		code = 1;
	}
	if (head - tail < RING) {
		ring[head++ % RING] = (struct lemx_event){ type, down, x, y, code };
	}
	lck_mtx_unlock(lock);
	wakeup((void *)&head);
}

static int
touch_open(__unused dev_t d, __unused int flags, __unused int type, __unused struct proc *p)
{
	return 0;
}

static int
touch_read(__unused dev_t d, struct uio *uio, __unused int flags)
{
	int error = 0;

	lck_mtx_lock(lock);
	while (head == tail && error == 0) {
		error = msleep((void *)&head, lock, PZERO | PCATCH, "lemxtouch", NULL);
	}
	while (error == 0 && head != tail && uio_resid(uio) >= (user_ssize_t)sizeof(ring[0])) {
		struct lemx_event e = ring[tail++ % RING];
		error = uiomove((caddr_t)&e, sizeof(e), uio);
	}
	lck_mtx_unlock(lock);
	return error;
}

static struct cdevsw touch_sw = {
	.d_open = touch_open, .d_close = touch_open, .d_read = touch_read, .d_write = eno_rdwrt, .d_ioctl = eno_ioctl,
	.d_stop = eno_stop, .d_reset = eno_reset, .d_select = eno_select, .d_mmap = eno_mmap, .d_strategy = eno_strat,
};

static void
fake(void *arg, __unused wait_result_t w)
{
	uint32_t seconds = (uint32_t)(uintptr_t)arg, x = 60, y = 150;

	PE_parse_boot_argn("fakex", &x, sizeof(x));
	PE_parse_boot_argn("fakey", &y, sizeof(y));
	IOSleep(seconds * 1000);
	for (;;) {
		printf("lemxtouch: tap at %u,%u\n", x, y);
		lemxtouch_post(0, 1, x, y, 0);
		IOSleep(80);
		lemxtouch_post(0, 0, x, y, 0);
		IOSleep(25000);
		printf("lemxtouch: button\n");
		lemxtouch_post(1, 1, 0, 0, 1);
		IOSleep(100);
		lemxtouch_post(1, 0, 0, 0, 1);
		IOSleep(25000);
		printf("lemxtouch: swipe up\n");
		for (int i = 0; i <= 12; i++) {
			lemxtouch_post(0, 1, 156, 385 - 25 * i, 0);
			IOSleep(20);
		}
		lemxtouch_post(0, 0, 156, 85, 0);
		IOSleep(25000);
	}
}

void
lemxtouch_init(void)
{
	uint32_t seconds = 0;
	thread_t t;
	int major;

	grp = lck_grp_alloc_init("lemxtouch", NULL);
	lock = lck_mtx_alloc_init(grp, NULL);
	major = cdevsw_add(-1, &touch_sw);
	if (major < 0 || devfs_make_node(makedev(major, 0), DEVFS_CHAR, UID_ROOT, GID_WHEEL, 0600, "lemxtouch") == NULL) {
		printf("lemxtouch: no device node\n");
		return;
	}
	lemxtouch_hw_init();
	if (PE_parse_boot_argn("faketap", &seconds, sizeof(seconds))) {
		kernel_thread_start(fake, (void *)(uintptr_t)seconds, &t);
		thread_deallocate(t);
	}
}
