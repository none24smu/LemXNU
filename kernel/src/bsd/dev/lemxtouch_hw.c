/*
 * The watch's touch screen and button, read by a thread: ITE IT7250 at 0x46 (the device tree's 0x5d is wrong, and the watch's own driver knows) on I2C bus 0 (11007000), the power key through
 * the MT6357 power chip. Sequences as in the watch's own 4.4 kernel (__mt_i2c_transfer, touch_event_handler, pwrap_wacs2_hal).
 * The battery too: the power chip measures it and charges it (battery(), below).
 * Written to: the bus's clock gate, the bus, GPIO 119 (the touch chip's reset, held high), and of the power chip VLDO28's enable,
 * the charger's registers and the requests to measure. Of the touch chip only its buffers are read: nothing here can change its firmware.
 */
#include <sys/param.h>
#include <sys/systm.h>
#include <kern/thread.h>
#include <kern/clock.h>
#include <machine/machine_routines.h>
#include <pexpert/pexpert.h>

extern void IOSleep(unsigned milliseconds);
extern vm_offset_t ml_io_map(vm_offset_t phys, vm_size_t size);
extern void lemxtouch_post(uint8_t type, uint8_t down, uint16_t x, uint16_t y, uint16_t code);
void lemxtouch_hw_init(void);
#include "lemxbattery.h"
extern int lemx_watch;                  /* pe_mt6739.c */
extern volatile uint32_t lemx_frames;   /* LEMXDisplay.cpp */

static lck_mtx_t *pmic_lock;            /* several threads: this one, USB's, the clock */
static vm_offset_t i2c, pwrap, gpio, infra;
#define R32(b, o)       (*(volatile uint32_t *)((b) + (o)))
#define I2C(o)          (*(volatile uint16_t *)(i2c + (o)))
#define TOUCH           0x46

static uint64_t
now_us(void)
{
	uint64_t ns;

	absolutetime_to_nanoseconds(mach_absolute_time(), &ns);
	return ns / 1000;
}

/* the power chip's registers: 0, or -1 */
static int
pmic_locked(int write, uint32_t reg, uint32_t value, uint32_t *out)
{
	uint64_t end = now_us() + 2000;
	uint32_t s;

	for (;;) {
		s = R32(pwrap, 0xc24);
		if ((s & 0x200000) && (s >> 16 & 7) == 0) {
			break;
		}
		if ((s >> 16 & 7) == 6) {
			R32(pwrap, 0xc28) = 1;
		}
		if (now_us() > end) {
			return -1;
		}
	}
	R32(pwrap, 0xc20) = (uint32_t)(write != 0) << 31 | (reg >> 1) << 16 | (value & 0xffff);
	__builtin_arm_dsb(0xf);
	if (write) {
		return 0;
	}
	while (((s = R32(pwrap, 0xc24)) >> 16 & 7) != 6) {
		if (now_us() > end) {
			return -1;
		}
	}
	*out = s & 0xffff;
	R32(pwrap, 0xc28) = 1;
	return 0;
}

static int
pmic(int write, uint32_t reg, uint32_t value, uint32_t *out)
{
	int r;

	if (pmic_lock == NULL) {
		return pmic_locked(write, reg, value, out);
	}
	lck_mtx_lock(pmic_lock);
	r = pmic_locked(write, reg, value, out);
	lck_mtx_unlock(pmic_lock);
	return r;
}
extern int lemx_pmic(int write, uint32_t reg, uint32_t value, uint32_t *out);
int
lemx_pmic(int write, uint32_t reg, uint32_t value, uint32_t *out)
{
	return pwrap ? pmic(write, reg, value, out) : -1;
}

/* n (at most 8) bytes of one of the touch chip's buffers: 0, or the controller's complaint */
static int
touch_read(uint8_t buffer, uint8_t *to, unsigned n)
{
	uint64_t end;
	uint16_t s;

	I2C(0x70) = 4;                  /* clock / 5 */
	I2C(0x10) = 0x3a;               /* acknowledge, turn round, repeated start */
	I2C(0x28) = 0x1800;
	I2C(0x40) = 3;
	I2C(0x20) = 0x000f;             /* 390 kHz */
	I2C(0x2c) = 0x000f;
	I2C(0x48) = 0;
	I2C(0x54) = 7;
	I2C(0x04) = TOUCH << 1;
	I2C(0x0c) = 7;
	I2C(0x38) = 1;
	I2C(0x08) = 0;                  /* no interrupt: it is looked at */
	I2C(0x14) = 1;
	I2C(0x6c) = (uint16_t)n;
	I2C(0x18) = 2;
	I2C(0x00) = buffer;
	__builtin_arm_dsb(0xf);
	I2C(0x24) = 1;
	for (end = now_us() + 5000; ((s = I2C(0x0c)) & 7) == 0;) {
		if (now_us() > end) {
			I2C(0x50) = 1;
			return 0x100;
		}
	}
	I2C(0x0c) = 7;
	if (s & 6) {
		I2C(0x50) = 1;
		return s;
	}
	for (unsigned i = 0; i < n; i++) {
		to[i] = (uint8_t)I2C(0x00);
	}
	return 0;
}

static void
rtc_go(void)
{
	uint64_t end = now_us() + 100000;
	uint32_t v = 0;

	pmic(1, 0x5c2, 1, NULL);
	while (pmic(0, 0x588, 0, &v) == 0 && (v & 0x40) && now_us() < end) {
	}
}

static void
rtc_write(uint32_t reg, uint32_t low)
{
	uint32_t v = 0;

	pmic(0, reg, 0, &v);
	pmic(1, reg, (v & 0xff00) | low, NULL);         /* the upper halves are LK's notes to itself */
}

/* the clock chip's time as seconds since 1970, 0 if it has none; given one, it is set to that first */
extern uint32_t lemx_clock(uint32_t set);
uint32_t
lemx_clock(uint32_t set)
{
	static const uint16_t reg[6] = { 0x592, 0x594, 0x596, 0x598, 0x59c, 0x59e };    /* seconds ... month, years since 1968 */
	uint32_t v[6], again = 0;

	if (!lemx_watch) {
		return 0;
	}
	if (pwrap == 0) {
		pwrap = ml_io_map(0x1000d000, 0x1000);
	}
	if (set != 0) {
		uint32_t days = set / 86400, z = days + 719468, era = z / 146097, doe = z % 146097;
		uint32_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365, doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
		uint32_t mp = (5 * doy + 2) / 153, month = mp < 10 ? mp + 3 : mp - 9;

		pmic(1, 0x5bc, 0x586a, NULL);
		rtc_go();
		pmic(1, 0x5bc, 0x9136, NULL);
		rtc_go();
		rtc_write(reg[0], set % 60);
		rtc_write(reg[1], set / 60 % 60);
		rtc_write(reg[2], set / 3600 % 24);
		rtc_write(reg[3], doy - (153 * mp + 2) / 5 + 1);
		rtc_write(reg[4], month);
		rtc_write(reg[5], yoe + era * 400 + (month <= 2) - 1968);
		rtc_go();
		IOSleep(1);
	}
	do {
		for (int i = 0; i < 6; i++) {
			if (pmic(0, reg[i], 0, &v[i]) != 0) {
				return 0;
			}
			v[i] &= i == 5 ? 0x7f : i == 4 ? 0x0f : i == 2 || i == 3 ? 0x1f : 0x3f;
		}
		pmic(0, reg[0], 0, &again);
	} while ((again & 0x3f) < v[0]);
	uint32_t y = v[5] + 1968 - (v[4] <= 2), m = v[4], doy = (153 * (m > 2 ? m - 3 : m + 9) + 2) / 5 + v[3] - 1;
	uint32_t t = ((y / 400) * 146097 + (y % 400) * 365 + y % 400 / 4 - y % 400 / 100 + doy - 719468) * 86400 + v[2] * 3600 + v[1] * 60 + v[0];
	printf("lemxtouch: clock chip: %u-%u-%u %u:%02u:%02u, %u\n", v[5] + 1968, v[4], v[3], v[2], v[1], v[0], t);
	return t;
}

/* LK's fastboot flag, which it clears itself when it has gone there: 0, or -1 if the chip does not answer */
static int
fastboot_flag(int on)
{
	uint32_t v;

	if (pmic(0, 0x5b4, 0, &v) != 0) {
		return -1;
	}
	if (!(v & 0x2000) == !on) {
		return 0;
	}
	pmic(1, 0x5bc, 0x586a, NULL);
	rtc_go();
	pmic(1, 0x5bc, 0x9136, NULL);
	rtc_go();
	pmic(1, 0x5b4, on ? v | 0x2000 : v & ~0x2000u, NULL);
	rtc_go();
	return pmic(0, 0x5b4, 0, &v) == 0 && !(v & 0x2000) == !on ? 0 : -1;
}

extern int lemx_fastboot_flag(int on);
int
lemx_fastboot_flag(int on)
{
	return pwrap ? fastboot_flag(on) : -1;
}

/*
 * The battery (some 800 mAh, 4.35 V) and the MT6357's own linear charger. The charger has a watchdog of 32 s, which we keep: if nobody writes
 * to it charging stops, so a dead kernel does not go on charging. (Nobody wrote to it before this was here: the battery ran flat on the cable.)
 * More careful than the watch's own settings (650 mA, 4.35 V, 0-55 degrees): 450 mA, 4.3 V, 5-44 degrees; no charging without a sane temperature.
 */
struct lemx_battery_state lemx_battery = { .percent = 73, .millivolts = 3950, .celsius = 25, .present = 1 };  /* QEMU sees these */

static void
pmic_bits(uint32_t reg, uint32_t mask, uint32_t value)
{
	uint32_t v;

	if (pmic(0, reg, 0, &v) == 0 && (v & mask) != value) {
		pmic(1, reg, (v & ~mask) | value, NULL);
	}
}

/* one of the power chip's measurements: raw, or -1 */
static int
measure(int channel, uint32_t reg)
{
	uint32_t v = 0;

	if (pmic(1, 0x110e, 1u << channel, NULL) != 0) {
		return -1;
	}
	for (int i = 0; i < 20; i++) {
		IOSleep(1);
		if (pmic(0, reg, 0, &v) == 0 && (v & 0x8000)) {
			return (int)(v & 0x7fff);
		}
	}
	return -1;
}

static void
charge(int on)
{
	if (on) {
		pmic_bits(0xa8e, 7u << 11 | 0x1fu << 6, 4u << 11 | 0xdu << 6);          /* stop above 4.45 V, or 7 V from the cable */
		pmic_bits(0xa92, 1u << 9 | 0x1f, 1u << 9 | 13);                         /* 4.3 V */
		pmic_bits(0xb88, 0xf | 1u << 4 | 1u << 5 | 1u << 7 | 1u << 11, 12 | 1u << 4 | 1u << 5 | 1u << 7 | 1u << 11); /* 450 mA */
		pmic_bits(0xb9a, 0xfu << 2 | 1u << 6, 3u << 2 | 1u << 6);               /* its watchdog: 32 s */
		pmic_bits(0xb8a, 1u << 7 | 1u << 9 | 1u << 10 | 1u << 11 | 1u << 12, 1u << 7 | 1u << 9 | 1u << 10 | 1u << 11 | 1u << 12);
	} else {
		pmic_bits(0xb8a, 1u << 12, 0);
	}
	uint32_t v = 0;
	if (pmic(0, 0xb9a, 0, &v) == 0) {
		pmic(1, 0xb9a, v | 1u << 7, NULL);
	}
}

/* current into (+) or out of (-) the battery in mA by the power chip's counter; 0 if that is not running */
static int
battery_current(int *known)
{
	uint32_t v = 0, on = 0;
	int i;

	*known = 0;
	if (pmic(0, 0xd08, 0, &on) != 0 || !(on & 1)) {
		return 0;
	}
	pmic_bits(0xd0a, 0xf, 1);
	for (i = 0; i < 20 && pmic(0, 0xd0a, 0, &v) == 0 && !(v & 0x8000); i++) {
		IOSleep(1);
	}
	if (v & 0x8000) {
		*known = 1;
	}
	pmic(0, 0xd8a, 0, &v);
	pmic_bits(0xd0a, 0xf, 8);
	IOSleep(1);
	pmic_bits(0xd0a, 0xf, 0);
	return *known ? (int)(int16_t)v * 242 / 1000 : 0;
}

static void
battery(void)
{
	static const uint16_t curve[21] = {             /* resting voltage at 0, 5 ... 100 %, 25 degrees: from the watch's own table */
		3450, 3673, 3692, 3718, 3741, 3759, 3772, 3784, 3796, 3811, 3830, 3855, 3895, 3937, 3972, 4003, 4065, 4103, 4152, 4204, 4260
	};
	static const struct { int c, ohm; } ntc[] = {   /* 10 k at 25 degrees, 16.9 k up to 1.8 V */
		{ -10, 42506 }, { 0, 27219 }, { 5, 22021 }, { 10, 17926 }, { 15, 14674 }, { 20, 12081 }, { 25, 10000 }, { 30, 8315 },
		{ 35, 6948 }, { 40, 5834 }, { 45, 4917 }, { 50, 4161 }, { 60, 3014 }
	};
	static int first = 1, full, slow, was = -1;
	struct lemx_battery_state b = lemx_battery;
	uint32_t top = 0;
	int raw = measure(0, 0x10b6), t = measure(3, 0x108e), known, i, on, rest, p;

	if (first) {
		uint32_t r[6] = { 0 };
		static const uint16_t what[6] = { 0xa88, 0xa8e, 0xa92, 0xb88, 0xb8a, 0xb9a };
		for (i = 0; i < 6; i++) {
			pmic(0, what[i], 0, &r[i]);
		}
		printf("lemxbattery: charger as found: 0x%x 0x%x 0x%x 0x%x 0x%x 0x%x; raw 0x%x, 0x%x\n", r[0], r[1], r[2], r[3], r[4], r[5], raw, t);
	}
	b.present = raw > 0;
	pmic(0, 0xa88, 0, &top);
	b.cable = top >> 4 & 1;
	b.milliamps = battery_current(&known);
	if (raw > 0) {
		b.millivolts = raw * 3 * 1800 / 32768;
	}
	t = t < 0 ? 0 : (t & 0xfff) * 1800 / 4096;
	b.celsius = -100;
	if (t > 100 && t < 1500) {
		int ohm = 16900 * t / (1800 - t);
		for (i = 1; i < 12 && ohm < ntc[i].ohm; i++) {
		}
		b.celsius = ntc[i].c + (ntc[i - 1].c - ntc[i].c) * (ohm - ntc[i].ohm) / (ntc[i - 1].ohm - ntc[i].ohm);
	}

	/* full: hardly any current left at the top; charged again from 4.2 V */
	if (b.charging && b.millivolts > 4240 && known && b.milliamps < 60) {
		full++;
	} else if (!b.cable || b.millivolts < 4200) {
		full = 0;
	}
	b.full = full >= 6;
	on = b.cable && b.present && !b.full && b.celsius >= (b.charging ? 3 : 5) && b.celsius <= (b.charging ? 47 : 44) && b.millivolts < 4400;
	charge(on);
	b.charging = on;

	/* some 0.3 ohm between what is measured and the battery at rest */
	rest = b.millivolts - (known ? b.milliamps : on ? 400 : -120) * 3 / 10;
	for (i = 1; i < 20 && rest > curve[i]; i++) {
	}
	p = rest <= curve[0] ? 0 : 5 * (i - 1) + 5 * (rest - curve[i - 1]) / (curve[i] - curve[i - 1]);
	p = b.full || p > 100 ? 100 : p;
	if (first) {
		b.percent = p;
	} else if (++slow % 6 == 0 && p != b.percent) {
		b.percent += p > b.percent ? 1 : -1;            /* a step a minute: it does not jump about */
	}
	b.number++;
	lemx_battery = b;
	if (first || b.charging != was || b.number % 30 == 0) {
		printf("lemxbattery: %d %%, %d mV, %d mA%s, %d degrees, cable %d, charging %d, full %d\n", b.percent, b.millivolts, b.milliamps,
		    known ? "" : " (not known)", b.celsius, b.cable, b.charging, b.full);
	}
	was = b.charging;
	first = 0;
}

extern int lemx_battery_text(char *to, int size);
int
lemx_battery_text(char *to, int size)
{
	struct lemx_battery_state b = lemx_battery;
	uint32_t c0 = 0, c1 = 0, c9 = 0, top = 0, fg = 0;

	pmic(0, 0xa88, 0, &top);
	pmic(0, 0xb88, 0, &c0);
	pmic(0, 0xb8a, 0, &c1);
	pmic(0, 0xb9a, 0, &c9);
	pmic(0, 0xd08, 0, &fg);
	return snprintf(to, size, "%d %%, %d mV, %d mA, %d degrees, cable %d, charging %d, full %d, measured %u times\n"
	    "charger 0x%x 0x%x 0x%x 0x%x, counter 0x%x\n", b.percent, b.millivolts, b.milliamps, b.celsius, b.cable, b.charging, b.full, b.number,
	    top, c0, c1, c9, fg);
}

/* the way out of a system nobody can reach from outside: the button held for five seconds */
extern void mt6739_reset(void);
static void
to_fastboot(void)
{
	printf("lemxtouch: button held: fastboot (%d)\n", fastboot_flag(1));
	IOSleep(200);
	mt6739_reset();
}

static void
touch_thread(__unused void *arg, __unused wait_result_t w)
{
	uint8_t status, more[8], e[8];
	uint32_t v = 0, key = 2, tick = 0, wrong = 0, seen = 0, answered = 0;
	int r, down = 0, x = 0, y = 0, good = 0;
	uint64_t held = 0, measured = 0;

	printf("lemxtouch: clocks 0x%x, gpio119 dir 0x%x out 0x%x mode 0x%x\n", R32(infra, 0x90), R32(gpio, 0x30), R32(gpio, 0x130), R32(gpio, 0x3e0));
	if (pmic(0, 0x1b32, 0, &v) == 0) {
		uint32_t volts = 0;
		pmic(0, 0x1c24, 0, &volts);
		printf("lemxtouch: vldo28 0x%x, volts 0x%x\n", v, volts);
		R32(gpio, 0x138) = 1u << (119 - 96);            /* reset low, */
		R32(gpio, 0x3e0) &= ~(0xfu << 28);              /* as a plain pin, */
		R32(gpio, 0x34) = 1u << (119 - 96);             /* driven, */
		if (!(v & 1)) {
			pmic(1, 0x1b32, v | 1, NULL);           /* power, */
		}
		IOSleep(10);
	} else {
		printf("lemxtouch: the power chip does not answer (0x%x)\n", R32(pwrap, 0xc24));
	}
	R32(infra, 0x84) = 1u << 11;                    /* the bus's clock runs */
	R32(gpio, 0x134) = 1u << (119 - 96);            /* ... and reset high */
	IOSleep(200);

	for (;; IOSleep(10)) {
		if (!down && now_us() >= measured + 10000000) {         /* every 10 s, not under a finger */
			measured = now_us();
			battery();
		}
		if (++tick % 4 == 0 && pmic(0, 0x24, 0, &v) == 0 && (v & 2) != key) {
			key = v & 2;
			printf("lemxtouch: button %s\n", key ? "up" : "down");
			lemxtouch_post(1, key == 0, 0, 0, 1);
			held = now_us();
		}
		if (key == 0 && now_us() - held > 5000000) {
			to_fastboot();
		}
		if (!good && lemx_frames > 60) {
			good = 1;
			/* the system is there: the next start need not be fastboot (boot/shim.c, lemxboot=1) */
			printf("lemxtouch: this start was good (%d)\n", fastboot_flag(0));
		}
		r = touch_read(0x80, &status, 1);
		if (r == 0 && (status & 0x81)) {
			r = touch_read(0xc0, more, 8);
			if (r == 0) {
				r = touch_read(0xe0, e, 6);
			}
			if (r == 0 && seen < 40) {
				seen++;
				printf("lemxtouch: status %x: %x %x %x %x %x %x\n", status, e[0], e[1], e[2], e[3], e[4], e[5]);
			}
			if (r == 0 && (e[0] & 0xf0) == 0 && !(e[1] & 1)) {
				if ((e[0] & 9) == 9) {
					/* the glass's 640 x 640 to the picture's 312 x 390 in it (LEMXDisplay.cpp: 399 x 499 at 120, 36) */
					x = (((e[3] & 0x0f) << 8 | e[2]) - 120) * 312 / 399;
					y = (((e[3] & 0xf0) << 4 | e[4]) - 36) * 390 / 499;
					x = x < 0 ? 0 : x > 311 ? 311 : x;
					y = y < 0 ? 0 : y > 389 ? 389 : y;
					down = 1;
					lemxtouch_post(0, 1, (uint16_t)x, (uint16_t)y, 0);
				} else if (down) {
					down = 0;
					lemxtouch_post(0, 0, (uint16_t)x, (uint16_t)y, 0);
				}
			}
		}
		if (r != 0 && wrong++ < 5) {
			printf("lemxtouch: bus: 0x%x, control 0x%x, fifo 0x%x, debug 0x%x\n", r, I2C(0x10), I2C(0x30), I2C(0x64));
		}
		if (r != 0) {
			IOSleep(wrong < 20 ? 100 : 1000);
		} else if (!answered) {
			answered = 1;
			printf("lemxtouch: the touch chip answers after %u tries, status %x\n", wrong, status);
		}
	}
}

void
lemxtouch_hw_init(void)
{
	thread_t t;

	if (!lemx_watch) {
		return;                 /* QEMU */
	}
	pmic_lock = lck_mtx_alloc_init(lck_grp_alloc_init("lemxpmic", NULL), NULL);
	i2c = ml_io_map(0x11007000, 0x1000);
	pwrap = pwrap ? pwrap : ml_io_map(0x1000d000, 0x1000);
	gpio = ml_io_map(0x10005000, 0x1000);
	infra = ml_io_map(0x10001000, 0x1000);
	kernel_thread_start(touch_thread, NULL, &t);
	thread_deallocate(t);
}
