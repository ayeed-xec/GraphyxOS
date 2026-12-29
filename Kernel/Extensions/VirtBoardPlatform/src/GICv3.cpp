/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include <IOKit/IODeviceTreeSupport.h>
#include <IOKit/IOLib.h>
#include <IOKit/IOPlatformExpert.h>
#include <libkern/c++/OSData.h>

#include "GICv3.h"
#include "GICv3ITS.h"
#include "virtboard.h"

/* Register offsets: Arm GICv3 and GICv4 architecture specification (IHI 0069). */
#define GICD_CTLR 0x0000
#define GICD_TYPER 0x0004
#define GICD_IGROUPR 0x0080
#define GICD_ISENABLER 0x0100
#define GICD_ICENABLER 0x0180
#define GICD_IPRIORITYR 0x0400
#define GICD_ICFGR 0x0c00
#define GICD_IROUTER 0x6000
#define GICD_CTLR_ENABLE_GRP1 (1u << 1)
#define GICD_CTLR_RWP (1u << 31)

#define GICR_FRAME_SIZE 0x20000 /* RD_base and SGI_base, 64 KiB each */
#define GICR_TYPER 0x0008
#define GICR_TYPER_LAST (1u << 4)
#define GICR_SGI_BASE 0x10000
#define GICR_IGROUPR0 (GICR_SGI_BASE + 0x0080)
#define GICR_ISENABLER0 (GICR_SGI_BASE + 0x0100)
#define GICR_ICENABLER0 (GICR_SGI_BASE + 0x0180)
#define GICR_IPRIORITYR (GICR_SGI_BASE + 0x0400)

#define GIC_SPI_BASE 32
#define GIC_SPURIOUS 1020
#define GIC_MAX_INTID 1020
#define GIC_PRIORITY 0xa0
#define SGI_IPI 0
#define SGI_IPI_DEFERRED 1

#define MPIDR_AFFINITY 0xff00ffffffull

#define super IOInterruptController
OSDefineMetaClassAndStructors(GICv3, IOInterruptController);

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

static inline void wr8(volatile uint8_t *base, uint32_t off, uint8_t value)
{
    *(base + off) = value;
}

static inline uint64_t current_mpidr(void)
{
    return __builtin_arm_rsr64("MPIDR_EL1") & MPIDR_AFFINITY;
}

/* GICR_TYPER[63:32] holds Aff3.Aff2.Aff1.Aff0; MPIDR has Aff3 at [39:32]. */
static inline uint64_t typer_affinity(uint64_t typer)
{
    uint64_t aff = typer >> 32;
    return (aff & 0xffffffull) | ((aff >> 24) << 32);
}

void GICv3::waitDistributor(void)
{
    for (int i = 0; i < 1000000 && (rd32(_gicd, GICD_CTLR) & GICD_CTLR_RWP); i++) {
    }
}

volatile uint8_t *GICv3::redistributorFor(uint64_t mpidr)
{
    for (uint64_t off = 0; off + GICR_FRAME_SIZE <= _gicrSize; off += GICR_FRAME_SIZE) {
        uint64_t typer = rd64(_gicr + off, GICR_TYPER);

        if (typer_affinity(typer) == (mpidr & MPIDR_AFFINITY))
            return _gicr + off;
        if (typer & GICR_TYPER_LAST)
            break;
    }
    return NULL;
}

/* A private interrupt's redistributor: the CPU of a "cpu" nub, else this one. */
volatile uint8_t *GICv3::redistributorOf(IOInterruptVector *vector)
{
    uint64_t mpidr = current_mpidr();
    OSData *type =
        vector->nub ? OSDynamicCast(OSData, vector->nub->getProperty("device_type")) : NULL;
    OSData *reg = vector->nub ? OSDynamicCast(OSData, vector->nub->getProperty("reg")) : NULL;

    if (type && type->isEqualTo("cpu", 4) && reg && reg->getLength() == sizeof(uint32_t))
        mpidr = *(const uint32_t *)reg->getBytesNoCopy();
    return redistributorFor(mpidr);
}

void GICv3::enableCPUInterface(void)
{
    // pe_fiq.c set ICC_SRE_EL1.SRE, ICC_PMR_EL1 and group 0 on this CPU;
    // group 1 (IRQ) is this driver's.
    __builtin_arm_wsr64("ICC_BPR1_EL1", 0);
    __builtin_arm_wsr64("ICC_IGRPEN1_EL1", 1);
    __builtin_arm_isb(15);
}

bool GICv3::start(IOService *provider)
{
    IOPlatformExpert *platform = getPlatform();
    uint32_t typer;

    if (!super::start(provider))
        return false;
    _gicdMap = provider->mapDeviceMemoryWithIndex(0, kIOMapInhibitCache);
    _gicrMap = provider->mapDeviceMemoryWithIndex(1, kIOMapInhibitCache);
    if (!_gicdMap || !_gicrMap) {
        IOLog("GICv3: cannot map the distributor and redistributors\n");
        return false;
    }
    _gicd = (volatile uint8_t *)_gicdMap->getVirtualAddress();
    _gicr = (volatile uint8_t *)_gicrMap->getVirtualAddress();
    _gicrSize = _gicrMap->getLength();
    typer = rd32(_gicd, GICD_TYPER);
    _numVectors = 32 * ((typer & 0x1f) + 1);
    if (_numVectors > GIC_MAX_INTID)
        _numVectors = GIC_MAX_INTID;
    _bootAffinity = current_mpidr();
    if (!redistributorFor(_bootAffinity)) {
        IOLog("GICv3: no redistributor for MPIDR 0x%llx\n", (unsigned long long)_bootAffinity);
        return false;
    }

    for (unsigned int cpu = 0; cpu < GIC_MAX_CPUS; cpu++)
        _cpuKnown[cpu] = virtboard_cpu_phys_id(cpu, &_cpuPhys[cpu]);
    if (!_cpuKnown[0]) {
        _cpuKnown[0] = true;
        _cpuPhys[0] = _bootAffinity;
    }

    vectors = IONewZero(IOInterruptVector, _numVectors);
    if (!vectors)
        return false;
    for (uint32_t i = 0; i < _numVectors; i++) {
        vectors[i].interruptLock = IOLockAlloc();
        if (!vectors[i].interruptLock)
            return false;
    }

    // Every SPI starts disabled, group 1, routed to the boot CPU.
    for (uint32_t i = GIC_SPI_BASE; i < _numVectors; i += 32)
        wr32(_gicd, GICD_ICENABLER + i / 8, 0xffffffffu);
    waitDistributor();
    for (uint32_t i = GIC_SPI_BASE; i < _numVectors; i += 32)
        wr32(_gicd, GICD_IGROUPR + i / 8, 0xffffffffu);
    for (uint32_t i = GIC_SPI_BASE; i < _numVectors; i++) {
        wr8(_gicd, GICD_IPRIORITYR + i, GIC_PRIORITY);
        wr64(_gicd, GICD_IROUTER + i * 8, _bootAffinity);
    }
    wr32(_gicd, GICD_CTLR, rd32(_gicd, GICD_CTLR) | GICD_CTLR_ENABLE_GRP1);
    waitDistributor();
    enableCPUInterface();

    _name = IODTInterruptControllerName(provider);
    if (!_name ||
        platform->registerInterruptController((OSSymbol *)_name, this) != kIOReturnSuccess) {
        IOLog("GICv3: cannot register as %s\n", _name ? _name->getCStringNoCopy() : "?");
        return false;
    }
    IOLog("GICv3: GICD typer 0x%x, %u INTIDs, %llu KiB of redistributors, boot MPIDR 0x%llx\n",
          typer, _numVectors, (unsigned long long)(_gicrSize / 1024),
          (unsigned long long)_bootAffinity);

    // Message interrupts, when the loader found an ITS. Without one the devices on
    // PCI have none, and everything else goes on.
    _itsMap = provider->mapDeviceMemoryWithIndex(2, kIOMapInhibitCache);
    if (_itsMap) {
        volatile uint8_t *rd = redistributorFor(_bootAffinity);

        _its = GICv3ITS::withRegisters(
            (volatile uint8_t *)_itsMap->getVirtualAddress(), _itsMap->getPhysicalAddress(), rd,
            _gicrMap->getPhysicalAddress() + (uint64_t)(rd - _gicr), typer);
    }

    // Become the child of PassthruInterruptController: cpu_boot_thread waits
    // for this registration before ml_set_max_cpus (AppleARMSMP.cpp).
    platform->setCPUInterruptProperties(provider);
    if (provider->registerInterrupt(0, this, getInterruptHandlerAddress(), NULL) !=
            kIOReturnSuccess ||
        provider->enableInterrupt(0) != kIOReturnSuccess) {
        IOLog("GICv3: cannot attach to the platform interrupt controller\n");
        return false;
    }
    IOLog("GICv3: child of the platform interrupt controller\n");
    registerService();
    return true;
}

void GICv3::free(void)
{
    if (vectors) {
        for (uint32_t i = 0; i < _numVectors; i++) {
            if (vectors[i].interruptLock)
                IOLockFree(vectors[i].interruptLock);
        }
        IODelete(vectors, IOInterruptVector, _numVectors);
        vectors = NULL;
    }
    OSSafeReleaseNULL(_gicdMap);
    OSSafeReleaseNULL(_gicrMap);
    OSSafeReleaseNULL(_its);
    OSSafeReleaseNULL(_itsMap);
    OSSafeReleaseNULL(_name);
    super::free();
}

IOReturn GICv3::registerInterrupt(IOService *nub, int source, void *target,
                                  IOInterruptHandler handler, void *refCon)
{
    OSArray *specs =
        nub ? OSDynamicCast(OSArray, nub->getProperty(gIOInterruptSpecifiersKey)) : NULL;
    OSData *spec = specs ? OSDynamicCast(OSData, specs->getObject((unsigned int)source)) : NULL;

    if (!spec || spec->getLength() < sizeof(IOInterruptVectorNumber))
        return kIOReturnBadArgument;
    IOInterruptVectorNumber vector = *(const IOInterruptVectorNumber *)spec->getBytesNoCopy();
    if (vector < 0 || (uint32_t)vector >= _numVectors)
        return kIOReturnBadArgument;
    return super::registerInterrupt(nub, source, target, handler, refCon);
}

IOInterruptAction GICv3::getInterruptHandlerAddress(void)
{
    return OSMemberFunctionCast(IOInterruptAction, this, &GICv3::handleInterrupt);
}

IOReturn GICv3::handleInterrupt(void *refCon, IOService *nub, int source)
{
    (void)refCon;
    (void)nub;
    (void)source;

    for (;;) {
        uint64_t iar = __builtin_arm_rsr64("ICC_IAR1_EL1");
        uint32_t intid = (uint32_t)(iar & 0xffffff);

        if (intid >= GICv3ITS::kLPIBase) {
            if (_its)
                _its->handleInterrupt(NULL, NULL, (int)intid);
        }
        else if (intid >= GIC_SPURIOUS)
            break;
        else if (intid < _numVectors) {
            IOInterruptVector *vector = &vectors[intid];

            vector->interruptActive = 1;
            __atomic_thread_fence(__ATOMIC_SEQ_CST);
            if (!vector->interruptDisabledSoft && vector->interruptRegistered) {
                vector->handler(vector->target, vector->refCon, vector->nub, vector->source);
            }
            else if (!vector->interruptDisabledHard) {
                // Disabled while it was pending: keep it off until enabled.
                vector->interruptDisabledHard = 1;
                disableVectorHard(intid, vector);
            }
            vector->interruptActive = 0;
        }
        else if (_spurious++ == 0) {
            IOLog("GICv3: INTID %u is past the vector table\n", intid);
        }
        __builtin_arm_wsr64("ICC_EOIR1_EL1", iar);
        __builtin_arm_isb(15);
    }
    return kIOReturnSuccess;
}

bool GICv3::vectorCanBeShared(IOInterruptVectorNumber vectorNumber, IOInterruptVector *vector)
{
    (void)vector;
    return vectorNumber >= GIC_SPI_BASE;
}

int GICv3::getVectorType(IOInterruptVectorNumber vectorNumber, IOInterruptVector *vector)
{
    uint32_t n = (uint32_t)vectorNumber;

    (void)vector;
    if (n < 16)
        return kIOInterruptTypeEdge;
    if (n < GIC_SPI_BASE)
        return kIOInterruptTypeLevel;
    return (rd32(_gicd, GICD_ICFGR + (n / 16) * 4) >> ((n % 16) * 2 + 1)) & 1
               ? kIOInterruptTypeEdge
               : kIOInterruptTypeLevel;
}

void GICv3::disableVectorHard(IOInterruptVectorNumber vectorNumber, IOInterruptVector *vector)
{
    uint32_t n = (uint32_t)vectorNumber;

    if (n < GIC_SPI_BASE) {
        volatile uint8_t *rd = redistributorOf(vector);
        if (rd)
            wr32(rd, GICR_ICENABLER0, 1u << n);
    }
    else {
        wr32(_gicd, GICD_ICENABLER + (n / 32) * 4, 1u << (n % 32));
        waitDistributor();
    }
}

void GICv3::enableVector(IOInterruptVectorNumber vectorNumber, IOInterruptVector *vector)
{
    uint32_t n = (uint32_t)vectorNumber;

    if (n < GIC_SPI_BASE) {
        volatile uint8_t *rd = redistributorOf(vector);

        if (!rd) {
            IOLog("GICv3: no redistributor for INTID %u\n", n);
            return;
        }
        // Group 1, as pe_fiq.c leaves every private interrupt but the timers.
        wr32(rd, GICR_IGROUPR0, rd32(rd, GICR_IGROUPR0) | (1u << n));
        wr8(rd, GICR_IPRIORITYR + n, GIC_PRIORITY);
        wr32(rd, GICR_ISENABLER0, 1u << n);
    }
    else {
        wr32(_gicd, GICD_ISENABLER + (n / 32) * 4, 1u << (n % 32));
    }
}

void GICv3::sendIPI(unsigned int cpu_id, bool deferred)
{
    uint64_t mpidr;
    uint64_t sgi;

    if (cpu_id >= GIC_MAX_CPUS || !_cpuKnown[cpu_id])
        panic("GICv3: no CPU node for logical CPU %u", cpu_id);
    mpidr = _cpuPhys[cpu_id];
    // ICC_SGI1R_EL1: Aff3 [55:48], Aff2 [39:32], INTID [27:24], Aff1 [23:16],
    // target list [15:0] (bit Aff0 of the cluster).
    sgi = (((mpidr >> 32) & 0xff) << 48) | (((mpidr >> 16) & 0xff) << 32) |
          ((uint64_t)(deferred ? SGI_IPI_DEFERRED : SGI_IPI) << 24) |
          (((mpidr >> 8) & 0xff) << 16) | (1ull << (mpidr & 0xf));
    __asm__ volatile("dsb ishst" ::: "memory");
    __builtin_arm_wsr64("ICC_SGI1R_EL1", sgi);
    __builtin_arm_isb(15);
}

void GICv3::cancelDeferredIPI(unsigned int cpu_id)
{
    // A deferred IPI is an SGI already sent; there is nothing to take back
    // (design-arm64-board.md D-10).
    (void)cpu_id;
}
