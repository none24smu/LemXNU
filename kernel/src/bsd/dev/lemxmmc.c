/*
 * The watch's eMMC (MSDC0). It reads (READ_SINGLE, READ_MULTIPLE), and writes (WRITE_MULTIPLE) only behind the system's image and
 * only inside userdata, whose sectors are fixed here: nothing else on the watch can be changed by it. The
 * controller and the card are as LK left them (selected, 8 bits, DDR, 52 MHz). Polled, through the FIFO.
 * Boot-args: ld=mmc uses it for ld0; ldat=SECTOR and ldsectors=N say where on it the system's image is (in one piece);
 * mmctest=1 reads the partition table and a few megabytes, and says so.
 */
#include <sys/param.h>
#include <sys/systm.h>
#include <sys/errno.h>
#include <libkern/libkern.h>
#include <kern/clock.h>
#include <kern/kalloc.h>
#include <machine/machine_routines.h>
#include <pexpert/pexpert.h>

extern vm_offset_t ml_io_map(vm_offset_t phys, vm_size_t size);
int lemxmmc_find(int (**read)(uint64_t, uint32_t, void *), int (**write)(uint64_t, uint32_t, void *), uint64_t *sectors);
void lemxmmc_test(void);

static vm_offset_t msdc;
static uint64_t mmc_first, mmc_image;
#define USERDATA_FIRST  6782976ull      /* the watch's partition table */
#define USERDATA_LAST   30502878ull
#define R(o)            (*(volatile uint32_t *)(msdc + (o)))
#define CFG             0x00
#define   CFG_PIO       (1u << 3)
#define PS              0x08
#define   PS_DAT0       (1u << 16)
#define INT             0x0c
#define   INT_CMDRDY    (1u << 8)
#define   INT_CMDERR    (3u << 9)
#define   INT_XFER      (1u << 12)
#define   INT_DATERR    (3u << 14)
#define INTEN           0x10
#define FIFOCS          0x14
#define TXDATA          0x18
#define RXDATA          0x1c
#define SDC_CFG         0x30
#define SDC_CMD         0x34
#define SDC_ARG         0x38
#define SDC_STS         0x3c
#define SDC_RESP0       0x40
#define SDC_BLK_NUM     0x50

static uint64_t
now_us(void)
{
	uint64_t ns;

	absolutetime_to_nanoseconds(mach_absolute_time(), &ns);
	return ns / 1000;
}

static int
mmc_read_once(uint64_t sector, uint32_t count, uint32_t *to)
{
	uint32_t words = count * 128, cmd, ints;
	uint64_t end = now_us() + 1000000;

	while (R(SDC_STS) & 3) {
		if (now_us() > end) {
			return EBUSY;
		}
	}
	R(FIFOCS) |= 1u << 31;
	while (R(FIFOCS) & (1u << 31)) {
	}
	R(INT) = R(INT);
	R(CFG) |= CFG_PIO;
	R(SDC_BLK_NUM) = count;
	R(SDC_ARG) = (uint32_t)sector;                  /* (a card above 2 GB counts in sectors) */
	/* response R1; one block, or several with the stop sent by the controller */
	cmd = count == 1 ? 17 | 1 << 7 | 1 << 11 : 18 | 1 << 7 | 2 << 11 | 1 << 28;
	R(SDC_CMD) = cmd | 512 << 16;
	for (;;) {
		ints = R(INT);
		if (ints & (INT_CMDERR | INT_DATERR)) {
			break;
		}
		for (uint32_t n = R(FIFOCS) & 0xff; n >= 4 && words != 0; n -= 4) {
			*to++ = R(RXDATA);
			words--;
		}
		if (words == 0 && (R(INT) & INT_XFER)) {
			R(INT) = R(INT);
			return 0;
		}
		if (now_us() > end) {
			ints |= 1;
			break;
		}
	}
	printf("mmc: read of %u at %llu: int 0x%x, sts 0x%x, resp 0x%x, fifo 0x%x, %u words short\n", count, sector, ints, R(SDC_STS),
	    R(SDC_RESP0), R(FIFOCS), words);
	R(INT) = R(INT);
	return EIO;
}

static int
mmc_read(uint64_t sector, uint32_t count, void *to)
{
	int error = EIO;

	for (int tries = 0; tries < 3 && error; tries++) {
		error = mmc_read_once(mmc_first + sector, count, to);
	}
	return error;
}

static int
mmc_write_once(uint64_t sector, uint32_t count, const uint32_t *from)
{
	uint32_t words = count * 128, ints = 0;
	uint64_t end = now_us() + 2000000;

	if (sector < USERDATA_FIRST + mmc_image || sector + count - 1 > USERDATA_LAST || mmc_first != USERDATA_FIRST || count == 0) {
		printf("mmc: refused to write %u at %llu\n", count, sector);
		return EPERM;
	}
	while ((R(SDC_STS) & 3) || !(R(PS) & PS_DAT0)) {
		if (now_us() > end) {
			return EBUSY;
		}
	}
	R(FIFOCS) |= 1u << 31;
	while (R(FIFOCS) & (1u << 31)) {
	}
	R(INT) = R(INT);
	R(CFG) |= CFG_PIO;
	R(SDC_BLK_NUM) = count;
	R(SDC_ARG) = (uint32_t)sector;
	/* WRITE_MULTIPLE, response R1, several blocks, to the card, the stop sent by the controller */
	R(SDC_CMD) = 25 | 1 << 7 | 2 << 11 | 1 << 13 | 1 << 28 | 512 << 16;
	while (!((ints |= R(INT)) & (INT_CMDRDY | INT_CMDERR))) {
		if (now_us() > end) {
			goto bad;
		}
	}
	if (ints & INT_CMDERR) {
		goto bad;
	}
	for (;;) {
		ints |= R(INT);
		if (ints & (INT_CMDERR | INT_DATERR)) {
			goto bad;
		}
		for (uint32_t room = 128 - (R(FIFOCS) >> 16 & 0xff); room >= 4 && room <= 128 && words != 0; room -= 4) {
			R(TXDATA) = *from++;
			words--;
		}
		if (words == 0 && (ints & INT_XFER)) {
			break;
		}
		if (now_us() > end) {
			goto bad;
		}
	}
	R(INT) = R(INT);
	/* the card holds DAT0 low while it writes */
	while ((R(SDC_STS) & 3) || !(R(PS) & PS_DAT0)) {
		if (now_us() > end) {
			goto bad;
		}
	}
	return 0;
bad:
	printf("mmc: write of %u at %llu: int 0x%x, sts 0x%x, resp 0x%x, fifo 0x%x, ps 0x%x, %u words short\n", count, sector, ints,
	    R(SDC_STS), R(SDC_RESP0), R(FIFOCS), R(PS), words);
	R(INT) = R(INT);
	return EIO;
}

static int
mmc_write(uint64_t sector, uint32_t count, void *from)
{
	int error = EIO;

	for (int tries = 0; tries < 3 && error && error != EPERM; tries++) {
		error = mmc_write_once(mmc_first + sector, count, from);
	}
	return error;
}

/* before anything is entrusted to it: the last 64 KB of userdata, written, read again, and as they were again */
static int
mmc_write_test(void)
{
	uint64_t at = USERDATA_LAST + 1 - 128 - mmc_first;
	uint32_t *was = kalloc(65536), *b = kalloc(65536);
	int ok = 0;

	if (was != NULL && b != NULL && mmc_read(at, 128, was) == 0) {
		for (int i = 0; i < 16384; i++) {
			b[i] = (uint32_t)i * 2654435761u ^ (uint32_t)now_us();
		}
		uint32_t first = b[0], last = b[16383], sum = 0, sum2 = 0;
		for (int i = 0; i < 16384; i++) {
			sum = sum * 31 + b[i];
		}
		uint64_t t = now_us();
		int e = mmc_write(at, 128, b);
		t = now_us() - t;
		bzero(b, 65536);
		if (e == 0 && mmc_read(at, 128, b) == 0) {
			for (int i = 0; i < 16384; i++) {
				sum2 = sum2 * 31 + b[i];
			}
			ok = sum == sum2 && b[0] == first && b[16383] == last;
		}
		mmc_write(at, 128, was);
		printf("mmc: write test %s, 64 KB in %llu us\n", ok ? "right" : "WRONG: nothing will be saved", t);
	}
	kfree(was, 65536);
	kfree(b, 65536);
	return ok;
}

static int
mmc_open(void)
{
	if (msdc == 0) {
		msdc = ml_io_map(0x11230000, 0x1000);
		printf("mmc: cfg 0x%x, iocon 0x%x, ps 0x%x, sdc cfg 0x%x, sts 0x%x\n", R(CFG), R(4), R(8), R(SDC_CFG), R(SDC_STS));
		R(INTEN) = 0;
	}
	return 0;
}

void
lemxmmc_test(void)
{
	uint32_t *b;
	uint32_t on = 0;
	uint64_t t;

	if (!PE_parse_boot_argn("mmctest", &on, sizeof(on)) || !on) {
		return;
	}
	mmc_open();
	b = kalloc(65536);
	if (mmc_read(1, 1, b) != 0) {
		return;
	}
	printf("mmc: sector 1: %.8s\n", (char *)b);
	if (mmc_read(2, 32, b) != 0) {
		return;
	}
	for (int i = 0; i < 128; i++) {
		uint32_t *e = b + i * 32;
		char name[20];

		if (e[8] == 0) {
			continue;
		}
		for (int k = 0; k < 19; k++) {
			name[k] = ((char *)e)[56 + 2 * k];
		}
		name[19] = 0;
		if (i % 6 == 0 || i > 28) {
			printf("mmc: partition %d %s: %u to %u\n", i + 1, name, e[8], e[10]);
		}
	}
	t = now_us();
	for (int i = 0; i < 128; i++) {
		if (mmc_read(655360 + i * 128, 128, b) != 0) {
			return;
		}
	}
	t = now_us() - t;
	printf("mmc: 8 MB read in %llu ms\n", t / 1000);
	kfree(b, 65536);
}

int
lemxmmc_find(int (**read)(uint64_t, uint32_t, void *), int (**write)(uint64_t, uint32_t, void *), uint64_t *sectors)
{
	uint32_t save = 0;
	char kind[16] = "";
	uint32_t at = 0, n = 0;

	if (!PE_parse_boot_argn("ld", kind, sizeof(kind)) || strcmp(kind, "mmc") != 0 ||
	    !PE_parse_boot_argn("ldat", &at, sizeof(at)) || !PE_parse_boot_argn("ldsectors", &n, sizeof(n)) || n == 0) {
		return ENXIO;
	}
	mmc_open();
	mmc_first = at;
	*sectors = n;
	*read = mmc_read;
	mmc_image = n;
	if (PE_parse_boot_argn("ldsave", &save, sizeof(save)) && save != 0 && at == USERDATA_FIRST && mmc_write_test()) {
		*write = mmc_write;
	}
	return 0;
}
