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

int32_t virtboard_psci(enum virtboard_conduit conduit, uint64_t fn, uint64_t a1, uint64_t a2,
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
    return (int32_t)x0;
}

static bool number(IORegistryEntry *entry, const char *name, uint32_t *value)
{
    OSData *data = OSDynamicCast(OSData, entry->getProperty(name));

    if (!data || data->getLength() != sizeof(uint32_t))
        return false;
    *value = *(const uint32_t *)data->getBytesNoCopy();
    return true;
}

bool virtboard_cpu(unsigned int cpu_id, uint64_t *mpidr, uint32_t *index)
{
    IORegistryEntry *cpus = IORegistryEntry::fromPath("/cpus", gIODTPlane);
    OSIterator *iter = cpus ? cpus->getChildIterator(gIODTPlane) : NULL;
    IORegistryEntry *cpu;
    uint32_t reg;
    bool found = false;

    while (iter && !found && (cpu = (IORegistryEntry *)iter->getNextObject()) != NULL) {
        OSNumber *logical = OSDynamicCast(OSNumber, cpu->getProperty("logical-cpu-id"));

        if (!logical || logical->unsigned32BitValue() != cpu_id || !number(cpu, "reg", &reg) ||
            !number(cpu, "cpu-id", index))
            continue;
        *mpidr = reg;
        found = true;
    }
    OSSafeReleaseNULL(iter);
    OSSafeReleaseNULL(cpus);
    return found;
}
