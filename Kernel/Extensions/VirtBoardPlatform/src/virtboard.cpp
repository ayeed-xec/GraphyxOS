/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include <IOKit/IODeviceTreeSupport.h>
#include <IOKit/IOLib.h>
#include <libkern/c++/OSData.h>
#include <libkern/c++/OSIterator.h>
#include <libkern/c++/OSNumber.h>
#include <string.h>

#include "virtboard.h"

enum virtboard_conduit virtboard_conduit_from(IORegistryEntry *entry)
{
    OSData *method = entry ? OSDynamicCast(OSData, entry->getProperty("method")) : NULL;

    if (!method || method->getLength() < 3)
        return VIRTBOARD_CONDUIT_NONE;
    if (memcmp(method->getBytesNoCopy(), "hvc", 3) == 0)
        return VIRTBOARD_CONDUIT_HVC;
    if (memcmp(method->getBytesNoCopy(), "smc", 3) == 0)
        return VIRTBOARD_CONDUIT_SMC;
    return VIRTBOARD_CONDUIT_NONE;
}

enum virtboard_conduit virtboard_psci_conduit(void)
{
    IORegistryEntry *psci = IORegistryEntry::fromPath("/arm-io/psci", gIODTPlane);
    enum virtboard_conduit conduit = virtboard_conduit_from(psci);

    if (psci)
        psci->release();
    return conduit;
}

int64_t virtboard_psci(enum virtboard_conduit conduit, uint64_t fn, uint64_t a1, uint64_t a2,
                       uint64_t a3)
{
    register uint64_t x0 __asm__("x0") = fn;
    register uint64_t x1 __asm__("x1") = a1;
    register uint64_t x2 __asm__("x2") = a2;
    register uint64_t x3 __asm__("x3") = a3;

    /* SMCCC 1.0 lets the callee change x4-x17. */
    if (conduit == VIRTBOARD_CONDUIT_HVC) {
        __asm__ volatile("hvc #0"
                         : "+r"(x0), "+r"(x1), "+r"(x2), "+r"(x3)
                         :
                         : "x4", "x5", "x6", "x7", "x8", "x9", "x10", "x11", "x12", "x13", "x14",
                           "x15", "x16", "x17", "memory");
    }
    else if (conduit == VIRTBOARD_CONDUIT_SMC) {
        __asm__ volatile("smc #0"
                         : "+r"(x0), "+r"(x1), "+r"(x2), "+r"(x3)
                         :
                         : "x4", "x5", "x6", "x7", "x8", "x9", "x10", "x11", "x12", "x13", "x14",
                           "x15", "x16", "x17", "memory");
    }
    else {
        return -1; /* PSCI_E_NOT_SUPPORTED */
    }
    return (int64_t)x0;
}

bool virtboard_cpu_phys_id(unsigned int cpu_id, uint64_t *phys_id)
{
    IORegistryEntry *cpus = IORegistryEntry::fromPath("/cpus", gIODTPlane);
    OSIterator *iter;
    IORegistryEntry *cpu;
    bool found = false;

    if (!cpus)
        return false;
    iter = cpus->getChildIterator(gIODTPlane);
    while (iter && !found && (cpu = (IORegistryEntry *)iter->getNextObject()) != NULL) {
        OSNumber *logical = OSDynamicCast(OSNumber, cpu->getProperty("logical-cpu-id"));
        OSData *reg = OSDynamicCast(OSData, cpu->getProperty("reg"));

        if (!logical || !reg || logical->unsigned32BitValue() != cpu_id)
            continue;
        if (reg->getLength() == sizeof(uint32_t))
            *phys_id = *(const uint32_t *)reg->getBytesNoCopy();
        else if (reg->getLength() == sizeof(uint64_t))
            *phys_id = *(const uint64_t *)reg->getBytesNoCopy();
        else
            continue;
        found = true;
    }
    if (iter)
        iter->release();
    cpus->release();
    return found;
}
