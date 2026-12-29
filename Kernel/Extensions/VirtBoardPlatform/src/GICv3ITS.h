/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef GICV3_ITS_H
#define GICV3_ITS_H

#include <IOKit/IOBufferMemoryDescriptor.h>
#include <IOKit/IOLocks.h>
#include <IOKit/pci/IOPCIPrivate.h>

/*
 * The Interrupt Translation Service of a GICv3 (Arm IHI 0069, chapter 5): a PCI
 * device writes an event number to one register, and the ITS turns it and the
 * device's id into an LPI, an interrupt that exists only as a message. IOPCIFamily's
 * controller gives out the vectors; this one keeps the ITS's tables in step.
 *
 * A vector is an LPI, counted from GIC_LPI_BASE, and its event number is the same
 * for every device: the first LPI is event 0.
 */
class GICv3ITS : public IOPCIMessagedInterruptController {
    OSDeclareDefaultStructors(GICv3ITS);

  public:
    static const uint32_t kLPIBase = 8192;
    static const uint32_t kLPICount = 256;

    /*
     * `its` and `gicr` are the mapped ITS and the redistributor of the CPU that
     * takes the interrupts, and the physical addresses are theirs. NULL when
     * the hardware has no LPIs or does not take the tables.
     */
    static GICv3ITS *withRegisters(volatile uint8_t *its, uint64_t itsPhysical,
                                   volatile uint8_t *gicr, uint64_t gicrPhysical,
                                   uint32_t distributorType);
    virtual void free(void) override;

    /* What a device writes, and where, to raise an LPI. */
    void message(uint32_t intid, uint32_t message[3]) const;

    virtual void deallocateInterrupt(UInt32 vector) override;

  protected:
    virtual bool allocateInterruptVectors(IOService *device, uint32_t numVectors,
                                          IORangeScalar *rangeStartOut) override;

  private:
    /* A device's translation table, and how many vectors use it. */
    struct Device {
        Device *next;
        uint32_t id;
        uint32_t users;
        IOBufferMemoryDescriptor *table;
    };

    volatile uint8_t *_its;
    volatile uint8_t *_gicr;
    uint64_t _itsPhysical;
    uint64_t _target; /* the redistributor, as commands name it */
    uint32_t _entrySize;
    uint32_t _deviceLimit;
    uint32_t _commandWrite; /* the next command's offset */
    IOLock *_lock;
    IOBufferMemoryDescriptor *_commands;
    IOBufferMemoryDescriptor *_configuration;
    IOBufferMemoryDescriptor *_pending;
    IOBufferMemoryDescriptor *_tables[8];
    Device *_devices;
    Device *_owner[kLPICount];

    bool setUp(uint64_t gicrPhysical, uint32_t distributorType);
    bool setUpTables(uint64_t type);
    bool send(const uint64_t command[4]);
    bool synchronize(void);
    bool mapDevice(Device *device, bool valid);
    Device *copyDevice(uint32_t id);
    void dropDevice(Device *device);
    static bool deviceID(IOService *service, uint32_t *id);
};

#endif /* GICV3_ITS_H */
