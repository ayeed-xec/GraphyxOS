/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include <IOKit/IODeviceTreeSupport.h>
#include <IOKit/IOLib.h>
#include <IOKit/rtc/IORTCController.h>
#include <libkern/c++/OSIterator.h>
#include <mach/kmod.h>

#include "VirtBoardPlatformExpert.h"

#define super IODTPlatformExpert
OSDefineMetaClassAndStructors(VirtBoardPlatformExpert, IODTPlatformExpert);

static unsigned int countChildren(const char *path)
{
    IORegistryEntry *entry = IORegistryEntry::fromPath(path, gIODTPlane);
    OSIterator *iter = entry ? entry->getChildIterator(gIODTPlane) : NULL;
    unsigned int count = 0;

    while (iter && iter->getNextObject() != NULL)
        count++;
    if (iter)
        iter->release();
    if (entry)
        entry->release();
    return count;
}

bool VirtBoardPlatformExpert::start(IOService *provider)
{
    static const char *const names[] = {"none", "hvc", "smc"};

    _psci = virtboard_psci_conduit();
    IOLog("VirtBoardPlatform: VIRTBOARD board, %u CPU node(s), %u /arm-io device(s), PSCI %s\n",
          countChildren("/cpus"), countChildren("/arm-io"), names[_psci]);
    if (!super::start(provider)) {
        IOLog("VirtBoardPlatform: platform expert start failed\n");
        return false;
    }
    // cpu_boot_thread waits for a registered IOPlatformExpert before it
    // creates the PassthruInterruptController GICv3 attaches to
    // (AppleARMSMP.cpp).
    registerService();
    return true;
}

bool VirtBoardPlatformExpert::configure(IOService *provider)
{
    IORegistryEntry *io;

    // processTopLevel: the CPU nubs (cpu_boot_thread waits for them), then
    // the top level minus excludeList.
    if (!super::configure(provider))
        return false;

    // The devices under /arm-io (GIC, UART, RTC, PSCI) are nubs of their own:
    // there is no bus driver for arm-io, as there is none on Apple's boards
    // in the open sources.
    io = IORegistryEntry::fromPath("/arm-io", gIODTPlane);
    if (!io) {
        IOLog("VirtBoardPlatform: the device tree has no /arm-io\n");
        return false;
    }
    createNubs(this, IODTFindMatchingEntries(io, kIODTExclusive, NULL));
    io->release();
    return true;
}

const char *VirtBoardPlatformExpert::deleteList(void)
{
    return "()";
}

const char *VirtBoardPlatformExpert::excludeList(void)
{
    return "('chosen','options','memory-map','cpus','arm-io','defaults','product')";
}

void VirtBoardPlatformExpert::getUTCTimeOfDay(clock_sec_t *secs, clock_nsec_t *nsecs)
{
    IOService *res = IOService::getResourceService();
    OSObject *obj = res ? res->copyProperty("IORTC") : NULL;
    IORTC *rtc = OSDynamicCast(IORTC, obj);

    *secs = 0;
    *nsecs = 0;
    if (rtc)
        *secs = (clock_sec_t)rtc->getGMTTimeOfDay();
    if (obj)
        obj->release();
}

void VirtBoardPlatformExpert::setUTCTimeOfDay(clock_sec_t secs, clock_nsec_t nsecs)
{
    IOService *res = IOService::getResourceService();
    OSObject *obj = res ? res->copyProperty("IORTC") : NULL;
    IORTC *rtc = OSDynamicCast(IORTC, obj);

    (void)nsecs;
    if (rtc)
        rtc->setGMTTimeOfDay((long)secs);
    if (obj)
        obj->release();
}

int VirtBoardPlatformExpert::haltRestart(unsigned int type)
{
    uint64_t fn;
    switch (type) {
    case kPERestartCPU:
    case kPEPanicRestartCPU:
    case kPEPanicRestartCPUNoCallouts:
        // A panic restart too: IOPlatformExpert answers -1 to it, and the
        // machine would spin instead of resetting.
        fn = PSCI_SYSTEM_RESET;
        break;
    case kPEHaltCPU:
    case kPEUPSDelayHaltCPU:
        fn = PSCI_SYSTEM_OFF;
        break;
    default:
        // Panic and paging notifications: nothing for the board to do.
        return super::haltRestart(type);
    }
    int64_t ret = virtboard_psci(_psci, fn, 0, 0, 0);
    // Only reached when PSCI refused; IOLog is not safe once panicking.
    if (type == kPERestartCPU || type == kPEHaltCPU)
        IOLog("VirtBoardPlatform: PSCI 0x%llx returned %lld\n", (unsigned long long)fn,
              (long long)ret);
    return -1;
}

extern "C" kern_return_t VirtBoardPlatform_start(struct kmod_info *, void *);
extern "C" kern_return_t VirtBoardPlatform_stop(struct kmod_info *, void *);

extern "C" kern_return_t VirtBoardPlatform_start(struct kmod_info *, void *)
{
    return KERN_SUCCESS;
}

extern "C" kern_return_t VirtBoardPlatform_stop(struct kmod_info *, void *)
{
    return KERN_SUCCESS;
}
