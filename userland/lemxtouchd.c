/*
 * Touches and the button, from /dev/lemxtouch (bsd/dev/lemxtouch.c) to Apple's HID system: a touch screen of our own making
 * (IOHIDUserDevice), which IOHIDFamily's event driver and backboardd take for the watch's. Started by lemx_keybagd.
 */
#include <dlfcn.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <mach/mach_time.h>
#include <CoreFoundation/CoreFoundation.h>

struct event { uint8_t type, down; uint16_t x, y, code; };      /* type 0: a finger, x and y in the picture's pixels; 1: the button */
#define W 312
#define H 390
#define U16(v) (v) & 0xff, (v) >> 8

static const uint8_t screen[] = {
	0x05, 0x0d, 0x09, 0x04, 0xa1, 0x01, 0x85, 1,            /* digitizer: touch screen, report 1 */
	0x05, 0x0d, 0x09, 0x22, 0xa1, 0x02,                     /*  a finger */
	0x09, 0x42, 0x09, 0x32, 0x15, 0, 0x25, 1, 0x75, 1, 0x95, 2, 0x81, 0x02,        /* touching, in range */
	0x95, 6, 0x81, 0x03,
	0x09, 0x51, 0x25, 10, 0x75, 8, 0x95, 1, 0x81, 0x02,     /* which */
	0x05, 0x01, 0x09, 0x30, 0x26, U16(W), 0x35, 0, 0x46, U16(W), 0x75, 16, 0x81, 0x02,
	0x09, 0x31, 0x26, U16(H), 0x46, U16(H), 0x81, 0x02,
	0xc0, 0xc0,
};
static const uint8_t buttons[] = {
	0x05, 0x0c, 0x09, 0x01, 0xa1, 0x01, 0x85, 1,            /* consumer control: menu (the crown), power (the side button) */
	0x09, 0x40, 0x09, 0x30, 0x15, 0, 0x25, 1, 0x75, 1, 0x95, 2, 0x81, 0x02, 0x95, 6, 0x81, 0x03, 0xc0,
};

static void *cf, *io;
#define F(lib, name) ((__typeof__(&name))dlsym(lib, #name))
typedef void *(*create_t)(CFAllocatorRef, CFDictionaryRef);
typedef int (*report_t)(void *, uint8_t *, CFIndex);

static void
put(CFMutableDictionaryRef d, const char *key, const void *value)
{
	CFStringRef k = F(cf, CFStringCreateWithCString)(NULL, key, kCFStringEncodingUTF8);
	F(cf, CFDictionarySetValue)(d, k, value);
}
static void
num(CFMutableDictionaryRef d, const char *key, int v)
{
	put(d, key, F(cf, CFNumberCreate)(NULL, kCFNumberIntType, &v));
}
static void *
device(const char *name, const uint8_t *descriptor, int length, int page, int usage)
{
	CFMutableDictionaryRef d = F(cf, CFDictionaryCreateMutable)(NULL, 0, dlsym(cf, "kCFTypeDictionaryKeyCallBacks"),
	    dlsym(cf, "kCFTypeDictionaryValueCallBacks"));
	put(d, "ReportDescriptor", F(cf, CFDataCreate)(NULL, descriptor, length));
	put(d, "Product", F(cf, CFStringCreateWithCString)(NULL, name, kCFStringEncodingUTF8));
	put(d, "Transport", F(cf, CFStringCreateWithCString)(NULL, "SPI", kCFStringEncodingUTF8));
	put(d, "Built-In", *(void **)dlsym(cf, "kCFBooleanTrue"));
	num(d, "VendorID", 0x05ac);
	num(d, "ProductID", 0x4c58);
	num(d, "PrimaryUsagePage", page);
	num(d, "PrimaryUsage", usage);
	void *u = ((create_t)dlsym(io, "IOHIDUserDeviceCreate"))(NULL, d);
	printf("lemxtouchd: %s: %s\n", name, u ? "made" : "NOT made");
	return u;
}

int
main(void)
{
	struct event e;
	int f, last = -1;

	setvbuf(stdout, NULL, _IOLBF, 0);
	cf = dlopen("/System/Library/Frameworks/CoreFoundation.framework/CoreFoundation", RTLD_NOW);
	io = dlopen("/System/Library/Frameworks/IOKit.framework/Versions/A/IOKit", RTLD_NOW);
	if (cf == NULL || io == NULL || dlsym(io, "IOHIDUserDeviceCreate") == NULL) {
		printf("lemxtouchd: %s\n", dlerror());
		return 1;
	}
	while ((f = open("/dev/lemxtouch", O_RDONLY)) < 0) {
		sleep(1);
	}
	void *s = NULL, *b = NULL;
	while (s == NULL || b == NULL) {
		s = s ? s : device("LEMX touch screen", screen, sizeof(screen), 0x0d, 4);
		b = b ? b : device("LEMX button", buttons, sizeof(buttons), 0x0c, 1);
		if (s == NULL || b == NULL) {
			sleep(2);
		}
	}
	report_t report = (report_t)dlsym(io, "IOHIDUserDeviceHandleReport");
	while (read(f, &e, sizeof(e)) == sizeof(e)) {
		int r;
		if (e.type == 0) {
			uint8_t t[] = { 1, e.down ? 3 : 0, 1, U16(e.x), U16(e.y) };
			r = report(s, t, sizeof(t));
		} else {
			uint8_t t[] = { 1, e.down ? e.code : 0 };
			r = report(b, t, sizeof(t));
		}
		if (e.type != 0 || e.down != last || r != 0) {
			printf("lemxtouchd: %s %s at %d,%d: 0x%x\n", e.type ? "button" : "finger", e.down ? "down" : "up", e.x, e.y, r);
		}
		last = e.down;
	}
	return 0;
}
