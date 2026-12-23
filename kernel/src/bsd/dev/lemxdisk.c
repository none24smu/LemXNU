/*
 * ld0: the system's disk. The image itself is never written to; what is written is kept in memory, a page at a time, and is
 * gone at the next start. Backends: virtio-blk on QEMU's virt board, the watch's eMMC (lemxmmc.c).
 *
 * Boot-arg ldsave=SECONDS: that often, the pages written go to a place of their own behind the image, as a whole or not at
 * all: first the pages (never over one the last save uses), then one of two tables saying where each is, then that table's
 * header, a sector with a number and a checksum. At the start the newer whole table counts. ldfresh=1 forgets all saves; so
 * does another image (its volume's number is in the header).
 */
#include <sys/param.h>
#include <sys/systm.h>
#include <sys/buf.h>
#include <sys/conf.h>
#include <sys/disk.h>
#include <sys/errno.h>
#include <sys/proc.h>
#include <sys/stat.h>
#include <miscfs/devfs/devfs.h>
#include <kern/locks.h>
#include <kern/kalloc.h>
#include <kern/thread.h>
#include <kern/clock.h>
#include <vm/vm_kern.h>
#include <machine/machine_routines.h>
#include <pexpert/pexpert.h>

extern vm_offset_t ml_io_map(vm_offset_t phys, vm_size_t size);

#define SECTOR  512u
#define PG      4096u
#define BOUNCE  (64u * 1024)

typedef int (*ld_read_t)(uint64_t sector, uint32_t count, void *to);   /* 0 or an errno; at most BOUNCE bytes */
static ld_read_t ld_backend;
static ld_read_t ld_store;              /* the same way, but writes; NULL: cannot */
static uint64_t ld_sectors;
static uint32_t ld_secsize = SECTOR;
static void **ld_written;               /* a page for each 4 KB written, else NULL */
static uint32_t ld_written_pages;
static lck_mtx_t *ld_lock;
static dev_t ld_dev = -1;

/* --- virtio-blk over MMIO, version 2, polled ---------------------------------------------------------------------- */
#define V32(o)  (*(volatile uint32_t *)(vio + (o)))
struct vq_desc { uint64_t addr; uint32_t len; uint16_t flags, next; };
struct vq {
	struct vq_desc desc[8];
	struct { uint16_t flags, idx, ring[8], event; } avail;
	uint8_t pad[4096 - 128 - 22];
	volatile struct { uint16_t flags, idx; struct { uint32_t id, len; } ring[8]; } used;
	struct { uint32_t type, reserved; uint64_t sector; } req __attribute__((aligned(16)));
	volatile uint8_t status;
};
static vm_offset_t vio;
static struct vq *vq;
static uint64_t vq_phys, bounce_phys;
static uint8_t *bounce;
static uint16_t vq_last;

static int
virtio_go(uint64_t sector, uint32_t count, void *to, int write)
{
	vq->req.type = write ? 1 : 0;
	vq->desc[1].flags = write ? 1 : 1 | 2;
	if (write) {
		bcopy(to, bounce, count * SECTOR);
	}
	vq->req.sector = sector;
	vq->status = 0xff;
	__builtin_arm_dsb(0xf);
	vq->avail.ring[vq->avail.idx % 8] = 0;
	__builtin_arm_dsb(0xf);
	vq->desc[1].len = count * SECTOR;
	vq->avail.idx++;
	__builtin_arm_dsb(0xf);
	V32(0x50) = 0;
	while (*(volatile uint16_t *)&vq->used.idx == vq_last) {
	}
	vq_last++;
	__builtin_arm_dsb(0xf);
	if (vq->status != 0) {
		return EIO;
	}
	if (!write) {
		bcopy(bounce, to, count * SECTOR);
	}
	return 0;
}

static int
virtio_read(uint64_t sector, uint32_t count, void *to)
{
	return virtio_go(sector, count, to, 0);
}
static int
virtio_write(uint64_t sector, uint32_t count, void *from)
{
	return virtio_go(sector, count, from, 1);
}

static int
virtio_find(void)
{
	vm_offset_t at = 0;
	char kind[16] = "";

	/* boot-arg ld=virtio: QEMU's (the device tree is gone by now); without it nothing is touched there */
	if (!PE_parse_boot_argn("ld", kind, sizeof(kind)) || strcmp(kind, "virtio") != 0) {
		return ENXIO;
	}
	at = ml_io_map(0x0a000000, 0x4000);
	for (int i = 0; i < 32; i++) {
		vio = at + i * 0x200;
		if (V32(0) != 0x74726976 || V32(8) != 2) {
			continue;
		}
		if (V32(4) != 2) {
			printf("ld0: virtio-blk of version %u: start QEMU with virtio-mmio.force-legacy=false\n", V32(4));
			return ENXIO;
		}
		if (kmem_alloc_contig(kernel_map, (vm_offset_t *)&vq, 2 * PAGE_SIZE, PAGE_MASK, 0, 0, KMA_KOBJECT, VM_KERN_MEMORY_BSD) ||
		    kmem_alloc_contig(kernel_map, (vm_offset_t *)&bounce, BOUNCE, PAGE_MASK, 0, 0, KMA_KOBJECT, VM_KERN_MEMORY_BSD)) {
			return ENOMEM;
		}
		bzero(vq, 2 * PAGE_SIZE);
		vq_phys = ml_vtophys((vm_offset_t)vq);
		bounce_phys = ml_vtophys((vm_offset_t)bounce);
		V32(0x70) = 0;                  /* reset, then: there is a driver; VERSION_1 */
		V32(0x70) = 1 | 2;
		V32(0x24) = 1; V32(0x20) = 1;
		V32(0x24) = 0; V32(0x20) = 0;
		V32(0x70) = 1 | 2 | 8;
		V32(0x30) = 0; V32(0x38) = 8;
		V32(0x80) = (uint32_t)vq_phys; V32(0x84) = 0;
		V32(0x90) = (uint32_t)(vq_phys + offsetof(struct vq, avail)); V32(0x94) = 0;
		V32(0xa0) = (uint32_t)(vq_phys + offsetof(struct vq, used)); V32(0xa4) = 0;
		V32(0x44) = 1;
		V32(0x70) = 1 | 2 | 8 | 4;
		vq->desc[0] = (struct vq_desc){ vq_phys + offsetof(struct vq, req), 16, 1, 1 };
		vq->desc[1] = (struct vq_desc){ bounce_phys, BOUNCE, 1 | 2, 2 };
		vq->desc[2] = (struct vq_desc){ vq_phys + offsetof(struct vq, status), 1, 2, 0 };
		ld_sectors = V32(0x100) | (uint64_t)V32(0x104) << 32;
		uint32_t n = 0;
		if (PE_parse_boot_argn("ldsectors", &n, sizeof(n)) && n != 0 && n < ld_sectors) {
			ld_sectors = n;
		}
		ld_backend = virtio_read;
		ld_store = virtio_write;
		return 0;
	}
	return ENXIO;
}

/* --- the device --------------------------------------------------------------------------------------------------- */
extern int lemxmmc_find(ld_read_t *read, ld_read_t *write, uint64_t *sectors);

/* --- saves --------------------------------------------------------------------------------------------------------- */
#define SLOTS   (1u << 20)              /* 4 GB of pages */
#define MAGIC   0x4c454d58534156ull     /* LEMXSAV */
struct save_header { uint64_t magic, image, number; uint32_t pages, sum; };
static uint32_t *save_at;               /* for each page of the image: 0, or 1 + the slot it is in */
static uint32_t *save_used, *save_old;  /* a bit a slot: taken; taken by the last save only */
static uint8_t *save_dirty[2];          /* a byte for each 4 KB of the table: not yet in that copy of it */
static uint32_t save_table;             /* the table's length in pages of 4 KB */
static uint64_t save_first, save_number, save_image;
static uint32_t save_next, save_seconds;
static uint8_t *save_buffer;
#define TABLE_SECTOR(copy)      (save_first + 8 + (uint64_t)(copy) * (save_table * 8 + 8))      /* its header is the 8 sectors before */
#define SLOT_SECTOR(slot)       (save_first + 2 * (save_table * 8 + 8) + (uint64_t)(slot) * 8)
#define BIT(map, n)             ((map)[(n) / 32] & (1u << (n) % 32))

static uint32_t
save_sum(void)
{
	uint32_t a = 1, b = 0;

	for (uint32_t i = 0; i < save_table * (PG / 4); i++) {
		a += save_at[i];
		b += a;
	}
	return a ^ (b << 7 | b >> 25);
}

static int
save_load(int copy, const struct save_header *h)
{
	for (uint32_t i = 0; i < save_table; i += BOUNCE / PG) {
		if (ld_backend(TABLE_SECTOR(copy) + i * 8, MIN(BOUNCE / PG, save_table - i) * 8, (uint8_t *)save_at + i * PG)) {
			return 0;
		}
	}
	return save_sum() == h->sum;
}

static void
save_init(void)
{
	struct save_header h[2];
	uint32_t pages = (uint32_t)(ld_sectors / (PG / SECTOR)), fresh = 0, count = 0;

	if (!PE_parse_boot_argn("ldsave", &save_seconds, sizeof(save_seconds)) || save_seconds == 0 || ld_store == NULL) {
		return;
	}
	save_table = (pages * 4 + PG - 1) / PG;
	save_first = (ld_sectors + 0x1ffff) & ~0x1ffffull;
	if (kmem_alloc(kernel_map, (vm_offset_t *)&save_at, round_page(save_table * PG), VM_KERN_MEMORY_BSD) ||
	    kmem_alloc(kernel_map, (vm_offset_t *)&save_used, SLOTS / 8, VM_KERN_MEMORY_BSD) ||
	    kmem_alloc(kernel_map, (vm_offset_t *)&save_old, SLOTS / 8, VM_KERN_MEMORY_BSD) ||
	    kmem_alloc(kernel_map, (vm_offset_t *)&save_dirty[0], round_page(save_table), VM_KERN_MEMORY_BSD) ||
	    kmem_alloc(kernel_map, (vm_offset_t *)&save_dirty[1], round_page(save_table), VM_KERN_MEMORY_BSD) ||
	    kmem_alloc(kernel_map, (vm_offset_t *)&save_buffer, BOUNCE, VM_KERN_MEMORY_BSD)) {
		save_seconds = 0;
		return;
	}
	bzero(save_used, SLOTS / 8);
	bzero(save_old, SLOTS / 8);
	memset(save_dirty[0], 1, save_table);
	memset(save_dirty[1], 1, save_table);
	if (ld_backend(2, 1, save_buffer)) {
		save_seconds = 0;
		return;
	}
	bcopy(save_buffer + 104, &save_image, 8);       /* the volume's own number, in its header */
	PE_parse_boot_argn("ldfresh", &fresh, sizeof(fresh));
	for (int i = 0; i < 2; i++) {
		bzero(&h[i], sizeof(h[i]));
		if (ld_backend(TABLE_SECTOR(i) - 8, 1, save_buffer) == 0) {
			bcopy(save_buffer, &h[i], sizeof(h[i]));
		}
		if (h[i].magic != MAGIC || h[i].image != save_image || h[i].pages != pages) {
			h[i].number = 0;
		}
		save_number = MAX(save_number, h[i].number);
	}
	int first = h[1].number > h[0].number, got = -1;
	if (!fresh) {
		for (int i = 0; i < 2 && got < 0; i++) {
			int c = first ^ i;
			if (h[c].number != 0 && save_load(c, &h[c])) {
				got = c;
			}
		}
	}
	if (got < 0) {
		bzero(save_at, save_table * PG);
	} else {
		save_number = h[got].number;            /* the next goes into the other copy */
		for (uint32_t i = 0; i < pages; i++) {
			uint32_t slot = save_at[i] - 1;
			if (save_at[i] != 0 && slot < SLOTS) {
				save_used[slot / 32] |= 1u << slot % 32;
				count++;
			}
		}
	}
	printf("ld0: saved every %u s from sector %llu on; %s, %u pages\n", save_seconds, save_first,
	    got < 0 ? "nothing saved yet" : "going on from a save", count);
}

/* some of the pages in memory to places of their own; with the lock held. How many. */
static int
save_pages(uint32_t *from, uint32_t most)
{
	uint32_t pages = (uint32_t)(ld_sectors / (PG / SECTOR)), n = 0, p, run = 0, start = 0;

	for (p = *from; p < pages && n < most; p++) {
		if (ld_written[p] == NULL) {
			continue;
		}
		uint32_t tries = 0, slot = save_next;
		while (BIT(save_used, slot)) {
			slot = (slot + 1) % SLOTS;
			if (++tries == SLOTS) {
				return -1;
			}
		}
		save_next = (slot + 1) % SLOTS;
		/* neighbours go together */
		if (run != 0 && (slot != start + run || run == BOUNCE / PG)) {
			if (ld_store(SLOT_SECTOR(start), run * 8, save_buffer)) {
				return -1;
			}
			run = 0;
		}
		if (run == 0) {
			start = slot;
		}
		bcopy(ld_written[p], save_buffer + run++ * PG, PG);
		save_used[slot / 32] |= 1u << slot % 32;
		if (save_at[p] != 0) {
			save_old[(save_at[p] - 1) / 32] |= 1u << (save_at[p] - 1) % 32;
		}
		save_at[p] = slot + 1;
		save_dirty[0][p / (PG / 4)] = save_dirty[1][p / (PG / 4)] = 1;
		n++;
	}
	if (run != 0 && ld_store(SLOT_SECTOR(start), run * 8, save_buffer)) {
		return -1;
	}
	/* on the disk now: out of memory */
	for (uint32_t q = *from; q < p; q++) {
		if (ld_written[q] != NULL) {
			kmem_free(kernel_map, (vm_offset_t)ld_written[q], PG);
			ld_written[q] = NULL;
			ld_written_pages--;
		}
	}
	*from = p;
	return (int)n;
}

static int
save_all(void)
{
	uint32_t from = 0, total = 0, copy = (save_number + 1) & 1, tables = 0;
	uint64_t t0 = mach_absolute_time(), t1, ns;
	int n;

	/* most of it bit by bit, others in between; then what is left and the table in one go */
	while (from < ld_sectors / (PG / SECTOR)) {
		lck_mtx_lock(ld_lock);
		n = save_pages(&from, 64);
		lck_mtx_unlock(ld_lock);
		if (n < 0) {
			return EIO;
		}
		total += n;
	}
	lck_mtx_lock(ld_lock);
	t1 = mach_absolute_time();
	for (from = 0; from < ld_sectors / (PG / SECTOR);) {
		if ((n = save_pages(&from, SLOTS)) < 0) {
			goto bad;
		}
		total += n;
	}
	if (total != 0) {
		for (uint32_t i = 0; i < save_table; i++) {
			if (save_dirty[copy][i]) {
				if (ld_store(TABLE_SECTOR(copy) + i * 8, 8, (uint8_t *)save_at + i * PG)) {
					goto bad;
				}
				tables++;
			}
		}
		struct save_header h = { MAGIC, save_image, save_number + 1, (uint32_t)(ld_sectors / (PG / SECTOR)), save_sum() };
		bzero(save_buffer, SECTOR);
		bcopy(&h, save_buffer, sizeof(h));
		if (ld_store(TABLE_SECTOR(copy) - 8, 1, save_buffer)) {
			goto bad;
		}
		save_number++;
		bzero(save_dirty[copy], save_table);
		for (uint32_t i = 0; i < SLOTS / 32; i++) {
			save_used[i] &= ~save_old[i];
			save_old[i] = 0;
		}
	}
	lck_mtx_unlock(ld_lock);
	absolutetime_to_nanoseconds(mach_absolute_time() - t0, &ns);
	t0 = ns;
	absolutetime_to_nanoseconds(mach_absolute_time() - t1, &ns);
	if (total != 0 && (save_number < 6 || save_number % 20 == 0)) {
		printf("ld0: save %llu: %u pages, %u of the table, %llu ms, %llu of them alone\n", save_number, total, tables, t0 / 1000000, ns / 1000000);
	}
	return 0;
bad:
	lck_mtx_unlock(ld_lock);
	return EIO;
}

extern void IOSleep(unsigned milliseconds);
extern int sync_internal(void);
static void
save_thread(__unused void *arg, __unused wait_result_t w)
{
	for (;;) {
		IOSleep(save_seconds * 1000);
		sync_internal();
		if (save_all() != 0) {
			printf("ld0: saving failed: no more saves until the next start\n");
			return;
		}
	}
}


static int
ld_io(uint64_t at, uint32_t left, uint8_t *mem, int write)
{
	int error = 0;

	while (left != 0 && !error) {
		uint32_t page = (uint32_t)(at / PG), off = (uint32_t)(at % PG), n = MIN(left, PG - off);

		if (write) {
			if (ld_written[page] == NULL) {
				void *copy = NULL;

				if (kmem_alloc_kobject(kernel_map, (vm_offset_t *)&copy, PG, VM_KERN_MEMORY_BSD) != KERN_SUCCESS) {
					return ENOSPC;
				}
				if (n != PG && (error = ld_backend(save_seconds && save_at[page] ? SLOT_SECTOR(save_at[page] - 1) :
				    (uint64_t)page * (PG / SECTOR), PG / SECTOR, copy)) != 0) {
					kmem_free(kernel_map, (vm_offset_t)copy, PG);
					break;
				}
				ld_written[page] = copy;
				ld_written_pages++;
			}
			bcopy(mem, (uint8_t *)ld_written[page] + off, n);
		} else if (ld_written[page] != NULL) {
			bcopy((uint8_t *)ld_written[page] + off, mem, n);
		} else {
			/* as much as is in one piece on the disk */
			uint32_t slot = save_seconds ? save_at[page] : 0;

			for (uint32_t k = 1; n < left && n + PG <= BOUNCE && ld_written[page + k] == NULL &&
			    (save_seconds ? save_at[page + k] : 0) == (slot ? slot + k : 0); k++) {
				n += MIN(left - n, PG);
			}
			error = ld_backend(slot ? SLOT_SECTOR(slot - 1) + off / SECTOR : at / SECTOR, n / SECTOR, mem);
		}
		at += n;
		mem += n;
		left -= n;
	}
	return error;
}

static void
ld_strategy(struct buf *bp)
{
	uint64_t at = (uint64_t)buf_blkno(bp) * ld_secsize, size = ld_sectors * SECTOR;
	uint32_t count = buf_count(bp);
	caddr_t mem;
	int error;

	buf_setresid(bp, count);
	if (at >= size) {
		buf_seterror(bp, at == size ? 0 : EINVAL);
		buf_biodone(bp);
		return;
	}
	count = (uint32_t)MIN(count, size - at);
	if (buf_map(bp, &mem)) {
		buf_seterror(bp, ENOMEM);
		buf_biodone(bp);
		return;
	}
	lck_mtx_lock(ld_lock);
	error = ld_io(at, count, (uint8_t *)mem, !(buf_flags(bp) & B_READ));
	lck_mtx_unlock(ld_lock);
	buf_unmap(bp);
	if (error) {
		printf("ld0: %s of %u bytes at 0x%llx: error %d\n", (buf_flags(bp) & B_READ) ? "read" : "write", count, at, error);
		buf_seterror(bp, error);
	} else {
		buf_setresid(bp, buf_count(bp) - count);
	}
	buf_biodone(bp);
}

static int
ld_open(__unused dev_t dev, __unused int flags, __unused int type, __unused struct proc *p)
{
	return 0;
}
static int
ld_ioctl(__unused dev_t dev, u_long cmd, caddr_t data, __unused int flag, __unused struct proc *p)
{
	switch (cmd) {
	case DKIOCGETMAXBLOCKCOUNTREAD:
	case DKIOCGETMAXBLOCKCOUNTWRITE:
		*(uint64_t *)data = 2048;
		return 0;
	case DKIOCGETMAXSEGMENTCOUNTREAD:
	case DKIOCGETMAXSEGMENTCOUNTWRITE:
		*(uint64_t *)data = 256;
		return 0;
	case DKIOCGETBLOCKSIZE:
		*(uint32_t *)data = ld_secsize;
		return 0;
	case DKIOCSETBLOCKSIZE:
		if (*(uint32_t *)data < SECTOR || (*(uint32_t *)data & (SECTOR - 1))) {
			return EINVAL;
		}
		ld_secsize = *(uint32_t *)data;
		return 0;
	case DKIOCGETPHYSICALBLOCKSIZE:
		*(uint32_t *)data = SECTOR;
		return 0;
	case DKIOCISWRITABLE:
		*(uint32_t *)data = 1;
		return 0;
	case DKIOCGETBLOCKCOUNT:
		*(uint64_t *)data = ld_sectors * SECTOR / ld_secsize;
		return 0;
	case DKIOCSYNCHRONIZECACHE:
	case DKIOCSYNCHRONIZE:
		return 0;
	default:
		return ENOTTY;
	}
}
static struct bdevsw ld_bdevsw = {
	.d_open = ld_open, .d_close = ld_open, .d_strategy = ld_strategy, .d_ioctl = ld_ioctl, .d_dump = eno_dump, .d_psize = NULL, .d_type = D_DISK,
};

/* The disk's device number for rd=ld0, or -1. */
dev_t
lemxdisk_root(void)
{
	int major;
	lck_grp_t *grp;

	if (ld_dev != (dev_t)-1) {
		return ld_dev;
	}
	if (virtio_find() != 0 && lemxmmc_find(&ld_backend, &ld_store, &ld_sectors) != 0) {
		printf("ld0: no disk\n");
		return -1;
	}
	vm_size_t map = round_page((vm_size_t)(ld_sectors / (PG / SECTOR) + 1) * sizeof(void *));
	if (kmem_alloc(kernel_map, (vm_offset_t *)&ld_written, map, VM_KERN_MEMORY_BSD) != KERN_SUCCESS) {
		return -1;
	}
	bzero(ld_written, map);
	grp = lck_grp_alloc_init("lemxdisk", LCK_GRP_ATTR_NULL);
	ld_lock = lck_mtx_alloc_init(grp, LCK_ATTR_NULL);
	major = bdevsw_add(-1, &ld_bdevsw);
	if (major < 0) {
		return -1;
	}
	ld_dev = makedev(major, 0);
	devfs_make_node(ld_dev, DEVFS_BLOCK, UID_ROOT, GID_OPERATOR, 0600, "ld0");
	printf("ld0: %llu MB, writes kept in memory\n", ld_sectors / 2048);
	save_init();
	if (save_seconds != 0) {
		thread_t t;
		kernel_thread_start(save_thread, NULL, &t);
		thread_deallocate(t);
	}
	return ld_dev;
}
