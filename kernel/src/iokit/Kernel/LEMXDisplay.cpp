/*
 * LEMXDisplay: the display as watchOS 6 asks for it (IOMobileFramebuffer.framework, 32-bit), on the framebuffer the
 * boot loader left. After HakiOS's MiniIOMobileFramebuffer; the numbers and the swap request here were read out of
 * watchOS 6.3.1's own framework. Surfaces are those of Apple's IOSurface kext (tools/kextlink.py), whose table is read
 * directly: IOSurfaceRoot +0x80 table by number, +0x84 its length, +0xa4 lock; IOSurface +8 number, +0x24 memory.
 */
#include <IOKit/IOLib.h>
#include <IOKit/IOLocks.h>
#include <IOKit/IOKitKeys.h>
#include <IOKit/IOService.h>
#include <IOKit/IOUserClient.h>
#include <IOKit/IOMemoryDescriptor.h>
#include <kern/thread_call.h>
#include <kern/clock.h>
#include <pexpert/pexpert.h>
extern "C" {
#include <console/video_console.h>
#include <machine/machine_routines.h>
extern vm_offset_t io_map(vm_map_offset_t phys_addr, vm_size_t size, unsigned int flags);
extern vm_offset_t ml_vtophys(vm_offset_t vaddr);
#include <sys/proc.h>
extern struct vc_info vinfo;
}

/* the Series 3's 42 mm screen: what the system has layouts for */
#define FB_WIDTH        312
#define FB_HEIGHT       390
#define FB_DPI          302
#define FB_TYPES        8
#define FB_VSYNC        5
#define SWAP_SIZE       632
#define SWAP_LAYERS     3
#define SWAP_SURFACE    0x44            /* number of each layer's surface */
#define SWAP_SOURCE     0x50            /* x, y, width, height in it */
#define SWAP_DEST       0x98            /* ... and on the display */
#define SWAP_SET        0xc8            /* a bit for each layer given */

extern "C" { extern volatile uint32_t lemx_frames; volatile uint32_t lemx_frames; extern volatile int lemx_dark; volatile int lemx_dark; }

class IOMobileFramebuffer : public IOService
{
	OSDeclareDefaultStructors(IOMobileFramebuffer);
public:
	IOLock * fLock;
	SInt32 fSwap;
	uint32_t fShown;
	uint32_t fOutWidth, fOutHeight; /* the picture's size on the panel */
	uint8_t * fPanel;               /* its pixels, and size */
	uint32_t fPanelWidth, fPanelHeight, fRow;
	uint32_t * fKept;               /* the picture while the screen is off */
	IOService * fRoot;              /* IOSurfaceRoot */

	virtual bool start(IOService * provider) APPLE_KEXT_OVERRIDE;
	void present(const uint8_t * request);
	void power(bool on);
	void draw(uint32_t surface, const uint32_t * from, const uint32_t * to, bool first);
};
OSDefineMetaClassAndStructors(IOMobileFramebuffer, IOService);

bool
IOMobileFramebuffer::start(IOService * provider)
{
	uint32_t zoom = 128;            /* boot-arg fbzoom=: per cent; 128 is the most that leaves the corners inside the circle */

	if (!IOService::start(provider) || vinfo.v_baseaddr == 0 || vinfo.v_depth != 32) {
		IOLog("LEMXDisplay: no framebuffer\n");
		return false;
	}
	PE_parse_boot_argn("fbzoom", &zoom, sizeof(zoom));
	fPanel = (uint8_t *)vinfo.v_baseaddr;
	fPanelWidth = vinfo.v_width;
	fPanelHeight = vinfo.v_height;
	fRow = vinfo.v_rowbytes;
	if (fPanelWidth == 448 && fRow == 2560) {
		/* the text's square inside the round panel (boot/shim.c): the picture has the whole of it, 640 x 640 */
		vm_offset_t all = io_map((vinfo.v_physaddr ? vinfo.v_physaddr : ml_vtophys(vinfo.v_baseaddr)) - 96 * 2560 - 96 * 4, 2560 * 640, 0x6 /* VM_WIMG_WCOMB */);
		if (all != 0) {
			fPanel = (uint8_t *)all;
			fPanelWidth = 640;
			fPanelHeight = 572;     /* of the 640 lines the glass shows these: its bottom is cut straight */
		}
	}
	fOutWidth = min(FB_WIDTH * zoom / 100, fPanelWidth);
	fOutHeight = min(FB_HEIGHT * zoom / 100, fPanelHeight);
	fLock = IOLockAlloc();
	setProperty(kIOUserClientClassKey, "IOMobileFramebufferUserClient");
	setProperty("DisplayWidth", FB_WIDTH, 32);
	setProperty("DisplayHeight", FB_HEIGHT, 32);
	setProperty("canvas_width", FB_WIDTH, 32);
	setProperty("canvas_height", FB_HEIGHT, 32);
	setName("disp0");
	registerService();
	IOLog("LEMXDisplay: %ux%u, shown %ux%u on %ux%u\n", FB_WIDTH, FB_HEIGHT, fOutWidth, fOutHeight,
	    fPanelWidth, fPanelHeight);
	return fLock != NULL;
}

/* One layer; with the lock held. */
void
IOMobileFramebuffer::draw(uint32_t number, const uint32_t * from, const uint32_t * to, bool first)
{
	IOMemoryDescriptor * memory = NULL;
	uint32_t f[16];                 /* the surface's fields from +0x60 */

	if (fRoot == NULL) {
		OSDictionary * match = serviceMatching("IOSurfaceRoot");
		OSIterator * found = match ? getMatchingServices(match) : NULL;
		if (found != NULL && (fRoot = OSDynamicCast(IOService, found->getNextObject())) != NULL) {
			fRoot->retain();
		}
		OSSafeReleaseNULL(found);
		OSSafeReleaseNULL(match);
		if (fRoot == NULL) {
			return;
		}
	}
	const uint8_t * root = (const uint8_t *)fRoot;
	IORecursiveLock * lock = *(IORecursiveLock * const *)(root + 0xa4);
	IORecursiveLockLock(lock);
	if (number < *(const uint32_t *)(root + 0x84)) {
		const uint8_t * s = (*(const uint8_t * const * const *)(root + 0x80))[number];
		if (s != NULL) {
			memcpy(f, s + 0x60, sizeof(f));
			memory = *(IOMemoryDescriptor * const *)(s + 0x24);
			if (memory != NULL) {
				memory->retain();
			}
		}
	}
	IORecursiveLockUnlock(lock);
	if (fShown < 2) {
		printf("LEMXDisplay: surface %u memory %p (%lu) from %x %x %x %x to %x %x %x %x\n", number, memory,
		    memory ? (unsigned long)memory->getLength() : 0, from[0], from[1], from[2], from[3], to[0], to[1], to[2], to[3]);
		if (memory != NULL) {
			for (unsigned i = 0; i < 16; i += 4) {
				printf("LEMXDisplay:  +%x %08x %08x %08x %08x\n", 0x60 + 4 * i, f[i], f[i + 1], f[i + 2], f[i + 3]);
			}
		}
	}
	if (memory == NULL) {
		return;
	}

	IOMemoryMap * map = memory->createMappingInTask(kernel_task, 0, kIOMapAnywhere | kIOMapReadOnly);
	uint32_t row = f[(0x6c - 0x60) / 4], length = (uint32_t)memory->getLength();
	if (map != NULL && row >= 4 * FB_WIDTH && length >= row) {
		const uint8_t * pixels = (const uint8_t *)map->getVirtualAddress();
		uint32_t rows = length / row, columns = row / 4;
		uint32_t left = (fPanelWidth - fOutWidth) / 2, top = (fPanelHeight - fOutHeight) / 2;
		uint32_t stepX = (FB_WIDTH << 16) / fOutWidth, stepY = (FB_HEIGHT << 16) / fOutHeight;

		for (uint32_t y = 0; y < fOutHeight; y++) {
			uint32_t sy = (y * stepY) >> 16, * out = (uint32_t *)(fPanel + (top + y) * fRow) + left;
			if (sy < to[1] || sy - to[1] >= to[3] || sy - to[1] + from[1] >= rows) {
				continue;
			}
			const uint32_t * in = (const uint32_t *)(pixels + (sy - to[1] + from[1]) * row);
			for (uint32_t x = 0, at = 0; x < fOutWidth; x++, at += stepX) {
				uint32_t sx = at >> 16;
				if (sx < to[0] || sx - to[0] >= to[2] || sx - to[0] + from[0] >= columns) {
					continue;
				}
				uint32_t p = in[sx - to[0] + from[0]], alpha = p >> 24;
				if (!first && alpha != 255) {   /* over what is there; colours are premultiplied */
					uint32_t under = out[x], keep = 255 - alpha;
					p += ((((under & 0xff00ff) * keep) >> 8) & 0xff00ff) + ((((under >> 8) & 0xff) * keep) & 0xff00);
				}
				out[x] = p | 0xff000000;
			}
		}
	}
	OSSafeReleaseNULL(map);
	memory->release();
}

/* watchOS switches the screen off or on: what was there is kept, as it draws nothing new for that */
void
IOMobileFramebuffer::power(bool on)
{
	uint32_t size = fRow * (fRow == 2560 ? 640 : fPanelHeight);

	IOLockLock(fLock);
	if (fShown != 0 && on == (lemx_dark != 0)) {
		if (fKept == NULL) {
			fKept = (uint32_t *)IOMalloc(size);
		}
		if (!on) {
			for (uint32_t i = 0; i < size / 4; i++) {
				if (fKept != NULL) {
					fKept[i] = ((volatile uint32_t *)fPanel)[i];
				}
				((volatile uint32_t *)fPanel)[i] = 0xff000000;
			}
		} else if (fKept != NULL) {
			for (uint32_t i = 0; i < size / 4; i++) {
				((volatile uint32_t *)fPanel)[i] = fKept[i];
			}
		}
		lemx_dark = !on;
		printf("LEMXDisplay: screen %s\n", on ? "on" : "off");
	}
	IOLockUnlock(fLock);
}

void
IOMobileFramebuffer::present(const uint8_t * r)
{
	uint32_t set = *(const uint32_t *)(r + SWAP_SET);
	bool first = true;

	IOLockLock(fLock);
	if (fShown == 0) {
		PE_initialize_console(NULL, kPEReleaseScreen);  /* no more text over it */
		for (uint32_t i = 0; i < fRow * (fRow == 2560 ? 640 : fPanelHeight) / 4; i++) {
			((volatile uint32_t *)fPanel)[i] = 0xff000000;
		}
		for (unsigned i = 0; i < SWAP_LAYERS + 5; i++) {
			const uint32_t * w = (const uint32_t *)(r + 0x40 + 32 * i);
			printf("LEMXDisplay: swap +%x %x %x %x %x %x %x %x %x\n", 0x40 + 32 * i, w[0], w[1], w[2], w[3], w[4], w[5], w[6], w[7]);
		}
	}
	uint8_t * panel = fPanel;
	if (lemx_dark && fKept != NULL) {
		fPanel = (uint8_t *)fKept;
	}
	for (unsigned i = 0; i < SWAP_LAYERS; i++) {
		uint32_t surface = *(const uint32_t *)(r + SWAP_SURFACE + 4 * i);
		if ((set & (1u << i)) && surface != 0) {
			draw(surface, (const uint32_t *)(r + SWAP_SOURCE + 16 * i), (const uint32_t *)(r + SWAP_DEST + 16 * i), first);
			first = false;
		}
	}
	fPanel = panel;
	lemx_frames++;
	if (++fShown % 100 == 0) {
		printf("LEMXDisplay: %u frames\n", fShown);
	}
	IOLockUnlock(fLock);
}

class IOMobileFramebufferUserClient : public IOUserClient
{
	OSDeclareDefaultStructors(IOMobileFramebufferUserClient);

	task_t fTask;
	IOMobileFramebuffer * fOwner;
	IOLock * fLock;
	mach_port_t fPorts[FB_TYPES];
	mach_vm_address_t fCallbacks[FB_TYPES];
	io_user_reference_t fRefcons[FB_TYPES];
	thread_call_t fCall;
	uint64_t fCount, fDue;
	bool fRunning, fClosed;

	static void fired(thread_call_param_t self, thread_call_param_t) { ((IOMobileFramebufferUserClient *)self)->vsync(); }
	void vsync(void);
	void armNext(void);
	IOReturn method(uint32_t selector, IOExternalMethodArguments * args);
public:
	virtual bool initWithTask(task_t task, void * id, UInt32 type, OSDictionary * properties) APPLE_KEXT_OVERRIDE;
	virtual bool start(IOService * provider) APPLE_KEXT_OVERRIDE;
	virtual IOReturn clientClose(void) APPLE_KEXT_OVERRIDE;
	virtual void free(void) APPLE_KEXT_OVERRIDE;
	virtual IOReturn registerNotificationPort(mach_port_t port, UInt32 type, io_user_reference_t refCon) APPLE_KEXT_OVERRIDE;
	virtual IOReturn externalMethod(uint32_t selector, IOExternalMethodArguments * args, IOExternalMethodDispatch *,
	    OSObject *, void *) APPLE_KEXT_OVERRIDE;
};
OSDefineMetaClassAndStructors(IOMobileFramebufferUserClient, IOUserClient);

bool
IOMobileFramebufferUserClient::initWithTask(task_t task, void * id, UInt32 type, OSDictionary * properties)
{
	char name[32] = "?";

	if (!IOUserClient::initWithTask(task, id, type, properties)) {
		return false;
	}
	fTask = task;
	task_reference(task);
	proc_selfname(name, sizeof(name));
	printf("LEMXDisplay: opened by %s, type %u\n", name, (unsigned)type);
	return true;
}

bool
IOMobileFramebufferUserClient::start(IOService * provider)
{
	fOwner = OSDynamicCast(IOMobileFramebuffer, provider);
	if (fOwner == NULL || !IOUserClient::start(provider)) {
		return false;
	}
	fLock = IOLockAlloc();
	fCall = thread_call_allocate(&IOMobileFramebufferUserClient::fired, this);
	return fLock != NULL && fCall != NULL;
}

IOReturn
IOMobileFramebufferUserClient::clientClose(void)
{
	if (fLock != NULL) {
		IOLockLock(fLock);
		fClosed = true;
		IOLockUnlock(fLock);
	}
	if (fCall != NULL) {
		thread_call_cancel_wait(fCall);
	}
	if (!isInactive()) {
		terminate();
	}
	return kIOReturnSuccess;
}

void
IOMobileFramebufferUserClient::free(void)
{
	if (fCall != NULL) {
		thread_call_cancel_wait(fCall);
		thread_call_free(fCall);
	}
	for (unsigned i = 0; i < FB_TYPES; i++) {
		if (fPorts[i] != NULL) {
			releaseNotificationPort(fPorts[i]);
		}
	}
	if (fLock != NULL) {
		IOLockFree(fLock);
	}
	if (fTask != NULL) {
		task_deallocate(fTask);
	}
	IOUserClient::free();
}

IOReturn
IOMobileFramebufferUserClient::registerNotificationPort(mach_port_t port, UInt32 type, io_user_reference_t refCon)
{
	mach_port_t old;

	if (type >= FB_TYPES) {
		return kIOReturnBadArgument;
	}
	IOLockLock(fLock);
	old = fPorts[type];
	fPorts[type] = port;
	if (type == FB_VSYNC && port != NULL && fCallbacks[type] != 0 && !fRunning && !fClosed) {
		fRunning = true;
		armNext();
	}
	IOLockUnlock(fLock);
	if (old != NULL) {
		releaseNotificationPort(old);
	}
	return kIOReturnSuccess;
}

void
IOMobileFramebufferUserClient::armNext(void)
{
	uint64_t period, now = mach_absolute_time();

	nanoseconds_to_absolutetime(NSEC_PER_SEC / 60, &period);
	fDue += period;
	if (fDue <= now || fDue > now + 2 * period) {
		fDue = now + period;
	}
	thread_call_enter_delayed(fCall, fDue);
}

void
IOMobileFramebufferUserClient::vsync(void)
{
	IOLockLock(fLock);
	if (fClosed || fCallbacks[FB_VSYNC] == 0 || fPorts[FB_VSYNC] == NULL) {
		fRunning = false;
	} else {
		OSAsyncReference64 ref;
		uint64_t now = fDue;
		io_user_reference_t args[6] = { (uint32_t)now, now >> 32, (uint32_t)now, now >> 32, (uint32_t)++fCount, 0 };

		setAsyncReference64(ref, fPorts[FB_VSYNC], fCallbacks[FB_VSYNC], fRefcons[FB_VSYNC], fTask);
		armNext();
		sendAsyncResult64WithOptions(ref, kIOReturnSuccess, args, 6, kIOUserNotifyOptionCanDrop);
	}
	IOLockUnlock(fLock);
}

IOReturn
IOMobileFramebufferUserClient::externalMethod(uint32_t selector, IOExternalMethodArguments * args, IOExternalMethodDispatch *,
    OSObject *, void *)
{
	IOReturn r = fClosed ? kIOReturnNotOpen : method(selector, args);

	if (r == kIOReturnSuccess && args->asyncWakePort != MACH_PORT_NULL) {
		releaseAsyncReference64(args->asyncReference);
	}
	return r;
}

/* boot-arg fbtrace=1: every call is told, not only the first two of a kind */
static bool
fbtrace(void)
{
	static int v = -1;
	if (v < 0) {
		v = 0;
		PE_parse_boot_argn("fbtrace", &v, sizeof(v));
	}
	return v != 0;
}

IOReturn
IOMobileFramebufferUserClient::method(uint32_t selector, IOExternalMethodArguments * args)
{
	static uint8_t traced[128];
	const uint64_t * in = args->scalarInput;
	uint64_t * out = args->scalarOutput;

	if (selector < 128 && (traced[selector] < 2 || (fbtrace() && selector != 4 && selector != 5 && selector != 77))) {
		traced[selector]++;
		printf("LEMXDisplay: call %u (%u numbers in: %llx %llx %llx, %u out; %u bytes in, %u out)\n", selector,
		    args->scalarInputCount, args->scalarInputCount > 0 ? in[0] : 0, args->scalarInputCount > 1 ? in[1] : 0,
		    args->scalarInputCount > 2 ? in[2] : 0, args->scalarOutputCount, args->structureInputSize, args->structureOutputSize);
	}
	/* what is not known is accepted, and answered with zeros */
	if (args->scalarOutputCount != 0) {
		bzero(out, args->scalarOutputCount * sizeof(out[0]));
	}
	if (args->structureOutput != NULL) {
		bzero(args->structureOutput, args->structureOutputSize);
	}
	switch (selector) {
	case 3:                 /* the display's own surface: there is none */
		return kIOReturnUnsupported;
	case 4:                 /* begin a swap: its number */
		if (args->scalarOutputCount < 1) {
			return kIOReturnBadArgument;
		}
		out[0] = OSIncrementAtomic(&fOwner->fSwap) + 1;
		break;
	case 5:                 /* show it */
		if (args->structureInput == NULL || args->structureInputSize != SWAP_SIZE) {
			return kIOReturnBadArgument;
		}
		fOwner->present((const uint8_t *)args->structureInput);
		break;
	case 7:                 /* the display's number */
		if (args->scalarOutputCount >= 1) {
			out[0] = 1;
		}
		break;
	case 8:                 /* its size */
		if (args->scalarOutputCount < 2) {
			return kIOReturnBadArgument;
		}
		out[0] = FB_WIDTH;
		out[1] = FB_HEIGHT;
		break;
	case 12:                /* power */
		if (args->scalarInputCount >= 1) {
			fOwner->power(in[0] != 0);
		}
		break;
	case 18:                /* is it the main display? */
		if (args->scalarOutputCount >= 1) {
			out[0] = 1;
		}
		break;
	case 28:
		if (args->scalarOutputCount >= 1) {
			out[0] = FB_DPI;
		}
		break;
	case 72:                /* notify: function (0: no more), its argument, which */
		if (args->scalarInputCount < 3 || in[2] >= FB_TYPES) {
			return kIOReturnBadArgument;
		}
		IOLockLock(fLock);
		fCallbacks[in[2]] = in[0];
		fRefcons[in[2]] = in[1];
		if (in[2] == FB_VSYNC && in[0] != 0 && fPorts[FB_VSYNC] != NULL && !fRunning && !fClosed) {
			fRunning = true;
			armNext();
		}
		IOLockUnlock(fLock);
		break;
	case 77:
		if (args->scalarOutputCount >= 1) {
			out[0] = mach_absolute_time();
		}
		break;
	default:
		break;
	}
	return kIOReturnSuccess;
}

void LEMXDisplayStart(IOService * provider);
void
LEMXDisplayStart(IOService * provider)
{
	IOMobileFramebuffer * display = new IOMobileFramebuffer;

	if (display != NULL && display->init() && display->attach(provider)) {
		if (!display->start(provider)) {
			display->detach(provider);
		}
	}
	OSSafeReleaseNULL(display);
}
