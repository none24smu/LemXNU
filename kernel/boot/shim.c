/*
 * What Apple's iBoot would do: puts XNU where it wants to be, makes its boot_args, and starts it.
 * Looks like an ARM zImage, so LK (`fastboot boot`) and QEMU start it: r2 = flattened device tree, MMU off.
 * pack.py appends: struct pack, the kernel's flat image, one Apple device tree a board, the RAM disk (may be none).
 */
typedef unsigned int u32; typedef unsigned short u16; typedef unsigned char u8;
struct pack { u32 magic, kernel_off, kernel_size, entry, virt, adt_off[2], adt_size[2], disk_off, disk_size, total, mem; char cmdline[256]; };
struct boot_args { u16 rev, ver; u32 virt, phys, mem, top; u32 vbase, vdisplay, vrow, vw, vh, vdepth; u32 machine, dt, dtlen; char cmd[256]; u32 flags, memactual; };
#define PHYS    0x40000000u     /* RAM's start, on the watch and on QEMU's virt */
#define MEM     0x14000000u     /* 320 MB: what is free in one piece below LK's and ATF's reservations */
#define WORK    0x4d000000u     /* the shim moves itself here, out of the kernel's way */
extern char _image[], _shim_end[];

__asm__(
".section .head,\"ax\"\n.arm\n.globl _start\n_start:\n"
".rept 8\n mov r0, r0\n.endr\n b 1f\n .word 0x016f2818, 0, _file_size, 0x04030201\n"
"1: mrs r0, cpsr\n and r1, r0, #0x1f\n cmp r1, #0x1a\n bne 2f\n"             /* HYP: down to SVC */
" orr r0, r0, #0xc0\n bic r0, r0, #0x1f\n orr r0, r0, #0x13\n msr spsr_cxsf, r0\n adr lr, 2f\n .inst 0xe12ef30e\n .inst 0xe160006e\n"
"2: cpsid aif, #0x13\n adr r4, _start\n"
/* everything moved to WORK (r2 kept), upwards or downwards never overlapping harmfully: WORK is far above */
" ldr r5, =0x4d000000\n ldr r6, =_file_size\n mov r7, #0\n"
"3: ldr r0, [r4, r7]\n str r0, [r5, r7]\n add r7, r7, #4\n cmp r7, r6\n blo 3b\n"
" dsb\n mcr p15, 0, r7, c7, c5, 0\n isb\n ldr r3, =4f\n bx r3\n"
"4: ldr sp, =0x4d000000\n mov r0, r2\n bl shim_main\n b .\n .ltorg\n"
".globl enter\nenter: dsb\n mov r3, #0\n mcr p15, 0, r3, c7, c5, 0\n mcr p15, 0, r3, c8, c7, 0\n dsb\n isb\n bx r1\n");

extern void enter(u32 args, u32 entry) __attribute__((noreturn));
static volatile u32 *uart; static int watch;
#define RAMLOG  ((volatile u32 *)0x5445f000)    /* ramoops' console zone: { "DBGC", start, size, data } */
#define RAMROOM (0x40000u - 12)
static void put(char c) {
	if (watch) {
		u32 at = RAMLOG[1]; ((volatile u8 *)(RAMLOG + 3))[at] = (u8)c; RAMLOG[1] = ++at == RAMROOM ? 0 : at;
		if (RAMLOG[2] < RAMROOM) RAMLOG[2]++;
		return;
	}
	if (c == '\n') put('\r');
	for (int i = 0; i < 100000; i++) if (!(uart[6] & 0x20)) break;
	uart[0] = (u8)c;
}
static void say(const char *s) { while (*s) put(*s++); }
static void hex(const char *s, u32 v) { say(s); for (int i = 28; i >= 0; i -= 4) put("0123456789abcdef"[(v >> i) & 15]); put('\n'); }
static void copy(u32 d, u32 s, u32 n) { for (u32 i = 0; i < n; i += 4) *(volatile u32 *)(d + i) = *(volatile u32 *)(s + i); }
static u32 be(u32 v) { return __builtin_bswap32(v); }
static int has(u32 at, u32 n, const char *w) {
	for (u32 i = 0; i < n; i++) { u32 k = 0; while (w[k] && ((char *)at)[i + k] == w[k]) k++; if (!w[k]) return 1; }
	return 0;
}
/*
 * boot-arg lemxboot=1, for starting from flash with no computer near: LK goes to fastboot once if bit 13 of the clock chip's
 * register 0x5b4 is set (it clears it itself). It is set here at every start, and cleared when the system is on the screen
 * (bsd/dev/lemxtouch_hw.c): a start that fails is followed by fastboot. The button held for three seconds from here on: at once.
 */
#define PWRAP(o) (*(volatile u32 *)(0x1000d000u + (o)))
static u32 now(void) { u32 lo, hi; __asm__ volatile ("isb\n mrrc p15,0,%0,%1,c14" : "=r"(lo), "=r"(hi)); return lo; }
static u32 pmic(u32 write, u32 reg, u32 v) {
	u32 t = now(), s;
	while (((s = PWRAP(0xc24)) >> 16 & 7) != 0) { if ((s >> 16 & 7) == 6) PWRAP(0xc28) = 1; if (now() - t > 130000) return ~0u; }
	PWRAP(0xc20) = write << 31 | (reg >> 1) << 16 | (v & 0xffff);
	if (write) return 0;
	while (((s = PWRAP(0xc24)) >> 16 & 7) != 6) if (now() - t > 130000) return ~0u;
	PWRAP(0xc28) = 1; return s & 0xffff;
}
static void rtc_go(void) { u32 t = now(); pmic(1, 0x5c2, 1); while ((pmic(0, 0x588, 0) & 0x40) && now() - t < 1300000) ; }
static void fastboot_next(void) {
	pmic(1, 0x5bc, 0x586a); rtc_go(); pmic(1, 0x5bc, 0x9136); rtc_go();
	u32 v = pmic(0, 0x5b4, 0); if (v == ~0u) return;
	pmic(1, 0x5b4, v | 0x2000); rtc_go(); hex("after a failed start: fastboot, ", pmic(0, 0x5b4, 0));
}
static void guard(void) {
	fastboot_next();
	u32 t = now(); while ((pmic(0, 0x24, 0) & 2) == 0) if (now() - t > 3 * 13000000u) {
		say("button held: fastboot\n");
		*(volatile u32 *)0x10007014 = 0x1209; for (;;) ;
	}
}
/*
 * boot-arg memtest: does anybody but us write into the memory XNU would get, and does it keep what is written? Fills it,
 * waits, looks again, twice (the second time inverted); then the watchdog ends it. Says each changed stretch.
 */
#define PATTERN(a, r) (((a) * 2654435761u ^ 0x5a5a1234u) ^ (r))
static void memtest(u32 end) {
	static const u32 skip[][2] = { { 0x4cf00000, 0x50000000 }, { 0x54400000, 0x54800000 } };        /* ourselves; the firmware's */
	for (u32 r = 0, round = 0; round < 2; round++, r = ~r) {
		for (int look = 0; look < 2; look++) {
			u32 bad = 0, from = 0, last = 0, said = 0;
			for (u32 a = PHYS; a < end; a += 4) {
				if (watch && !(a & 0x3fffff)) *(volatile u32 *)0x10007008 = 0x1971;
				if (a == skip[0][0]) a = skip[0][1];
				if (a == skip[1][0]) a = skip[1][1];
				volatile u32 *q = (volatile u32 *)a;
				if (!look) { *q = PATTERN(a, r); continue; }
				u32 v = *q;
				if (v == PATTERN(a, r)) continue;
				if (!bad++ || a > last + 0x1000) {
					if (said && said < 60) hex("   to       ", last);
					if (said++ < 60) { hex("  changed   ", a); hex("   is       ", v); }
					from = a;
				}
				last = a;
			}
			(void)from;
			if (!look) {
				__asm__ volatile ("dsb"); say("memtest: filled, waiting\n");
				u32 lo, hi, t0; __asm__ volatile ("isb\n mrrc p15,0,%0,%1,c14" : "=r"(t0), "=r"(hi));
				u32 n = watch ? 13000000u * 25 : 62500000u * 2;
				do { __asm__ volatile ("isb\n mrrc p15,0,%0,%1,c14" : "=r"(lo), "=r"(hi)); if (watch) *(volatile u32 *)0x10007008 = 0x1971; } while (lo - t0 < n);
			} else { if (bad) hex("   to       ", last); hex("memtest: words changed ", bad); }
		}
	}
	say("memtest: done\n");
}
void shim_main(u32 fdt) {
	struct pack *p = (struct pack *)_shim_end;
	/* the board: the watch's tree names its chip in the first properties */
	watch = be(*(u32 *)fdt) == 0xd00dfeed && has(fdt + be(((u32 *)fdt)[2]), 1024, "MT6739");
	uart = (u32 *)0x09000000;
	if (watch) {
		RAMLOG[0] = 0x43474244; RAMLOG[1] = RAMLOG[2] = 0;
		/* LK's watchdog stays on, from now: some 30 s, then Android again, with the log kept */
		*(volatile u32 *)0x10007008 = 0x1971;
	}
	say("\nLEMX shim: "); say(watch ? "MT6739\n" : "QEMU virt\n");
	if (p->magic != 0x584e5521) { hex("no kernel behind the shim: ", p->magic); return; }

	if (watch && has((u32)p->cmdline, 200, "lemxboot=1")) guard();
	if (has((u32)p->cmdline, 200, "memtest")) { memtest(PHYS + p->mem); if (watch) { for (;;) ; } return; }
	u32 at = PHYS, w = WORK;
	copy(at, w + p->kernel_off, p->kernel_size); at += p->kernel_size;
	u32 disk = 0;
	if (p->disk_size) { at = (at + 0xfffff) & ~0xfffff; disk = at; copy(at, w + p->disk_off, p->disk_size); at += p->disk_size; }
	at = (at + 0x3fff) & ~0x3fff;
	u32 adt = at; copy(adt, w + p->adt_off[watch], p->adt_size[watch]); at += (p->adt_size[watch] + 0xfff) & ~0xfff;
	/* pack.py leaves marks where addresses are only known now */
	for (u32 i = 0; i < p->adt_size[watch]; i += 4) {
		u32 *q = (u32 *)(adt + i);
		if (*q == 0xd15c0add) { q[0] = disk; q[1] = p->disk_size; }
		if (*q == 0xad70add0) { q[0] = adt; q[1] = p->adt_size[watch]; }
		if (*q == 0x5eed5eed) { u32 lo, hi; __asm__ volatile ("isb\n mrrc p15,0,%0,%1,c14" : "=r"(lo), "=r"(hi)); *q = lo * 2654435761u ^ i; }
	}
	struct boot_args *b = (struct boot_args *)at; at += 0x1000;
	for (u32 i = 0; i < sizeof *b; i += 4) ((u32 *)b)[i / 4] = 0;
	b->rev = 2; b->ver = 2; b->virt = p->virt; b->phys = PHYS; b->mem = b->memactual = p->mem;
	b->top = (at + 0x3fff) & ~0x3fff;
	b->dt = adt - PHYS + p->virt; b->dtlen = p->adt_size[watch];
	/*
	 * The screen LK lit (QEMU: the same place in plain RAM). The watch's display mixes up to four pictures by each
	 * pixel's top byte: the lowest becomes ours, opaque; those above it (fastboot's words) are made transparent.
	 */
	u32 fb = 0;
	if (watch) {
		volatile u32 *ovl = (volatile u32 *)0x1400a000;
		u32 on = ovl[0x2c / 4]; hex("display layers on ", on);
		for (int n = 0; n < 4; n++) {
			if (!(on >> n & 1)) continue;
			u32 size = ovl[(0x38 + 0x20 * n) / 4], pitch = ovl[(0x44 + 0x20 * n) / 4] & 0xffff, pic = ovl[(0xf40 + 0x20 * n) / 4];
			hex(" layer          ", n); hex("  picture at    ", pic); hex("  height, width ", size); hex("  bytes a line  ", pitch); hex("  control       ", ovl[(0x30 + 0x20 * n) / 4]);
			if (pic < 0x7f830000 || pic >= 0x7fe00000 || pitch != 2560 || size != 0x02800280) continue;
			for (u32 i = 0; i < 2560 * 640; i += 4) *(volatile u32 *)(pic + i) = fb ? 0 : 0xff000000;
			if (!fb) fb = pic;
		}
	}
	if (!fb) { fb = 0x7f830000; for (u32 i = 0; i < 2560 * 640; i += 4) *(volatile u32 *)(fb + i) = 0xff000000; }
	b->vbase = fb + 96 * 2560 + 96 * 4; b->vdisplay = 0; b->vrow = 2560; b->vw = b->vh = 448; b->vdepth = 32;
	for (int i = 0; i < 255 && p->cmdline[i]; i++) b->cmd[i] = p->cmdline[i];
	hex("kernel entry ", p->entry - p->virt + PHYS); hex("boot_args    ", (u32)b); hex("top of data  ", b->top);
	say("starting XNU\n");
	enter((u32)b, p->entry - p->virt + PHYS);
}
