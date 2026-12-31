/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include <IOKit/IODeviceMemory.h>
#include <IOKit/IOLib.h>
#include <libkern/c++/OSData.h>
#include <mach/kmod.h>

#include "ECAMHostBridge.h"

/* The first cell of the Devicetree PCI bus binding, as the loader gives it. */
#define SPACE_IO 0x01000000u
#define SPACE_MEM64 0x03000000u
#define SPACE_MASK 0x03000000u
#define SPACE_PREFETCH 0x40000000u

/* A window in "ranges": the space, then PCI address, CPU address and size. */
enum { kWindowCells = 7 };

static uint64_t cells64(const uint32_t *cells)
{
    return (uint64_t)cells[1] << 32 | cells[0];
}

#define super IOPCIHostBridge
OSDefineMetaClassAndStructors(ECAMHostBridge, IOPCIHostBridge);

/* The bytes of a property that has to hold at least `length` of them. */
static const void *property(IOService *provider, const char *name, unsigned int length)
{
    OSData *data = OSDynamicCast(OSData, provider->getProperty(name));

    return data && data->getLength() >= length ? data->getBytesNoCopy() : NULL;
}

bool ECAMHostBridge::addWindow(uint32_t space, uint64_t pci, uint64_t cpu, uint64_t size)
{
    if ((space & SPACE_MASK) == SPACE_IO) {
#if !defined(__x86_64__)
        /* Without port instructions the ports are memory, from port 0 on. */
        if (pci == 0 && !_ioMemory)
            _ioMemory = IODeviceMemory::withRange(cpu, size);
#endif
        return addBridgeIORange(pci, size);
    }
    /* IOPCIFamily gives a device the address the processor uses for it. */
    if (pci != cpu)
        return false;
    if ((space & SPACE_MASK) == SPACE_MEM64 || (space & SPACE_PREFETCH))
        return addBridgePrefetchableMemoryRange(cpu, size);
    return addBridgeMemoryRange(cpu, size, true);
}

bool ECAMHostBridge::configure(IOService *provider)
{
    const uint64_t *ecam = (const uint64_t *)property(provider, "ecam", 16);
    const uint32_t *buses = (const uint32_t *)property(provider, "bus-range", 8);
    const uint32_t *window = (const uint32_t *)property(provider, "ranges", kWindowCells * 4);
    IOMemoryDescriptor *memory;
    unsigned int windows;

    if (!ecam || !buses || !window) {
        IOLog("ECAMHostBridge: %s lacks ecam, bus-range or ranges\n", provider->getName());
        return false;
    }
    _firstBus = buses[0];
    _lastBus = buses[1];
    if (_firstBus > _lastBus || _lastBus > 255 ||
        ecam[1] < (uint64_t)(_lastBus - _firstBus + 1) << 20) {
        IOLog("ECAMHostBridge: buses %u to %u do not fit in 0x%llx bytes\n", _firstBus, _lastBus,
              ecam[1]);
        return false;
    }
    memory = IOMemoryDescriptor::withAddressRange(
        ecam[0], ecam[1], kIODirectionInOut | kIOMemoryMapperNone, TASK_NULL);
    _configMap = memory ? memory->map(kIOMapInhibitCache) : NULL;
    OSSafeReleaseNULL(memory);
    if (!_configMap) {
        IOLog("ECAMHostBridge: cannot map the configuration space\n");
        return false;
    }
    _config = (volatile uint8_t *)_configMap->getVirtualAddress();

    windows =
        OSDynamicCast(OSData, provider->getProperty("ranges"))->getLength() / (kWindowCells * 4);
    for (unsigned int i = 0; i < windows; i++, window += kWindowCells) {
        uint64_t pci = cells64(window + 1), cpu = cells64(window + 3), size = cells64(window + 5);

        if (!addWindow(window[0], pci, cpu, size))
            IOLog("ECAMHostBridge: cannot use window 0x%x at 0x%llx, 0x%llx bytes\n", window[0],
                  cpu, size);
    }
    IOLog("ECAMHostBridge: buses %u to %u, configuration space at 0x%llx, %u window(s)\n",
          _firstBus, _lastBus, ecam[0], windows);
    return super::configure(provider);
}

void ECAMHostBridge::free(void)
{
    _config = NULL;
    OSSafeReleaseNULL(_configMap);
    OSSafeReleaseNULL(_ioMemory);
    super::free();
}

IODeviceMemory *ECAMHostBridge::ioDeviceMemory(void)
{
    return _ioMemory;
}

UInt8 ECAMHostBridge::firstBusNum(void)
{
    return (UInt8)_firstBus;
}

UInt8 ECAMHostBridge::lastBusNum(void)
{
    return (UInt8)_lastBus;
}

IOPCIAddressSpace ECAMHostBridge::getBridgeSpace(void)
{
    IOPCIAddressSpace space;

    space.bits = 0;
    space.s.busNum = _firstBus;
    return space;
}

/*
 * A write to configuration space is complete before the driver goes on: what it
 * does next may be to the memory of the device that the write turned on or off.
 */
static inline void complete(void)
{
#if defined(__arm64__)
    __builtin_arm_dsb(15);
#endif
}

/* NULL for a bus of another bridge, which no device answers for. */
volatile uint8_t *ECAMHostBridge::registerAddress(IOPCIAddressSpace space, UInt8 offset) const
{
    uint32_t bus = space.s.busNum;

    if (bus < _firstBus || bus > _lastBus)
        return NULL;
    return _config + ((bus - _firstBus) << 20 | (uint32_t)space.s.deviceNum << 15 |
                      (uint32_t)space.s.functionNum << 12 |
                      (uint32_t)space.es.registerNumExtended << 8 | offset);
}

UInt32 ECAMHostBridge::configRead32(IOPCIAddressSpace space, UInt8 offset)
{
    volatile uint8_t *at = registerAddress(space, offset & 0xfc);

    return at ? *(volatile UInt32 *)at : 0xffffffffu;
}

void ECAMHostBridge::configWrite32(IOPCIAddressSpace space, UInt8 offset, UInt32 data)
{
    volatile uint8_t *at = registerAddress(space, offset & 0xfc);

    if (at)
        *(volatile UInt32 *)at = data;
    complete();
}

UInt16 ECAMHostBridge::configRead16(IOPCIAddressSpace space, UInt8 offset)
{
    volatile uint8_t *at = registerAddress(space, offset & 0xfe);

    return at ? *(volatile UInt16 *)at : 0xffffu;
}

void ECAMHostBridge::configWrite16(IOPCIAddressSpace space, UInt8 offset, UInt16 data)
{
    volatile uint8_t *at = registerAddress(space, offset & 0xfe);

    if (at)
        *(volatile UInt16 *)at = data;
    complete();
}

UInt8 ECAMHostBridge::configRead8(IOPCIAddressSpace space, UInt8 offset)
{
    volatile uint8_t *at = registerAddress(space, offset);

    return at ? *at : 0xffu;
}

void ECAMHostBridge::configWrite8(IOPCIAddressSpace space, UInt8 offset, UInt8 data)
{
    volatile uint8_t *at = registerAddress(space, offset);

    if (at)
        *at = data;
    complete();
}

extern "C" kern_return_t ECAMHostBridge_start(struct kmod_info *, void *);
extern "C" kern_return_t ECAMHostBridge_stop(struct kmod_info *, void *);

extern "C" kern_return_t ECAMHostBridge_start(struct kmod_info *, void *)
{
    return KERN_SUCCESS;
}

extern "C" kern_return_t ECAMHostBridge_stop(struct kmod_info *, void *)
{
    return KERN_SUCCESS;
}
