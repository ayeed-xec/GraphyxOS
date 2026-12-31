/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef GICV3_H
#define GICV3_H

#include <IOKit/IOInterruptController.h>
#include <IOKit/IOMemoryDescriptor.h>
#include <machine/machine_routines.h>

class GICv3ITS;

#define GIC_MAX_CPUS 32

/*
 * The GICv3 driver of the VIRTBOARD board (design-arm64-board.md 2.9, 4.6):
 * the child controller of xnu's PassthruInterruptController. It owns the
 * group 1 interrupts (IRQ): SGIs, PPIs other than the group 0 timer that
 * pe_fiq.c keeps, and SPIs. A source's vector number is the one cell of an
 * "interrupts" entry whose interrupt-parent is the GIC. For an SPI it is the
 * INTID. An INTID below 32 is another interrupt on each processor, so there it
 * is 1024 + 32 * the processor's "cpu-id" + INTID (ADR-574). IPIs are SGI 0
 * (immediate) and SGI 1 (deferred).
 */
class GICv3 : public IOInterruptController {
    OSDeclareDefaultStructors(GICv3);

    IOMemoryMap *_gicdMap;
    IOMemoryMap *_gicrMap;
    IOMemoryMap *_itsMap;
    GICv3ITS *_its;
    volatile uint8_t *_gicd;
    volatile uint8_t *_gicr;
    uint64_t _gicrSize;
    uint32_t _numIntids;  // SPIs end here
    uint32_t _numVectors; // with every processor's private ones
    uint64_t _bootAffinity;
    const OSSymbol *_name;
    uint32_t _spurious;
    // The processors by logical id, taken at start from the CPU nubs (they
    // exist before /arm-io's): sendIPI and handleInterrupt run with interrupts
    // off and cannot take the registry's locks.
    struct {
        uint64_t mpidr;
        uint32_t vectors; // of its INTID 0; 0 when there is no such processor
    } _cpus[GIC_MAX_CPUS];
    // By "cpu-id", as the vectors are; NULL when there is no such processor.
    volatile uint8_t *_redistributors[GIC_MAX_CPUS];

    bool findProcessors(void);
    bool isVector(IOInterruptVectorNumber number) const;
    volatile uint8_t *redistributorFor(uint64_t mpidr);
    void waitDistributor(void);
    void enableProcessor(unsigned int cpu_id);
    static bool processorEvent(void *me, enum cpu_event event, unsigned int cpu_id);

  public:
    /* The controller of message interrupts, or NULL without an ITS. */
    GICv3ITS *messagedController(void) const { return _its; }

    virtual bool start(IOService *provider) override;
    virtual void free(void) override;

    virtual IOReturn registerInterrupt(IOService *nub, int source, void *target,
                                       IOInterruptHandler handler, void *refCon) override;
    virtual IOInterruptAction getInterruptHandlerAddress(void) override;
    virtual IOReturn handleInterrupt(void *refCon, IOService *nub, int source) override;

    virtual bool vectorCanBeShared(IOInterruptVectorNumber vectorNumber,
                                   IOInterruptVector *vector) override;
    virtual int getVectorType(IOInterruptVectorNumber vectorNumber,
                              IOInterruptVector *vector) override;
    virtual void disableVectorHard(IOInterruptVectorNumber vectorNumber,
                                   IOInterruptVector *vector) override;
    virtual void enableVector(IOInterruptVectorNumber vectorNumber,
                              IOInterruptVector *vector) override;

    virtual void sendIPI(unsigned int cpu_id, bool deferred) override;
    virtual void cancelDeferredIPI(unsigned int cpu_id) override;
};

#endif /* GICV3_H */
