/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include <IOKit/IOLib.h>
#include <IOKit/pci/IOPCIDevice.h>
#include <libkern/c++/OSData.h>

#include "GICv3ITS.h"

/* Registers and commands: Arm GICv3 and GICv4 architecture specification (IHI 0069). */
#define GICD_TYPER_LPIS (1u << 17)
#define GICD_TYPER_IDBITS(t) (((t) >> 19 & 0x1f) + 1)

#define GICR_CTLR 0x0000
#define GICR_CTLR_ENABLE_LPIS (1u << 0)
#define GICR_TYPER 0x0008
#define GICR_TYPER_PLPIS (1u << 0)
#define GICR_PROPBASER 0x0070
#define GICR_PENDBASER 0x0078
#define GICR_PENDBASER_PTZ (1ull << 62)

#define GITS_CTLR 0x0000
#define GITS_CTLR_ENABLED (1u << 0)
#define GITS_CTLR_QUIESCENT (1u << 31)
#define GITS_TYPER 0x0008
#define GITS_TYPER_PHYSICAL (1ull << 0)
#define GITS_TYPER_ENTRY_SIZE(t) (((uint32_t)((t) >> 4) & 0xf) + 1)
#define GITS_TYPER_EVENT_BITS(t) (((uint32_t)((t) >> 8) & 0x1f) + 1)
#define GITS_TYPER_DEVICE_BITS(t) (((uint32_t)((t) >> 13) & 0x1f) + 1)
#define GITS_TYPER_PTA (1ull << 19)
#define GITS_CBASER 0x0080
#define GITS_CWRITER 0x0088
#define GITS_CREADR 0x0090
#define GITS_CREADR_STALLED (1ull << 0)
#define GITS_BASER(n) (0x0100 + (n) * 8)
#define GITS_BASER_TYPE(b) ((b) >> 56 & 7)
#define GITS_BASER_TYPE_DEVICES 1
#define GITS_BASER_TYPE_COLLECTIONS 4
#define GITS_BASER_ENTRY_SIZE(b) (((uint32_t)((b) >> 48) & 0x1f) + 1)
#define GITS_BASER_PAGE_64K (2ull << 8)
#define GITS_BASER_PAGE_MASK (3ull << 8)
#define GITS_TRANSLATER 0x10040

/* Normal memory, write-back with read and write allocation, inner shareable. */
#define INNER_SHAREABLE (1ull << 10)
#define SHAREABLE_MASK (3ull << 10)
#define REDISTRIBUTOR_CACHEABLE (7ull << 7)
#define ITS_CACHEABLE (7ull << 59)
#define VALID (1ull << 63)

#define COMMAND_SIZE 32u
#define COMMAND_QUEUE_SIZE 0x10000u
#define TABLE_PAGE 0x10000u
#define REQUESTER_IDS 0x10000u /* a PCI requester id has 16 bits */
#define LPI_ID_BITS 14u        /* 8192 to 16383, the fewest there can be */
#define EVENT_BITS 8u          /* kLPICount events */
#define LPI_ENABLED 0xa3u      /* priority 0xa0, as every other interrupt; bit 1 is one */

#define CMD_SYNC 0x05
#define CMD_MAPD 0x08
#define CMD_MAPC 0x09
#define CMD_MAPTI 0x0a
#define CMD_INV 0x0c
#define CMD_INVALL 0x0d
#define CMD_DISCARD 0x0f

#define super IOPCIMessagedInterruptController
OSDefineMetaClassAndStructors(GICv3ITS, IOPCIMessagedInterruptController);

static_assert(GICv3ITS::kLPICount == 1u << EVENT_BITS, "an event for each vector");

static inline uint32_t rd32(volatile uint8_t *base, uint32_t off)
{
    return *(volatile uint32_t *)(base + off);
}

static inline uint64_t rd64(volatile uint8_t *base, uint32_t off)
{
    return *(volatile uint64_t *)(base + off);
}

static inline void wr32(volatile uint8_t *base, uint32_t off, uint32_t value)
{
    *(volatile uint32_t *)(base + off) = value;
}

static inline void wr64(volatile uint8_t *base, uint32_t off, uint64_t value)
{
    *(volatile uint64_t *)(base + off) = value;
}

/* What the CPU wrote to a table is there before what it writes to a register. */
static inline void publish(void)
{
    __asm__ volatile("dsb ishst" ::: "memory");
}

/* Zeroed, contiguous, aligned to 64 KiB, below 2^48. */
static IOBufferMemoryDescriptor *table(uint64_t size)
{
    IOBufferMemoryDescriptor *memory = IOBufferMemoryDescriptor::inTaskWithPhysicalMask(
        kernel_task, kIODirectionInOut | kIOMemoryPhysicallyContiguous | kIOMemoryMapperNone,
        (size + TABLE_PAGE - 1) & ~(uint64_t)(TABLE_PAGE - 1), 0x0000ffffffff0000ull);

    if (memory)
        bzero(memory->getBytesNoCopy(), memory->getLength());
    return memory;
}

static uint64_t physical(IOBufferMemoryDescriptor *memory)
{
    return memory->getPhysicalSegment(0, NULL, kIOMemoryMapperNone);
}

GICv3ITS *GICv3ITS::withRegisters(volatile uint8_t *its, uint64_t itsPhysical,
                                  volatile uint8_t *gicr, uint64_t gicrPhysical,
                                  uint32_t distributorType)
{
    GICv3ITS *me = new GICv3ITS;

    if (!me)
        return NULL;
    me->_its = its;
    me->_itsPhysical = itsPhysical;
    me->_gicr = gicr;
    /* init() makes the controller known, so the hardware comes first. */
    if (!me->setUp(gicrPhysical, distributorType) || !me->init(kLPICount, kLPIBase)) {
        me->release();
        return NULL;
    }
    return me;
}

bool GICv3ITS::setUp(uint64_t gicrPhysical, uint32_t distributorType)
{
    uint64_t type = rd64(_its, GITS_TYPER);
    uint64_t base;

    if (!(distributorType & GICD_TYPER_LPIS) || GICD_TYPER_IDBITS(distributorType) < LPI_ID_BITS ||
        !(rd64(_gicr, GICR_TYPER) & GICR_TYPER_PLPIS) || !(type & GITS_TYPER_PHYSICAL) ||
        GITS_TYPER_EVENT_BITS(type) < EVENT_BITS) {
        IOLog("GICv3ITS: no LPIs (GICD_TYPER 0x%x, GITS_TYPER 0x%llx)\n", distributorType, type);
        return false;
    }
    /* Once on, LPIs cannot be turned off to move their tables. */
    if (rd32(_gicr, GICR_CTLR) & GICR_CTLR_ENABLE_LPIS) {
        IOLog("GICv3ITS: the firmware left LPIs on\n");
        return false;
    }
    _lock = IOLockAlloc();
    _commands = table(COMMAND_QUEUE_SIZE);
    _configuration = table((1u << LPI_ID_BITS) - kLPIBase);
    _pending = table((1u << LPI_ID_BITS) / 8);
    if (!_lock || !_commands || !_configuration || !_pending)
        return false;

    publish();
    wr64(_gicr, GICR_PROPBASER,
         physical(_configuration) | INNER_SHAREABLE | REDISTRIBUTOR_CACHEABLE | (LPI_ID_BITS - 1));
    wr64(_gicr, GICR_PENDBASER,
         physical(_pending) | INNER_SHAREABLE | REDISTRIBUTOR_CACHEABLE | GICR_PENDBASER_PTZ);
    if (!(rd64(_gicr, GICR_PROPBASER) & SHAREABLE_MASK) ||
        !(rd64(_gicr, GICR_PENDBASER) & SHAREABLE_MASK)) {
        IOLog("GICv3ITS: the redistributor does not see the caches\n");
        return false;
    }
    wr32(_gicr, GICR_CTLR, rd32(_gicr, GICR_CTLR) | GICR_CTLR_ENABLE_LPIS);

    wr32(_its, GITS_CTLR, rd32(_its, GITS_CTLR) & ~GITS_CTLR_ENABLED);
    for (int i = 0; !(rd32(_its, GITS_CTLR) & GITS_CTLR_QUIESCENT); i++) {
        if (i == 100000) {
            IOLog("GICv3ITS: the ITS does not come to rest\n");
            return false;
        }
        IODelay(1);
    }
    if (!setUpTables(type))
        return false;
    base = VALID | ITS_CACHEABLE | INNER_SHAREABLE | physical(_commands) |
           (COMMAND_QUEUE_SIZE / 4096 - 1);
    wr64(_its, GITS_CBASER, base);
    if (!(rd64(_its, GITS_CBASER) & SHAREABLE_MASK)) {
        IOLog("GICv3ITS: the ITS does not see the caches\n");
        return false;
    }
    wr64(_its, GITS_CWRITER, 0);
    wr32(_its, GITS_CTLR, rd32(_its, GITS_CTLR) | GITS_CTLR_ENABLED);

    /* Collection 0 is the CPU this driver starts on: every LPI goes there. */
    _target = type & GITS_TYPER_PTA ? gicrPhysical & 0x7ffffffff0000ull
                                    : (rd64(_gicr, GICR_TYPER) >> 8 & 0xffff) << 16;
    const uint64_t mapCollection[4] = {CMD_MAPC, 0, VALID | _target, 0};
    const uint64_t invalidate[4] = {CMD_INVALL, 0, 0, 0};
    if (!send(mapCollection) || !send(invalidate) || !synchronize())
        return false;
    IOLog("GICv3ITS: %u LPIs from %u, %u device ids\n", kLPICount, kLPIBase, _deviceLimit);
    return true;
}

/* The memory the ITS keeps its devices and collections in. */
bool GICv3ITS::setUpTables(uint64_t type)
{
    uint32_t bits = GITS_TYPER_DEVICE_BITS(type);

    _entrySize = GITS_TYPER_ENTRY_SIZE(type);
    _deviceLimit = bits >= 16 ? REQUESTER_IDS : 1u << bits;
    for (uint32_t i = 0; i < 8; i++) {
        uint64_t base = rd64(_its, GITS_BASER(i));
        uint64_t size, page;

        if (GITS_BASER_TYPE(base) == GITS_BASER_TYPE_DEVICES)
            size = (uint64_t)_deviceLimit * GITS_BASER_ENTRY_SIZE(base);
        else if (GITS_BASER_TYPE(base) == GITS_BASER_TYPE_COLLECTIONS)
            size = GITS_BASER_ENTRY_SIZE(base);
        else
            continue;
        /* The size of a page may be fixed: the register says which it kept. */
        wr64(_its, GITS_BASER(i), (base & ~(VALID | GITS_BASER_PAGE_MASK)) | GITS_BASER_PAGE_64K);
        base = rd64(_its, GITS_BASER(i)) & (GITS_BASER_PAGE_MASK | 7ull << 56 | 0x1full << 48);
        page = 4096ull << (2 * ((base & GITS_BASER_PAGE_MASK) >> 8));
        size = (size + page - 1) & ~(page - 1);
        if (size / page > 256) {
            /* The device table: fewer devices then, and mapDevice refuses the rest. */
            size = 256 * page;
            _deviceLimit = (uint32_t)(size / GITS_BASER_ENTRY_SIZE(base));
        }
        _tables[i] = table(size);
        if (!_tables[i])
            return false;
        publish();
        wr64(_its, GITS_BASER(i),
             base | VALID | ITS_CACHEABLE | INNER_SHAREABLE | physical(_tables[i]) |
                 (size / page - 1));
        base = rd64(_its, GITS_BASER(i));
        if (!(base & VALID) || !(base & SHAREABLE_MASK)) {
            IOLog("GICv3ITS: table %u is refused (0x%llx)\n", i, base);
            return false;
        }
    }
    return true;
}

void GICv3ITS::free(void)
{
    /*
     * The redistributor goes on reading its tables once LPIs are on, so what it
     * was given stays, whatever becomes of this object.
     */
    if (_lock)
        IOLockFree(_lock);
    _lock = NULL;
    super::free();
}

/* Queues a command. The caller holds _lock, or is alone. */
bool GICv3ITS::send(const uint64_t command[4])
{
    uint32_t next = (_commandWrite + COMMAND_SIZE) % COMMAND_QUEUE_SIZE;

    for (int i = 0; (rd64(_its, GITS_CREADR) & 0xfffe0) == next; i++) {
        if (i == 1000000)
            return false;
        IODelay(1);
    }
    memcpy((uint8_t *)_commands->getBytesNoCopy() + _commandWrite, command, COMMAND_SIZE);
    publish();
    _commandWrite = next;
    wr64(_its, GITS_CWRITER, next);
    return true;
}

/* Waits until every command so far has had its effect. */
bool GICv3ITS::synchronize(void)
{
    const uint64_t sync[4] = {CMD_SYNC, 0, _target, 0};
    uint64_t at;

    if (!send(sync))
        return false;
    for (int i = 0; i < 1000000; i++) {
        at = rd64(_its, GITS_CREADR);
        if (at & GITS_CREADR_STALLED)
            break;
        if ((at & 0xfffe0) == _commandWrite)
            return true;
        IODelay(1);
    }
    IOLog("GICv3ITS: the ITS stopped at command 0x%llx\n", rd64(_its, GITS_CREADR));
    return false;
}

bool GICv3ITS::mapDevice(Device *device, bool valid)
{
    const uint64_t map[4] = {CMD_MAPD | (uint64_t)device->id << 32, EVENT_BITS - 1,
                             valid ? VALID | physical(device->table) : 0, 0};

    return send(map) && synchronize();
}

/* The record of a device, with one more user. The caller holds _lock. */
GICv3ITS::Device *GICv3ITS::copyDevice(uint32_t id)
{
    Device *device;

    for (device = _devices; device; device = device->next) {
        if (device->id == id) {
            device->users++;
            return device;
        }
    }
    if (id >= _deviceLimit)
        return NULL;
    device = IOMallocType(Device);
    device->id = id;
    device->users = 1;
    device->table = table((uint64_t)_entrySize << EVENT_BITS);
    if (!device->table || !mapDevice(device, true)) {
        OSSafeReleaseNULL(device->table);
        IOFreeType(device, Device);
        return NULL;
    }
    device->next = _devices;
    _devices = device;
    return device;
}

void GICv3ITS::dropDevice(Device *device)
{
    if (--device->users != 0)
        return;
    for (Device **at = &_devices; *at; at = &(*at)->next) {
        if (*at == device) {
            *at = device->next;
            break;
        }
    }
    /* The ITS may read the table until the command is through. */
    if (mapDevice(device, false))
        OSSafeReleaseNULL(device->table);
    IOFreeType(device, Device);
}

/* What the ITS sees of a device: its requester id through the bridge's msi-map. */
bool GICv3ITS::deviceID(IOService *service, uint32_t *id)
{
    IOPCIDevice *device = OSDynamicCast(IOPCIDevice, service);
    uint32_t requester;
    OSObject *object;
    OSData *map;

    if (!device)
        return false;
    requester = (uint32_t)device->getBusNumber() << 8 | (uint32_t)device->getDeviceNumber() << 3 |
                device->getFunctionNumber();
    object = device->copyProperty("msi-map", gIOServicePlane,
                                  kIORegistryIterateRecursively | kIORegistryIterateParents);
    map = OSDynamicCast(OSData, object);
    *id = requester;
    if (map && map->getLength() >= 16) {
        const uint32_t *entry = (const uint32_t *)map->getBytesNoCopy();

        *id = entry[2] + ((requester & 0xffff) - entry[0]);
        if (requester < entry[0] || requester - entry[0] >= entry[3]) {
            object->release();
            return false;
        }
    }
    OSSafeReleaseNULL(object);
    return true;
}

bool GICv3ITS::allocateInterruptVectors(IOService *service, uint32_t numVectors,
                                        IORangeScalar *rangeStartOut)
{
    volatile uint8_t *configuration = (volatile uint8_t *)_configuration->getBytesNoCopy();
    uint32_t id, first, done;
    bool ok = true;

    if (!deviceID(service, &id) ||
        !super::allocateInterruptVectors(service, numVectors, rangeStartOut))
        return false;
    first = (uint32_t)*rangeStartOut;
    IOLockLock(_lock);
    for (done = 0; done < numVectors && ok; done++) {
        uint32_t event = first + done;
        Device *device = copyDevice(id);
        const uint64_t map[4] = {CMD_MAPTI | (uint64_t)id << 32,
                                 (uint64_t)(kLPIBase + event) << 32 | event, 0, 0};
        const uint64_t invalidate[4] = {CMD_INV | (uint64_t)id << 32, event, 0, 0};

        if (!device) {
            ok = false;
            break;
        }
        _owner[event] = device;
        configuration[event] = LPI_ENABLED;
        publish();
        ok = send(map) && send(invalidate);
    }
    ok = synchronize() && ok;
    IOLockUnlock(_lock);
    if (!ok) {
        IOLog("GICv3ITS: cannot map %u event(s) of device 0x%x\n", numVectors, id);
        for (uint32_t i = 0; i < numVectors; i++)
            deallocateInterrupt(first + i);
    }
    return ok;
}

void GICv3ITS::deallocateInterrupt(UInt32 vector)
{
    if (vector < kLPICount) {
        IOLockLock(_lock);
        if (Device *device = _owner[vector]) {
            const uint64_t discard[4] = {CMD_DISCARD | (uint64_t)device->id << 32, vector, 0, 0};

            ((volatile uint8_t *)_configuration->getBytesNoCopy())[vector] = 0;
            publish();
            if (!send(discard) || !synchronize())
                IOLog("GICv3ITS: LPI %u stays mapped\n", kLPIBase + vector);
            _owner[vector] = NULL;
            dropDevice(device);
        }
        IOLockUnlock(_lock);
    }
    super::deallocateInterrupt(vector);
}

void GICv3ITS::message(uint32_t intid, uint32_t message[3]) const
{
    uint64_t address = _itsPhysical + GITS_TRANSLATER;

    message[0] = (uint32_t)address;
    message[1] = (uint32_t)(address >> 32);
    message[2] = intid - kLPIBase;
}
