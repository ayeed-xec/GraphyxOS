/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include <IOKit/IODeviceTreeSupport.h>
#include <IOKit/IOLib.h>
#include <IOKit/IOLocks.h>
#include <IOKit/IOMemoryDescriptor.h>
#include <IOKit/IOPlatformExpert.h>
#include <IOKit/IOTimerEventSource.h>
#include <IOKit/IOWorkLoop.h>
#include <IOKit/rtc/IORTCController.h>
#include <libkern/c++/OSArray.h>
#include <libkern/c++/OSData.h>
#include <libkern/c++/OSIterator.h>
#include <mach/kmod.h>

#include "ACPICPU.h"
#include "ACPICPUInterruptController.h"
#include "ACPIPlatformExpert.h"
#include "EFINVRAM.h"
#include "x86_io.h"

#define super IODTPlatformExpert
OSDefineMetaClassAndStructors(ACPIPlatformExpert, IODTPlatformExpert);

IOService *ACPIPlatformExpert::probe(IOService *provider, SInt32 *score)
{
    IOService *result = super::probe(provider, score);

    if (!result)
        return NULL;
    if (findRSDP(provider) == 0) {
        IOLog("ACPIPlatform: no ACPI RSDP in /efi/configuration-table\n");
        return NULL;
    }
    return result;
}

/* The mappings acpi_parse asked for, held until it has returned: it keeps no
 * pointer into a table. Only start() uses it, before anything else runs. */
static OSArray *gTableMaps;

int ACPIPlatformExpert::mapTable(uint64_t phys, uint64_t len, struct acpi_map *out)
{
    const uint64_t page_size = 4096;
    uint64_t page, offset, map_len;
    IOMemoryDescriptor *desc;
    IOMemoryMap *map;

    if (len == 0 || len > 0x100000 || phys + len < phys)
        return -1;
    page = phys & ~(page_size - 1);
    offset = phys - page;
    if (offset + len > 0x200000 || offset + len < offset)
        return -1;
    map_len = (offset + len + page_size - 1) & ~(page_size - 1);
    desc = IOMemoryDescriptor::withAddressRange(page, map_len, kIODirectionIn | kIOMemoryMapperNone,
                                                NULL);
    if (!desc || !gTableMaps)
        return -1;
    map = desc->map();
    desc->release();
    if (!map)
        return -1;
    gTableMaps->setObject(map);
    map->release();
    out->base = (const uint8_t *)map->getVirtualAddress() + offset;
    out->phys = phys;
    out->len = len;
    return 0;
}

uint64_t ACPIPlatformExpert::findRSDP(IOService *provider)
{
    IORegistryEntry *table = provider->childFromPath("efi/configuration-table", gIODTPlane);
    OSIterator *iter;
    IORegistryEntry *child;
    uint64_t best = 0;
    int best_rank = 0;

    if (!table)
        return 0;
    iter = table->getChildIterator(gIODTPlane);
    if (!iter)
        return 0;
    while ((child = (IORegistryEntry *)iter->getNextObject()) != NULL) {
        OSData *alias = OSDynamicCast(OSData, child->getProperty("alias"));
        OSData *tbl = OSDynamicCast(OSData, child->getProperty("table"));
        const uint8_t *b;
        uint64_t addr;
        int rank = 0;

        if (!alias || !tbl || tbl->getLength() != 8)
            continue;
        const char *a = (const char *)alias->getBytesNoCopy();
        unsigned alen = alias->getLength();
        if (alen >= 7 && memcmp(a, "ACPI_20", 7) == 0)
            rank = 2;
        else if (alen >= 4 && memcmp(a, "ACPI", 4) == 0)
            rank = 1;
        if (rank == 0 || rank <= best_rank)
            continue;
        b = (const uint8_t *)tbl->getBytesNoCopy();
        addr = (uint64_t)b[0] | ((uint64_t)b[1] << 8) | ((uint64_t)b[2] << 16) |
               ((uint64_t)b[3] << 24) | ((uint64_t)b[4] << 32) | ((uint64_t)b[5] << 40) |
               ((uint64_t)b[6] << 48) | ((uint64_t)b[7] << 56);
        if (addr == 0)
            continue;
        best = addr;
        best_rank = rank;
    }
    iter->release();
    return best;
}

uint32_t ACPIPlatformExpert::bspAPICID(void)
{
    return bsp_apic_id();
}

bool ACPIPlatformExpert::start(IOService *provider)
{
    uint64_t rsdp;
    int err;

    rsdp = findRSDP(provider);
    if (rsdp == 0) {
        IOLog("ACPIPlatform: no ACPI RSDP in /efi/configuration-table\n");
        return false;
    }
    _bootAPICID = bspAPICID();
    gTableMaps = OSArray::withCapacity(8);
    err = acpi_parse(&ACPIPlatformExpert::mapTable, rsdp, _bootAPICID, &_acpi);
    OSSafeReleaseNULL(gTableMaps);
    if (err != ACPI_OK) {
        /* xnu counts one processor for such a table too (ADR-364). */
        IOLog("ACPIPlatform: ACPI tables unreadable (%d); using the boot processor only\n", err);
        _acpi.cpus[0].apic_id = _bootAPICID;
        _acpi.ncpus = 1;
    }
    else {
        IOLog("ACPIPlatform: RSDP 0x%llx rev %u, MADT cpus=%u ioapics=%u, FADT boot_arch=0x%x "
              "century=%u\n",
              (unsigned long long)rsdp, (unsigned)_acpi.rsdp_rev, _acpi.ncpus, _acpi.nioapics,
              _acpi.irst, (unsigned)_acpi.century);
        if (_acpi.cpus_disabled || _acpi.cpus_duplicate || _acpi.cpus_dropped)
            IOLog("ACPIPlatform: MADT entries skipped: %u disabled, %u duplicate, %u over %u\n",
                  _acpi.cpus_disabled, _acpi.cpus_duplicate, _acpi.cpus_dropped,
                  (unsigned)ACPI_MAX_CPUS);
    }

    if (err == ACPI_OK && !_acpi.boot_cpu_listed)
        IOLog("ACPIPlatform: the MADT does not list the boot processor, APIC id %u\n", _bootAPICID);
    IOLog("ACPIPlatform: %u processors\n", _acpi.ncpus);

    if (_acpi.madt_flags & 1) {
        port_write8(0x21, 0xff);
        port_write8(0xa1, 0xff);
    }

    _cpuLock = IOLockAlloc();
    _cpus = OSArray::withCapacity(_acpi.ncpus);
    _cpuIC = new ACPICPUInterruptController;
    if (!_cpuLock || !_cpus || !_cpuIC || !_cpuIC->init()) {
        IOLog("ACPIPlatform: out of memory\n");
        return false;
    }

    /*
     * xnu wants all processors registered before it starts any (ml_processor_register), and the
     * controller below tells it that their number is final. The commpage takes it at that moment,
     * and libdispatch has a heap for each processor that the commpage counts.
     */
    for (uint32_t i = 0; i < _acpi.ncpus; i++) {
        processor_t processor;
        kern_return_t kr =
            ml_processor_register(NULL, _acpi.cpus[i].apic_id, &processor, i == 0, FALSE);

        if (kr != KERN_SUCCESS) {
            IOLog("ACPIPlatform: CPU apic %u register failed (%d)\n", _acpi.cpus[i].apic_id, kr);
            return false;
        }
    }
    if (_cpuIC->initCPUInterruptController((int)_acpi.ncpus) != kIOReturnSuccess) {
        IOLog("ACPIPlatform: CPU interrupt controller init failed\n");
        return false;
    }

    if (!super::start(provider)) {
        IOLog("ACPIPlatform: platform expert start failed\n");
        return false;
    }

    if (!_phase2) {
        _workLoop = IOWorkLoop::workLoop();
        if (_workLoop) {
            _timer = IOTimerEventSource::timerEventSource(this, &ACPIPlatformExpert::timerFired);
            if (_timer && _workLoop->addEventSource(_timer) == kIOReturnSuccess)
                _timer->setTimeoutMS(10000);
            else if (_timer) {
                _timer->release();
                _timer = NULL;
            }
        }
    }
    return true;
}

void ACPIPlatformExpert::publishCPUNub(const struct acpi_cpu *cpu, bool boot)
{
    IOPlatformDevice *nub;
    OSData *data;
    static const char compatible[] = "ACPI0007";
    static const char device_type[] = "cpu";
    uint8_t reg[4] = {(uint8_t)(cpu->apic_id >> 24), (uint8_t)(cpu->apic_id >> 16),
                      (uint8_t)(cpu->apic_id >> 8), (uint8_t)cpu->apic_id};
    uint8_t uid[4] = {(uint8_t)(cpu->uid >> 24), (uint8_t)(cpu->uid >> 16),
                      (uint8_t)(cpu->uid >> 8), (uint8_t)cpu->uid};

    nub = new IOPlatformDevice;
    if (!nub || !nub->init()) {
        IOLog("ACPIPlatform: cannot create CPU nub\n");
        if (nub)
            nub->release();
        return;
    }
    nub->setName("cpu");
    data = OSData::withBytes(compatible, sizeof(compatible));
    if (data) {
        nub->setProperty("compatible", data);
        data->release();
    }
    data = OSData::withBytes(device_type, sizeof(device_type));
    if (data) {
        nub->setProperty("device_type", data);
        data->release();
    }
    data = OSData::withBytes(reg, sizeof(reg));
    if (data) {
        nub->setProperty("reg", data);
        data->release();
    }
    data = OSData::withBytes(uid, sizeof(uid));
    if (data) {
        nub->setProperty("acpi-uid", data);
        data->release();
    }
    if (boot) {
        data = OSData::withCapacity(0);
        if (data) {
            nub->setProperty("boot-cpu", data);
            data->release();
        }
    }
    nub->attach(this);
    nub->registerService();
}

void ACPIPlatformExpert::publishRTCNub(void)
{
    IOPlatformDevice *nub;
    OSData *data;
    static const char compatible[] = "PNP0B00";
    uint8_t io_base[2] = {0x70, 0x00};
    uint8_t century = _acpi.century;

    if (_acpi.irst & 0x20) {
        IOLog("ACPIPlatform: FADT IRST 0x%02x says no RTC\n", _acpi.irst);
        return;
    }
    nub = new IOPlatformDevice;
    if (!nub || !nub->init()) {
        IOLog("ACPIPlatform: cannot create RTC nub\n");
        if (nub)
            nub->release();
        return;
    }
    nub->setName("rtc");
    data = OSData::withBytes(compatible, sizeof(compatible));
    if (data) {
        nub->setProperty("compatible", data);
        data->release();
    }
    data = OSData::withBytes(io_base, sizeof(io_base));
    if (data) {
        nub->setProperty("io-base", data);
        data->release();
    }
    data = OSData::withBytes(&century, sizeof(century));
    if (data) {
        nub->setProperty("century-index", data);
        data->release();
    }
    nub->attach(this);
    nub->registerService();
}

bool ACPIPlatformExpert::configure(IOService *provider)
{
    IORegistryEntry *options;

    if (_cpuIC) {
        IOPCIMessagedInterruptController *messaged = new IOPCIMessagedInterruptController;

        _cpuIC->registerCPUInterruptController();
        if (messaged && messaged->init(ACPICPUInterruptController::kMessagedCount,
                                       ACPICPUInterruptController::kMessagedBase))
            _cpuIC->setMessagedController(messaged);
        else
            IOLog("ACPIPlatform: no message interrupts\n");
    }
    /*
     * NVRAM on this platform is the firmware's variable store, or memory when
     * the firmware's services are not the kernel's to call. The object for
     * /options has to be there before IODTPlatformExpert looks for one: it
     * uses what it finds and only otherwise makes xnu's own, which on x86
     * stands aside and stores nothing (IODTNVRAM::start, "x86Device").
     */
    options = IORegistryEntry::fromPath("/options", gIODTPlane);
    if (options) {
        _nvram = EFINVRAM::create(options, provider);
        options->release();
    }
    /*
     * The processors come before every device. xnu hands all device interrupts
     * to one handler (PE_incoming_interrupt), and on x86 that handler is put in
     * place when the boot processor is initialised (ACPICPU::initCPU). A device
     * published before that can be started, and raise an interrupt, while there
     * is no handler. So only the processor nubs are published here, and the
     * device tree's nubs (IODTPlatformExpert::configure's other half) when the
     * boot processor takes interrupts: publishDevices(), from startPhase2().
     */
    if (!IOPlatformExpert::configure(provider)) {
        OSSafeReleaseNULL(_nvram);
        return false;
    }
    _root = provider;
    _root->retain();
    for (uint32_t i = 0; i < _acpi.ncpus; i++)
        publishCPUNub(&_acpi.cpus[i], i == 0);
    return true;
}

/*
 * Everything but the processors, in the order it always had: the device tree's
 * nubs (the PCI host bridge among them), NVRAM, the clock.
 */
void ACPIPlatformExpert::publishDevices(void)
{
    processTopLevel(_root);
    if (_nvram) {
        /* Publishes the IONVRAM resource IOKitInitializeTime waits for, and
         * the platform UUID, which on x86 may come from a variable. */
        registerNVRAMController(NULL);
        OSSafeReleaseNULL(_nvram);
    }
    else {
        IOLog("ACPIPlatform: no NVRAM; the kernel will wait for one and go on without\n");
    }
    publishRTCNub();
}

/*
 * What IOPCIFamily asks a platform for: who takes the interrupts devices send as
 * messages, and what to write where to raise a vector. On x86 that is a write to
 * the local APIC of a processor (Intel SDM volume 3, 11.11): fixed delivery, edge,
 * to the processor the kernel started on.
 */
IOReturn ACPIPlatformExpert::callPlatformFunction(const OSSymbol *functionName,
                                                  bool waitForFunction, void *param1, void *param2,
                                                  void *param3, void *param4)
{
    if (functionName->isEqualTo("GetMessagedInterruptController")) {
        IOPCIMessagedInterruptController *messaged = _cpuIC ? _cpuIC->messagedController() : NULL;

        if (!messaged || !param2)
            return kIOReturnUnsupported;
        *(IOPCIMessagedInterruptController **)param2 = messaged;
        return kIOReturnSuccess;
    }
    if (functionName->isEqualTo("GetMessagedInterruptAddress")) {
        uint32_t *message = (uint32_t *)param4;

        message[0] = 0xfee00000u | (_bootAPICID & 0xff) << 12;
        message[1] = 0;
        message[2] = (uint32_t)(uintptr_t)param3;
        return kIOReturnSuccess;
    }
    return super::callPlatformFunction(functionName, waitForFunction, param1, param2, param3,
                                       param4);
}

void ACPIPlatformExpert::cpuRegistered(ACPICPU *cpu)
{
    bool ready = false;

    if (!_cpuLock || !_cpus)
        return;
    IOLockLock(_cpuLock);
    _cpus->setObject(cpu);
    _registered++;
    if (_registered >= _acpi.ncpus && !_phase2)
        ready = true;
    IOLockUnlock(_cpuLock);
    if (ready)
        startPhase2();
}

/*
 * Start every processor: the one xnu runs on first, which it requires, and the
 * others by APIC id, the order in which xnu numbers them.
 */
void ACPIPlatformExpert::startPhase2(void)
{
    ACPICPU *list[ACPI_MAX_CPUS];
    uint32_t n = 0, count;

    _phase2 = true;
    if (_timer)
        _timer->cancelTimeout();
    count = _cpus ? _cpus->getCount() : 0;
    if (count > ACPI_MAX_CPUS)
        count = ACPI_MAX_CPUS;
    for (uint32_t i = 0; i < count; i++) {
        ACPICPU *cpu = OSDynamicCast(ACPICPU, _cpus->getObject(i));
        if (!cpu)
            continue;
        uint32_t j = n;
        while (j > 0 && !list[j - 1]->isBootCPU() &&
               (cpu->isBootCPU() || list[j - 1]->apicID() > cpu->apicID())) {
            list[j] = list[j - 1];
            j--;
        }
        list[j] = cpu;
        n++;
    }
    for (uint32_t i = 0; i < n; i++) {
        kern_return_t kr = list[i]->startPhase2();
        if (kr != KERN_SUCCESS)
            IOLog("ACPIPlatform: CPU apic %u failed to start (%d): continuing without it\n",
                  list[i]->apicID(), kr);
        if (i == 0) {
            /* xnu initialises the processor it runs on inside the call above
             * (cpu_start), so the handler is there now. Devices send their
             * messages to this processor only, and the handler is one for all
             * processors: the others need not be up for the devices to come. */
            if (!list[0]->isBootCPU() || !list[0]->takesInterrupts())
                panic("ACPIPlatform: the boot processor (apic %u) did not take interrupts (%d)",
                      list[0]->apicID(), kr);
            publishDevices();
        }
    }
}

void ACPIPlatformExpert::timerFired(OSObject *owner, IOTimerEventSource *sender)
{
    ACPIPlatformExpert *pe = OSDynamicCast(ACPIPlatformExpert, owner);

    if (pe && !pe->_phase2) {
        /* No device is published before the boot processor is up, so there is
         * nothing to go on to: after two minutes the machine stops and says why. */
        if (++pe->_waited >= 12)
            panic("ACPIPlatform: the processor drivers did not start (%u of %u registered)",
                  pe->_registered, pe->_acpi.ncpus);
        IOLog("ACPIPlatform: waiting for CPU drivers (%u of %u registered)\n", pe->_registered,
              pe->_acpi.ncpus);
    }
    sender->setTimeoutMS(10000);
}

const char *ACPIPlatformExpert::deleteList(void)
{
    return "('cpus')";
}

const char *ACPIPlatformExpert::excludeList(void)
{
    return "('chosen','options','efi','memory-map')";
}

void ACPIPlatformExpert::getUTCTimeOfDay(clock_sec_t *secs, clock_nsec_t *nsecs)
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

void ACPIPlatformExpert::setUTCTimeOfDay(clock_sec_t secs, clock_nsec_t nsecs)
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

int ACPIPlatformExpert::haltRestart(unsigned int type)
{
    if (type == kPERestartCPU) {
        if ((_acpi.fadt_flags & (1u << 10)) && _acpi.reset_reg_present &&
            _acpi.reset_reg.space_id == 1) {
            port_write8((uint16_t)_acpi.reset_reg.address, _acpi.reset_value);
            return 0;
        }
        IOLog("ACPIPlatform: FADT has no usable reset register\n");
        return -1;
    }
    if (type == kPEHaltCPU) {
        IOLog("ACPIPlatform: halt needs the AML _S5 object\n");
        return -1;
    }
    return super::haltRestart(type);
}

/*
 * hw.machine, which uname(3) reports as the machine: "x86_64" on an Intel Mac. The device tree
 * the loader builds has no "model" for IODTPlatformExpert to read, and without a name the sysctl
 * fails and uname() with it.
 */
bool ACPIPlatformExpert::getMachineName(char *name, int maxLength)
{
    if (!name || maxLength <= 0)
        return false;
    strlcpy(name, "x86_64", (size_t)maxLength);
    return true;
}

void ACPIPlatformExpert::free(void)
{
    if (_timer) {
        _timer->cancelTimeout();
        if (_workLoop)
            _workLoop->removeEventSource(_timer);
        _timer->release();
        _timer = NULL;
    }
    OSSafeReleaseNULL(_root);
    OSSafeReleaseNULL(_nvram);
    if (_cpuIC) {
        _cpuIC->release();
        _cpuIC = NULL;
    }
    if (_cpus) {
        _cpus->release();
        _cpus = NULL;
    }
    if (_cpuLock) {
        IOLockFree(_cpuLock);
        _cpuLock = NULL;
    }
    super::free();
}

extern "C" kern_return_t ACPIPlatform_start(struct kmod_info *, void *);
extern "C" kern_return_t ACPIPlatform_stop(struct kmod_info *, void *);

extern "C" kern_return_t ACPIPlatform_start(struct kmod_info *, void *)
{
    return KERN_SUCCESS;
}

extern "C" kern_return_t ACPIPlatform_stop(struct kmod_info *, void *)
{
    return KERN_SUCCESS;
}
