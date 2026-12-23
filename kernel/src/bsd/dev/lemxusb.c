/*
 * The watch as a USB device while the system runs: MediaTek's MUSB (11200000) and its PHY (11cc0000), polled by a thread; registers and
 * PHY sequence as in the watch's own 4.4 kernel (drivers/misc/mediatek/usb20). On the PC: tools/w (0e8d:4c58).
 *
 *   interface 0: endpoint 1 in: the kernel's console (all of it that is still in the ring), and /dev/lemxlog, which only goes here
 *   interface 1: endpoint 2 out and in: /dev/lemxusb, for userland/lemxshd.c. A packet starting with '!' is for the kernel itself, so it is
 *                answered whatever became of the system: !ping, !fastboot, !reset, !tap X Y, !button, !battery, !peek ADDRESS, !pmic REGISTER
 * Answers are pieces, each a 32-bit length and that many bytes; length 0 ends one.
 *
 * QEMU has no such device: boot-arg usbtest="ls /;ps" gives those lines to lemxshd, and answers are printed.
 */
#include <sys/param.h>
#include <sys/systm.h>
#include <sys/conf.h>
#include <sys/uio.h>
#include <sys/proc.h>
#include <miscfs/devfs/devfs.h>
#include <kern/thread.h>
#include <kern/sched_prim.h>
#include <kern/clock.h>
#include <vm/vm_kern.h>
#include <machine/machine_routines.h>
#include <pexpert/pexpert.h>

extern wait_result_t thread_block(thread_continue_t continuation);
extern void IOSleep(unsigned milliseconds);
extern void IODelay(unsigned microseconds);
extern vm_offset_t ml_io_map(vm_offset_t phys, vm_size_t size);
extern int lemx_watch;
extern int lemx_pmic(int write, uint32_t reg, uint32_t value, uint32_t *out);           /* lemxtouch_hw.c */
extern int lemx_fastboot_flag(int on);
extern int lemx_battery_text(char *to, int size);
extern void mt6739_reset(void);
extern void lemxtouch_post(uint8_t type, uint8_t down, uint16_t x, uint16_t y, uint16_t code);
void lemxusb_init(void);
void lemxusb_log(int c);

/* --- rings: positions only ever grow ------------------------------------------------------------------------------- */
#define LOG     (512u * 1024)
#define CMD     (32u * 1024)
static uint8_t log_early[16384], *log_ring = log_early, *in_ring, *out_ring;    /* the early one until there is memory */
static uint32_t log_size = sizeof(log_early);
static volatile uint32_t log_head, log_tail, in_head, in_tail, out_head, out_tail;
static lck_grp_t *grp;
static lck_mtx_t *lock;                 /* in_, out_ */
static int configured, testing;

/* every character of the console (pe_serial.c): any context, from the start */
void
lemxusb_log(int c)
{
	uint32_t h = log_head;

	log_ring[h % log_size] = (uint8_t)c;
	log_head = h + 1;
}

static void
answer(const void *data, uint32_t n)     /* with the lock: all or nothing */
{
	if (CMD - (out_head - out_tail) < n + 4) {
		return;
	}
	for (uint32_t i = 0; i < 4; i++) {
		out_ring[out_head++ % CMD] = (uint8_t)(n >> 8 * i);
	}
	for (uint32_t i = 0; i < n; i++) {
		out_ring[out_head++ % CMD] = ((const uint8_t *)data)[i];
	}
}

/* --- the controller -------------------------------------------------------------------------------------------------- */
static vm_offset_t usb, phy;
#define B(o)    (*(volatile uint8_t *)(usb + (o)))
#define H(o)    (*(volatile uint16_t *)(usb + (o)))
#define W(o)    (*(volatile uint32_t *)(usb + (o)))
#define P(o)    (*(volatile uint32_t *)(phy + 0x800 + (o)))
#define FADDR   0x00
#define POWER   0x01
#define INTRTX  0x02                    /* these three: written 1 to clear */
#define INTRRX  0x04
#define INTRUSB 0x0a
#define INDEX   0x0e
#define FIFO(e) (0x20 + 4 * (e))
#define TXMAXP  0x10                    /* of the endpoint in INDEX */
#define TXCSR   0x12
#define RXMAXP  0x14
#define RXCSR   0x16
#define RXCOUNT 0x18

static const uint8_t device_desc[] = {
	18, 1, 0x00, 0x02, 0xff, 0, 0, 64, 0x8d, 0x0e, 0x58, 0x4c, 0x00, 0x01, 1, 2, 0, 1
};
static uint8_t config_desc[] = {
	9, 2, 48, 0, 2, 1, 0, 0x80, 250,
	9, 4, 0, 0, 1, 0xff, 0x4c, 1, 0,
	7, 5, 0x81, 2, 0x00, 0x02, 0,
	9, 4, 1, 0, 2, 0xff, 0x4c, 2, 0,
	7, 5, 0x82, 2, 0x00, 0x02, 0,
	7, 5, 0x02, 2, 0x00, 0x02, 0,
};
static const char *const strings[] = { NULL, "LEMX", "watchOS" };

static uint8_t reply[128];
static uint32_t reply_len, reply_at, packet = 512;
static int reply_going;
static uint32_t asked;                  /* questions to endpoint 0, ever */

static void
fifo_write(int e, const uint8_t *p, uint32_t n)
{
	for (; n >= 4; n -= 4, p += 4) {
		W(FIFO(e)) = p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24;
	}
	for (; n; n--) {
		B(FIFO(e)) = *p++;
	}
}
static void
fifo_read(int e, uint8_t *p, uint32_t n)
{
	for (; n >= 4; n -= 4, p += 4) {
		uint32_t v = W(FIFO(e));
		p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24);
	}
	for (; n; n--) {
		*p++ = B(FIFO(e));
	}
}

static void
endpoints(void)
{
	packet = (B(POWER) & 0x10) ? 512 : 64;          /* high speed, or full */
	/* the controller's 8 KB: 64 bytes for endpoint 0, then 1 in (twice 512), 2 in, 2 out */
	for (int e = 1; e <= 2; e++) {
		B(INDEX) = (uint8_t)e;
		H(TXMAXP) = (uint16_t)packet;
		B(0x62) = 6 | 0x10;
		H(0x64) = (uint16_t)((64 + (e - 1) * 1024) >> 3);
		H(TXCSR) = 0x2000 | 0x48;               /* in; data toggle 0, empty */
		H(TXCSR) = 0x2000 | 0x48;
		H(TXCSR) = 0x2000;
	}
	H(RXMAXP) = (uint16_t)packet;
	B(0x63) = 6 | 0x10;
	H(0x66) = (64 + 2048) >> 3;
	H(RXCSR) = 0x90;
	H(RXCSR) = 0x90;
	H(RXCSR) = 0;
	__builtin_arm_dsb(0xf);
}

static void
ep0_send(void)
{
	uint32_t n = MIN(64, reply_len - reply_at);
	uint16_t csr = 2;

	fifo_write(0, reply + reply_at, n);
	reply_at += n;
	if (n < 64 || reply_at == reply_len) {
		csr |= 8;
		reply_going = 0;
	}
	H(TXCSR) = csr;
}

static void
ep0(void)
{
	uint16_t csr;
	uint8_t s[8];
	uint32_t value, length, ok = 0;

	B(INDEX) = 0;
	csr = H(TXCSR);
	if (csr & 4) {
		H(TXCSR) = (uint16_t)(csr & ~4);        /* the refusal has gone out */
		reply_going = 0;
	}
	if (csr & 0x10) {
		H(TXCSR) = 0x80;                        /* the host has given up on the last one */
		reply_going = 0;
		csr = H(TXCSR);
	}
	if (reply_going) {
		if (!(csr & 2)) {
			ep0_send();
		}
		return;
	}
	if (!(csr & 1) || H(RXCOUNT) != 8) {
		if (csr & 1) {
			H(TXCSR) = 0x40;
		}
		return;
	}
	fifo_read(0, s, 8);
	asked++;
	value = s[2] | s[3] << 8;
	length = s[6] | s[7] << 8;
	reply_at = 0;
	reply_len = 0;
	if (s[0] & 0x80) {
		if ((s[0] & 0x60) == 0) {
			switch (s[1]) {
			case 0:                         /* status */
				reply[0] = reply[1] = 0;
				reply_len = 2;
				ok = 1;
				break;
			case 6:
				ok = 1;
				if (value >> 8 == 1) {
					bcopy(device_desc, reply, reply_len = sizeof(device_desc));
				} else if (value >> 8 == 2) {
					packet = (B(POWER) & 0x10) ? 512 : 64;
					for (uint32_t i = 0; i < sizeof(config_desc); i += config_desc[i]) {
						if (config_desc[i + 1] == 5) {
							config_desc[i + 4] = (uint8_t)packet;
							config_desc[i + 5] = (uint8_t)(packet >> 8);
						}
					}
					bcopy(config_desc, reply, reply_len = sizeof(config_desc));
				} else if (value >> 8 == 3 && (value & 0xff) == 0) {
					bcopy("\4\3\x09\x04", reply, reply_len = 4);
				} else if (value >> 8 == 3 && (value & 0xff) < 3) {
					const char *t = strings[value & 0xff];
					uint32_t n = (uint32_t)strlen(t);
					reply_len = 2 + 2 * n;
					reply[0] = (uint8_t)reply_len;
					reply[1] = 3;
					for (uint32_t i = 0; i < n; i++) {
						reply[2 + 2 * i] = (uint8_t)t[i];
						reply[3 + 2 * i] = 0;
					}
				} else {
					ok = 0;
				}
				break;
			case 8:
				reply[0] = (uint8_t)configured;
				reply_len = 1;
				ok = 1;
				break;
			case 10:
				reply[0] = 0;
				reply_len = 1;
				ok = 1;
				break;
			}
		}
		if (!ok) {
			H(TXCSR) = 0x40 | 0x20;
			return;
		}
		H(TXCSR) = 0x40;
		reply_len = MIN(reply_len, length);
		reply_going = 1;
		ep0_send();
		return;
	}
	if ((s[0] & 0x60) == 0 && length == 0) {
		switch (s[1]) {
		case 5:                                 /* address: after the answer has gone */
			H(INTRTX) = 1;
			H(TXCSR) = 0x40 | 8;
			for (int i = 0; i < 200 && !(H(INTRTX) & 1); i++) {
				IODelay(50);
			}
			B(FADDR) = value & 0x7f;
			H(INTRTX) = 1;
			return;
		case 9:
			configured = value & 0xff;
			endpoints();
			B(INDEX) = 0;
			if (configured) {
				/* a new listener: from the oldest that is left */
				uint32_t h = log_head;
				log_tail = h > LOG - 4096 ? h - (LOG - 4096) : 0;
				lck_mtx_lock(lock);
				out_tail = out_head;
				lck_mtx_unlock(lock);
			}
			ok = 1;
			break;
		case 1:
		case 3:
			if (s[0] == 2 && value == 0) {          /* endpoint not halted: toggle 0 again */
				int e = s[4] & 0xf, in = s[4] & 0x80;
				if (e == 1 || e == 2) {
					B(INDEX) = (uint8_t)e;
					if (in) {
						H(TXCSR) = s[1] == 1 ? 0x2040 : 0x2010;
					} else {
						H(RXCSR) = s[1] == 1 ? 0x80 : 0x20;
					}
					B(INDEX) = 0;
				}
			}
			ok = 1;
			break;
		case 11:
			ok = 1;
			break;
		}
	}
	H(TXCSR) = ok ? 0x40 | 8 : 0x40 | 0x20;
}

/* what can go out of a ring on an endpoint; how many packets */
static int
ring_out(int e, const uint8_t *ring, uint32_t size, volatile uint32_t *tail, uint32_t head)
{
	static uint8_t p[512];
	uint32_t n = MIN(packet, head - *tail);

	if (n == 0) {
		return 0;
	}
	B(INDEX) = (uint8_t)e;
	if (H(TXCSR) & 1) {
		return 0;
	}
	for (uint32_t i = 0; i < n; i++) {
		p[i] = ring[(*tail + i) % size];
	}
	fifo_write(e, p, n);
	__builtin_arm_dsb(0xf);
	H(TXCSR) = 0x2001;
	*tail += n;
	return 1;
}

static uint32_t
number(const char **s)
{
	uint32_t v = 0, base = 10;

	while (**s == ' ') {
		(*s)++;
	}
	if ((*s)[0] == '0' && (*s)[1] == 'x') {
		base = 16;
		*s += 2;
	}
	for (;; (*s)++) {
		int c = **s;
		int d = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' && base == 16 ? c - 'a' + 10 : -1;
		if (d < 0) {
			return v;
		}
		v = v * base + (uint32_t)d;
	}
}

static void
kernel_command(const char *s)
{
	static char t[400];
	int go = 0;

	t[0] = 0;
	if (!strncmp(s, "!ping", 5)) {
		snprintf(t, sizeof(t), "watchOS's kernel, up %u s\n", (uint32_t)(mach_absolute_time() / gPEClockFrequencyInfo.timebase_frequency_hz));
	} else if (!strncmp(s, "!fastboot", 9)) {
		snprintf(t, sizeof(t), "to fastboot (%d)\n", lemx_fastboot_flag(1));
		go = 1;
	} else if (!strncmp(s, "!reset", 6)) {
		snprintf(t, sizeof(t), "starting again\n");
		go = 1;
	} else if (!strncmp(s, "!tap", 4)) {
		s += 4;
		uint32_t x = number(&s), y = number(&s);
		lemxtouch_post(0, 1, (uint16_t)x, (uint16_t)y, 0);
		IOSleep(80);
		lemxtouch_post(0, 0, (uint16_t)x, (uint16_t)y, 0);
		snprintf(t, sizeof(t), "tap at %u,%u\n", x, y);
	} else if (!strncmp(s, "!swipe", 6)) {
		s += 6;
		int x = (int)number(&s), y = (int)number(&s), x2 = (int)number(&s), y2 = (int)number(&s);
		for (int i = 0; i <= 15; i++) {
			lemxtouch_post(0, 1, (uint16_t)(x + (x2 - x) * i / 15), (uint16_t)(y + (y2 - y) * i / 15), 0);
			IOSleep(16);
		}
		lemxtouch_post(0, 0, (uint16_t)x2, (uint16_t)y2, 0);
		snprintf(t, sizeof(t), "swiped\n");
	} else if (!strncmp(s, "!button", 7)) {
		lemxtouch_post(1, 1, 0, 0, 1);
		IOSleep(100);
		lemxtouch_post(1, 0, 0, 0, 1);
		snprintf(t, sizeof(t), "button\n");
	} else if (!strncmp(s, "!battery", 8)) {
		lemx_battery_text(t, sizeof(t));
	} else if (!strncmp(s, "!pmic", 5)) {
		s += 5;
		uint32_t r = number(&s), v = 0;
		int e = lemx_pmic(0, r, 0, &v);
		snprintf(t, sizeof(t), "0x%x: 0x%x (%d)\n", r, v, e);
	} else {
		snprintf(t, sizeof(t), "!ping !fastboot !reset !tap X Y !swipe X Y X Y !button !battery !pmic REGISTER\n");
	}
	lck_mtx_lock(lock);
	answer(t, (uint32_t)strlen(t));
	answer(t, 0);
	lck_mtx_unlock(lock);
	if (go) {
		if (usb) {
			for (int i = 0; i < 100; i++) {
				ring_out(2, out_ring, CMD, &out_tail, out_head);
				IOSleep(2);
			}
		}
		mt6739_reset();
	}
}

static int
commands_in(void)
{
	static uint8_t p[512 + 1];
	uint32_t n;

	B(INDEX) = 2;
	if (!(H(RXCSR) & 1) || CMD - (in_head - in_tail) < 512) {
		return 0;
	}
	n = MIN(H(RXCOUNT), 512);
	fifo_read(2, p, n);
	H(RXCSR) = 0;
	if (n != 0 && p[0] == '!' && in_head == in_tail) {
		p[n] = 0;
		kernel_command((char *)p);
		return 1;
	}
	lck_mtx_lock(lock);
	for (uint32_t i = 0; i < n; i++) {
		in_ring[in_head++ % CMD] = p[i];
	}
	lck_mtx_unlock(lock);
	wakeup((void *)&in_head);
	return 1;
}

static void
usb_connect(int high)
{
	B(POWER) = 0;                                   /* off the bus, for the PC to notice */
	IOSleep(300);
	H(0x74) = H(0x74) | 3;                          /* the controller from the start, as mt_usb_reset-time in the watch's driver */
	__builtin_arm_dsb(0xf);
	IOSleep(2);
	W(0xa4) = 0;                                    /* no interrupts: it is looked at */
	B(0x0b) = 0;
	H(0x06) = 0;
	H(0x08) = 0;
	H(INTRTX) = 0xffff;
	H(INTRRX) = 0xffff;
	B(INTRUSB) = 0xef;
	B(FADDR) = 0;
	configured = 0;
	reply_going = 0;
	endpoints();
	B(INDEX) = 0;
	B(POWER) = (high ? 0x20 : 0) | 0x40;            /* here I am */
}

/* the transmitter's slope, measured against the chip's clock (hs_slew_rate_cal) */
static void
usb_slope(void)
{
	uint32_t v = 0, n = 0;

	P(0x14) |= 1u << 15;
	IODelay(1);
	P(0x710) |= 1u << 8;
	P(0x700) |= 4u << 8;
	P(0x700) |= 1u << 24;
	for (n = 0; n < 200 && (P(0x710) & 0xff) != 1; n++) {
		IODelay(50);
	}
	if (n < 200) {
		v = P(0x70c);
	}
	P(0x700) &= ~(1u << 24);
	P(0x710) &= ~(1u << 8);
	n = v ? (1024 * 48 * 28 / v + 500) / 1000 : 4;
	P(0x14) = (P(0x14) & ~(7u << 12)) | (n & 7) << 12;
	P(0x14) &= ~(1u << 15);
	printf("lemxusb: slope %u (%u)\n", n, v);
}

static void
usb_start(void)
{
	vm_offset_t infra = ml_io_map(0x10001000, 0x1000), top = ml_io_map(0x10000000, 0x1000);
	uint32_t v = 0, v2 = 0;
#define R(b, o) (*(volatile uint32_t *)((b) + (o)))

	lemx_pmic(0, 0x199c, 0, &v);
	lemx_pmic(0, 0x19ac, 0, &v2);
	printf("lemxusb: clocks 0x%x, mux 0x%x, vusb 0x%x 0x%x\n", R(infra, 0x90), R(top, 0xb0), v, v2);
	lemx_pmic(1, 0x199c, v | 1, NULL);              /* 3.3 V */
	R(top, 0xb8) = 1u << 31 | 1u << 24;             /* clock: on, from univpll3_d4 */
	R(top, 0xb4) = 1u << 24;
	R(top, 0x04) = 1u << 30;
	R(infra, 0x84) = 1u << 8;
	__builtin_arm_dsb(0xf);
	IOSleep(10);

	usb = ml_io_map(0x11200000, 0x1000);
	phy = ml_io_map(0x11cc0000, 0x1000);
	printf("lemxusb: power 0x%x, devctl 0x%x, phy 0x%x 0x%x 0x%x\n", B(POWER), B(0x60), P(0x18), P(0x68), P(0x6c));
	B(POWER) = 0;                                   /* off the bus, for the PC to notice */
	W(0xa4) = 0;                                    /* no interrupts: it is looked at */
	/* usb_phy_recover */
	P(0x1c) &= ~(1u << 12);
	P(0x68) &= ~(1u << 26);
	P(0x6c) &= ~(1u << 16);
	P(0x20) &= ~(1u << 9 | 1u << 8);
	P(0x68) &= ~(1u << 18);
	P(0x68) &= ~(3u << 6 | 3u << 4 | 1u << 2 | 0xfu << 10);
	P(0x68) &= ~(1u << 20 | 1u << 21 | 1u << 19 | 1u << 17 | 1u << 23);
	P(0x18) &= ~(1u << 23);
	P(0x20) = (P(0x20) & ~(3u << 16)) | 1u << 18;
	P(0x18) = (P(0x18) & 0xffffff) | 0x40u << 24;
	IODelay(800);
	P(0x6c) &= ~0x10u;                              /* a device, with power on the cable */
	P(0x6c) |= 0x2f;
	P(0x6c) |= 0x3f00;
	P(0x18) |= 0xf0;
	usb_slope();
	usb_connect(1);
	printf("lemxusb: on the bus, power 0x%x, devctl 0x%x\n", B(POWER), B(0x60));
}

static void
usb_thread(__unused void *arg, __unused wait_result_t w)
{
	int idle = 0, said = 0, attempt = 0, resets = 0;
	uint64_t hz = gPEClockFrequencyInfo.timebase_frequency_hz, since;

	usb_start();
	since = mach_absolute_time();
	for (;;) {
		/* a PC that resets us and gets no further: once more, by turns at full speed and at high speed */
		if (configured) {
			attempt = 0;
			resets = 0;
			since = mach_absolute_time();
		} else if (resets == 0) {
			since = mach_absolute_time();
		} else if (mach_absolute_time() - since > 6 * hz) {
			attempt++;
			if (attempt < 12) {
				B(INDEX) = 0;
				printf("lemxusb: %d resets, no more: address 0x%x, power 0x%x, devctl 0x%x, swrst 0x%x, ep0 0x%x, %u asked; attempt %d\n",
				    resets, B(FADDR), B(POWER), B(0x60), H(0x74), H(TXCSR), asked, attempt);
			}
			if (attempt == 12) {
				/* a PC is there and we cannot talk: where it can (a mere charger never resets us) */
				printf("lemxusb: given up: fastboot (%d)\n", lemx_fastboot_flag(1));
				IOSleep(200);
				mt6739_reset();
			}
			usb_connect(!(attempt & 1));
			resets = 0;
			since = mach_absolute_time();
		}
		int work = 0;
		uint8_t i = B(INTRUSB);

		if (i) {
			B(INTRUSB) = i;
			if (i & 4) {
				/* the controller is told (DISUSBRESET, by the preloader too) to leave this to us: with the address the
				 * preloader had been given still in it, the PC got no answer at address 0 */
				B(FADDR) = 0;
				B(INDEX) = 0;
				H(INTRTX) = 0xffff;
				H(INTRRX) = 0xffff;
				configured = 0;
				reply_going = 0;
				resets++;
			}
		}
		ep0();
		if (configured) {
			if (!said) {
				said = 1;
				printf("lemxusb: the PC is there, %u bytes a packet\n", packet);
			}
			uint32_t h = log_head;
			if (h - log_tail > LOG) {
				log_tail = h - (LOG - 4096);
			}
			for (int k = 0; k < 16; k++) {
				int r = ring_out(1, log_ring, LOG, &log_tail, h) + commands_in();
				lck_mtx_lock(lock);
				uint32_t t = out_tail;
				r += ring_out(2, out_ring, CMD, &out_tail, out_head);
				lck_mtx_unlock(lock);
				if (t != out_tail) {
					wakeup((void *)&out_tail);
				}
				if (r == 0) {
					break;
				}
				work = 1;
			}
		}
		idle = work ? 0 : idle + 1;
		if (idle > 2 || !work) {
			IOSleep(!configured ? 4 : idle > 500 ? 5 : 1);
		} else {
			thread_block(THREAD_CONTINUE_NULL);
		}
	}
}

/* --- /dev/lemxusb, /dev/lemxlog -------------------------------------------------------------------------------------- */
static int
dev_open(__unused dev_t d, __unused int flags, __unused int type, __unused struct proc *p)
{
	return 0;
}
static int
dev_read(dev_t d, struct uio *uio, __unused int flags)
{
	static uint8_t p[1024];
	int error = 0;
	uint32_t n = 0;

	if (minor(d) != 0) {
		return EINVAL;
	}
	lck_mtx_lock(lock);
	while (in_head == in_tail && error == 0) {
		error = msleep((void *)&in_head, lock, PZERO | PCATCH, "lemxusb", NULL);
	}
	if (error == 0) {
		n = (uint32_t)MIN(MIN(sizeof(p), in_head - in_tail), (user_size_t)uio_resid(uio));
		for (uint32_t i = 0; i < n; i++) {
			p[i] = in_ring[(in_tail + i) % CMD];
		}
		error = uiomove((caddr_t)p, (int)n, uio);
		in_tail += n;
	}
	lck_mtx_unlock(lock);
	return error;
}
static int
dev_write(dev_t d, struct uio *uio, __unused int flags)
{
	uint8_t p[256];
	int error = 0;

	while (error == 0 && uio_resid(uio) > 0) {
		uint32_t n = (uint32_t)MIN((user_size_t)uio_resid(uio), sizeof(p));
		if ((error = uiomove((caddr_t)p, (int)n, uio)) != 0) {
			break;
		}
		if (minor(d) == 1 && !testing) {
			for (uint32_t i = 0; i < n; i++) {
				lemxusb_log(p[i]);
			}
			continue;
		}
		if (testing) {
			for (uint32_t i = 0; i < n; i++) {
				if (p[i] == '\n' || (p[i] >= ' ' && p[i] < 127)) {
					kprintf("%c", p[i]);
				}
			}
			continue;
		}
		lck_mtx_lock(lock);
		while (CMD - (out_head - out_tail) < n && error == 0) {
			struct timespec ts = { 5, 0 };
			error = msleep((void *)&out_tail, lock, PZERO | PCATCH, "lemxusbw", &ts);
			if (error == EWOULDBLOCK) {
				error = EIO;                    /* nobody listens */
			}
		}
		for (uint32_t i = 0; error == 0 && i < n; i++) {
			out_ring[out_head++ % CMD] = p[i];
		}
		lck_mtx_unlock(lock);
	}
	return error;
}
static struct cdevsw usb_sw = {
	.d_open = dev_open, .d_close = dev_open, .d_read = dev_read, .d_write = dev_write, .d_ioctl = eno_ioctl,
	.d_stop = eno_stop, .d_reset = eno_reset, .d_select = eno_select, .d_mmap = eno_mmap, .d_strategy = eno_strat,
};

void
lemxusb_init(void)
{
	static char test[128];
	thread_t t;
	int major;

	uint8_t *big;
	if (kmem_alloc(kernel_map, (vm_offset_t *)&big, LOG, VM_KERN_MEMORY_BSD) || kmem_alloc(kernel_map, (vm_offset_t *)&in_ring, CMD, VM_KERN_MEMORY_BSD) ||
	    kmem_alloc(kernel_map, (vm_offset_t *)&out_ring, CMD, VM_KERN_MEMORY_BSD)) {
		return;
	}
	boolean_t on = ml_set_interrupts_enabled(FALSE);
	for (uint32_t i = log_head > sizeof(log_early) ? log_head - (uint32_t)sizeof(log_early) : 0; i != log_head; i++) {
		big[i % LOG] = log_early[i % sizeof(log_early)];
	}
	log_ring = big;
	log_size = LOG;
	ml_set_interrupts_enabled(on);
	grp = lck_grp_alloc_init("lemxusb", NULL);
	lock = lck_mtx_alloc_init(grp, NULL);
	major = cdevsw_add(-1, &usb_sw);
	if (major < 0 || devfs_make_node(makedev(major, 0), DEVFS_CHAR, UID_ROOT, GID_WHEEL, 0600, "lemxusb") == NULL ||
	    devfs_make_node(makedev(major, 1), DEVFS_CHAR, UID_ROOT, GID_WHEEL, 0622, "lemxlog") == NULL) {
		printf("lemxusb: no device nodes\n");
		return;
	}
	if (lemx_watch) {
		kernel_thread_start(usb_thread, NULL, &t);
		thread_deallocate(t);
	} else if (PE_parse_boot_argn("usbtest", test, sizeof(test))) {
		testing = 1;
		for (char *c = test; *c; c++) {
			in_ring[in_head++] = *c == ';' ? '\n' : *c == ',' ? ' ' : (uint8_t)*c;
		}
		in_ring[in_head++] = '\n';
	}
}
