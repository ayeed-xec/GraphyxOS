// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors
//
// Stops the driver of the USB controller and starts it again, as a program asks by
// setting the properties of this service to "stop" or "start". It is in the collection
// of Tests/boot/smoke-usb.sh alone.

#include <IOKit/IOLib.h>
#include <IOKit/IOService.h>

class USBStop final : public IOService {
    OSDeclareDefaultStructors(USBStop);

    IOService *_controller; // where the driver was that is stopped
    IOLock *_lock;

  public:
    virtual bool start(IOService *provider) override;
    virtual void free(void) override;
    virtual IOReturn setProperties(OSObject *properties) override;
};

OSDefineMetaClassAndStructors(USBStop, IOService);

bool USBStop::start(IOService *provider)
{
    _lock = IOLockAlloc();
    if (!_lock || !IOService::start(provider))
        return false;
    registerService();
    return true;
}

void USBStop::free(void)
{
    OSSafeReleaseNULL(_controller);
    if (_lock)
        IOLockFree(_lock);
    IOService::free();
}

// A controller is not registered, since nothing matches on it, so it is looked for in the registry.
static IOService *copyDriver(void)
{
    IORegistryIterator *all =
        IORegistryIterator::iterateOver(gIOServicePlane, kIORegistryIterateRecursively);
    IOService *driver = NULL;

    for (IORegistryEntry *entry; all && !driver && (entry = all->getNextObject());) {
        if (entry->metaCast("AppleUSBXHCI")) {
            driver = OSDynamicCast(IOService, entry);
            driver->retain();
        }
    }
    OSSafeReleaseNULL(all);
    return driver;
}

IOReturn USBStop::setProperties(OSObject *properties)
{
    const OSString *what = OSDynamicCast(OSString, properties);
    IOReturn result = kIOReturnBadArgument;

    IOLockLock(_lock);
    if (what && what->isEqualTo("stop") && !_controller) {
        IOService *driver = copyDriver();

        result = kIOReturnNotFound;
        if (driver && driver->getProvider()) {
            _controller = driver->getProvider();
            _controller->retain();
            driver->terminate(kIOServiceRequired | kIOServiceSynchronous);
            result = kIOReturnSuccess;
        }
        OSSafeReleaseNULL(driver);
    }
    else if (what && what->isEqualTo("start") && _controller) {
        // The PCI family resets a device that a driver has left when it is matched again. This one
        // has no such reset, which ends the first try and not the next.
        for (int i = 0; i < 20 && !_controller->getChildEntry(gIOServicePlane); i++) {
            _controller->registerService(kIOServiceSynchronous);
            if (!_controller->getChildEntry(gIOServicePlane))
                IOSleep(100);
        }
        OSSafeReleaseNULL(_controller);
        result = kIOReturnSuccess;
    }
    IOLockUnlock(_lock);
    return result;
}

// kext.sh names these in the kmod_info: nothing to do at load beyond the class.
extern "C" kern_return_t USBStop_start(struct kmod_info *, void *);
extern "C" kern_return_t USBStop_stop(struct kmod_info *, void *);

extern "C" kern_return_t USBStop_start(struct kmod_info *, void *)
{
    return KERN_SUCCESS;
}

extern "C" kern_return_t USBStop_stop(struct kmod_info *, void *)
{
    return KERN_SUCCESS;
}
