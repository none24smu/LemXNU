/*
 * LEMXBattery: the battery as powerd asks for it (IOPMPowerSource), from bsd/dev/lemxtouch_hw.c's measurements.
 */
#include <IOKit/IOLib.h>
#include <IOKit/IOKitKeys.h>
#include <IOKit/pwr_mgt/IOPM.h>
#include <IOKit/pwr_mgt/IOPMPowerSource.h>
#include <kern/thread.h>
extern "C" {
#include "../../bsd/dev/lemxbattery.h"
}
#define FULL_MAH 799

class LEMXBattery : public IOPMPowerSource
{
	OSDeclareDefaultStructors(LEMXBattery);
public:
	virtual bool start(IOService * provider) APPLE_KEXT_OVERRIDE;
	void update(void);
private:
	void number(const char * key, long long value);
	void flag(const char * key, bool value) { setProperty(key, value ? kOSBooleanTrue : kOSBooleanFalse); }
	static void loop(void * self, wait_result_t);
};
OSDefineMetaClassAndStructors(LEMXBattery, IOPMPowerSource);

void
LEMXBattery::number(const char * key, long long value)
{
	setProperty(key, (unsigned long long)value, 32);
}

void
LEMXBattery::update(void)
{
	struct lemx_battery_state b = lemx_battery;
	clock_sec_t secs;
	clock_usec_t usecs;

	number("AppleRawCurrentCapacity", b.percent * FULL_MAH / 100);
	number("AppleRawMaxCapacity", FULL_MAH);
	number("DesignCapacity", FULL_MAH);
	number("NominalChargeCapacity", FULL_MAH);
	number("Temperature", b.celsius * 100);
	number("InstantAmperage", b.milliamps);
	flag("AppleRawExternalConnected", b.cable);
	flag("FullyCharged", b.full);
	clock_get_calendar_microtime(&secs, &usecs);
	number("UpdateTime", secs);
	setBatteryInstalled(b.present);
	setExternalConnected(b.cable);
	setExternalChargeCapable(b.cable);
	setIsCharging(b.charging);
	setCurrentCapacity(b.percent);
	setMaxCapacity(100);
	setVoltage(b.millivolts);
	setAmperage(b.milliamps);
	setAtWarnLevel(b.percent <= 10 && !b.cable);
	setAtCriticalLevel(b.percent <= 1 && !b.cable);
	updateStatus();
}

void
LEMXBattery::loop(void * self, wait_result_t)
{
	unsigned seen = 0;

	for (;;) {
		IOSleep(2000);
		if (lemx_battery.number != seen) {
			seen = lemx_battery.number;
			((LEMXBattery *)self)->update();
		}
	}
}

bool
LEMXBattery::start(IOService * provider)
{
	thread_t t;

	if (!IOPMPowerSource::start(provider)) {
		return false;
	}
	setProperty("built-in", kOSBooleanTrue);
	setProperty("BatterySerialNumber", "LEMX00000001");
	setProperty("Serial", "LEMX00000001");
	number("CycleCount", 1);
	setCycleCount(1);
	update();
	registerService();
	if (kernel_thread_start(&LEMXBattery::loop, this, &t) == KERN_SUCCESS) {
		thread_deallocate(t);
	}
	return true;
}

void LEMXBatteryStart(IOService * provider);
void
LEMXBatteryStart(IOService * provider)
{
	LEMXBattery * b = new LEMXBattery;

	if (b != NULL && b->init() && b->attach(provider) && !b->start(provider)) {
		b->detach(provider);
	}
	OSSafeReleaseNULL(b);
}
