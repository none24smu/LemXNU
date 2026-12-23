/*
 * LEMXPlatform: the platform expert and boot processor for the LEMX watch (MT6739), and for QEMU's virt board.
 * Apple's are in closed kexts (AppleARMPlatform, AppleT8004). After HakiOS's GenericARMPE, for one 32-bit processor.
 */
extern "C" {
#include <pexpert/pexpert.h>
}
#include <machine/machine_routines.h>
#include <IOKit/IOPlatformExpert.h>
#include <IOKit/IODeviceTreeSupport.h>
#include <IOKit/IOLib.h>
#include <IOKit/IOCPU.h>
#include <IOKit/IOKitKeys.h>
#include <IOKit/IOUserClient.h>

void MiniAppleKeyStoreStart(void);
void MiniAMFIStart(void);
extern "C" uint32_t lemx_clock(uint32_t set);        /* bsd/dev/lemxtouch_hw.c */
void LEMXDisplayStart(IOService * provider);
void LEMXBatteryStart(IOService * provider);

class LEMXCPU : public IOCPU
{
	OSDeclareDefaultStructors(LEMXCPU);
public:
	virtual bool start(IOService * provider) APPLE_KEXT_OVERRIDE;
	virtual void initCPU(bool boot) APPLE_KEXT_OVERRIDE { setCPUState(kIOCPUStateRunning); }
	virtual void quiesceCPU(void) APPLE_KEXT_OVERRIDE { }
	virtual kern_return_t startCPU(vm_offset_t, vm_offset_t) APPLE_KEXT_OVERRIDE { return KERN_FAILURE; }
	virtual void haltCPU(void) APPLE_KEXT_OVERRIDE { }
	virtual const OSSymbol * getCPUName(void) APPLE_KEXT_OVERRIDE { return OSSymbol::withCStringNoCopy("Primary0"); }
};
OSDefineMetaClassAndStructors(LEMXCPU, IOCPU);

bool
LEMXCPU::start(IOService * provider)
{
	ml_processor_info_t info;
	perfmon_interrupt_handler_func pmi = NULL;

	if (!IOCPU::start(provider)) {
		return false;
	}
	setCPUNumber(0);
	setCPUState(kIOCPUStateUninitalized);
	bzero(&info, sizeof(info));
	info.cpu_id = (cpu_id_t)this;
	if (ml_processor_register(&info, &machProcessor, &ipi_handler, &pmi) != KERN_SUCCESS) {
		IOLog("LEMXCPU: ml_processor_register failed\n");
		return false;
	}
	processor_start(machProcessor);
	registerService();
	return true;
}

/*
 * What /usr/libexec/watchdogd looks for: it aborts, over and over, without. Every question is answered 0 (not enabled):
 * the SoC's own watchdog is the kernel's business (pe_mt6739.c).
 */
class IOWatchdogUserClient : public IOUserClient
{
	OSDeclareDefaultStructors(IOWatchdogUserClient);
public:
	virtual IOReturn clientClose(void) APPLE_KEXT_OVERRIDE { terminate(); return kIOReturnSuccess; }
	virtual IOReturn externalMethod(uint32_t selector, IOExternalMethodArguments * args, IOExternalMethodDispatch *,
	    OSObject *, void *) APPLE_KEXT_OVERRIDE
	{
		if (args->scalarOutputCount != 0) {
			bzero(args->scalarOutput, args->scalarOutputCount * sizeof(args->scalarOutput[0]));
		}
		if (args->structureOutput != NULL) {
			bzero(args->structureOutput, args->structureOutputSize);
		}
		return kIOReturnSuccess;
	}
};
OSDefineMetaClassAndStructors(IOWatchdogUserClient, IOUserClient);

class IOWatchdog : public IOService
{
	OSDeclareDefaultStructors(IOWatchdog);
public:
	virtual bool start(IOService * provider) APPLE_KEXT_OVERRIDE
	{
		if (!IOService::start(provider)) {
			return false;
		}
		setProperty(kIOUserClientClassKey, "IOWatchdogUserClient");
		setProperty("IOPMUBootErrorClear", 0ULL, 32);   /* watchdogd: the power chip's record of failed starts, none */
		registerService();
		return true;
	}
};
OSDefineMetaClassAndStructors(IOWatchdog, IOService);

class LEMXPlatform : public IODTPlatformExpert
{
	OSDeclareDefaultStructors(LEMXPlatform);
public:
	virtual IOService * probe(IOService * provider, SInt32 * score) APPLE_KEXT_OVERRIDE
	{
		return IOPlatformExpert::probe(provider, score) ? this : NULL;
	}
	virtual bool start(IOService * provider) APPLE_KEXT_OVERRIDE;
	virtual const char * deleteList(void) APPLE_KEXT_OVERRIDE { return ""; }
	virtual const char * excludeList(void) APPLE_KEXT_OVERRIDE { return ""; }
	virtual bool getMachineName(char * name, int maxLength) APPLE_KEXT_OVERRIDE { strlcpy(name, "Watch3,4", maxLength); return true; }
	virtual long getGMTTimeOfDay(void) APPLE_KEXT_OVERRIDE;
	virtual void setGMTTimeOfDay(long) APPLE_KEXT_OVERRIDE { }
};
OSDefineMetaClassAndStructors(LEMXPlatform, IODTPlatformExpert);

#define super IODTPlatformExpert

bool
LEMXPlatform::start(IOService * provider)
{
	if (!super::start(provider)) {
		return false;
	}
	IOLog("LEMXPlatform: %s\n", provider->getName());

	OSIterator * iter = getChildIterator(gIOServicePlane);
	OSObject * obj;
	while (iter != NULL && (obj = iter->getNextObject()) != NULL) {
		IOService * nub = OSDynamicCast(IOService, obj);
		if (nub == NULL || nub->getProperty("cpu-id") == NULL) {
			continue;
		}
		LEMXCPU * cpu = new LEMXCPU;
		if (cpu != NULL && cpu->init() && cpu->attach(nub) && !cpu->start(nub)) {
			cpu->detach(nub);
		}
		break;
	}
	OSSafeReleaseNULL(iter);
	ml_init_max_cpus(1);

	/* the calendar is this object's (below), so nobody need wait for a clock driver */
	publishResource("IORTC", this);
	registerService();
	MiniAppleKeyStoreStart();
	MiniAMFIStart();
	LEMXDisplayStart(this);
	LEMXBatteryStart(this);
	IOWatchdog * watchdog = new IOWatchdog;
	if (watchdog != NULL && watchdog->init() && watchdog->attach(this) && !watchdog->start(this)) {
		watchdog->detach(this);
	}
	OSSafeReleaseNULL(watchdog);
	return true;
}

long
LEMXPlatform::getGMTTimeOfDay(void)
{
	static uint32_t epoch;          /* when the kernel was started, seconds since 1970: boot-arg epoch=, else the clock chip's time */
	static bool known;
	clock_sec_t secs;
	clock_usec_t usecs;

	clock_get_system_microtime(&secs, &usecs);
	if (!known) {
		known = true;
		if (PE_parse_boot_argn("epoch", &epoch, sizeof(epoch)) && epoch != 0) {
			lemx_clock((uint32_t)(epoch + secs));
		} else if ((epoch = lemx_clock(0)) > secs) {
			epoch -= (uint32_t)secs;
		}
	}
	return (long)(epoch + secs);
}
