/*
 * MiniAMFI: the IOKit side of Apple's AppleMobileFileIntegrity, which libamfi and launchd_cache_loader open.
 * This kernel checks no signatures (bsd/kern/kern_minimac.c), so what is asked -- is this hash in the trust cache? --
 * is answered "yes". Requests are said once each.
 */
#include <IOKit/IOLib.h>
#include <IOKit/IOKitKeys.h>
#include <IOKit/IOService.h>
#include <IOKit/IOUserClient.h>
#include <sys/proc.h>

void MiniAMFIStart(void);

class AppleMobileFileIntegrity : public IOService
{
	OSDeclareDefaultStructors(AppleMobileFileIntegrity);
};
OSDefineMetaClassAndStructors(AppleMobileFileIntegrity, IOService);

class AppleMobileFileIntegrityUserClient : public IOUserClient
{
	OSDeclareDefaultStructors(AppleMobileFileIntegrityUserClient);
public:
	virtual IOReturn clientClose(void) APPLE_KEXT_OVERRIDE
	{
		if (!isInactive()) {
			terminate();
		}
		return kIOReturnSuccess;
	}
	virtual IOReturn externalMethod(uint32_t selector, IOExternalMethodArguments * args, IOExternalMethodDispatch *, OSObject *, void *) APPLE_KEXT_OVERRIDE
	{
		static uint64_t seen;

		if (selector < 64 && !(seen & (1ULL << selector))) {
			char name[32] = "?";

			seen |= 1ULL << selector;
			proc_selfname(name, sizeof(name));
			IOLog("MiniAMFI: %s[%d] request %u (scalars %u in, %u out; structure %u in, %u out)\n", name, proc_selfpid(), selector,
			    args->scalarInputCount, args->scalarOutputCount, args->structureInputSize, args->structureOutputSize);
		}
		for (uint32_t i = 0; i < args->scalarOutputCount; i++) {
			args->scalarOutput[i] = 0;
		}
		return kIOReturnSuccess;
	}
};
OSDefineMetaClassAndStructors(AppleMobileFileIntegrityUserClient, IOUserClient);

void
MiniAMFIStart(void)
{
	IOService * resources = IOService::getResourceService();
	AppleMobileFileIntegrity * amfi = new AppleMobileFileIntegrity;

	if (resources == NULL || amfi == NULL || !amfi->init() || !amfi->attach(resources)) {
		return;
	}
	if (amfi->start(resources)) {
		amfi->setProperty(kIOUserClientClassKey, "AppleMobileFileIntegrityUserClient");
		amfi->setName("AppleMobileFileIntegrity");
		amfi->registerService();
	}
	amfi->release();
}
