/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include <IOKit/IOLib.h>
#include <libkern/c++/OSData.h>

#include "ACPICPUInterruptController.h"

#define LAPIC_DEFAULT_INTERRUPT_BASE 0xD0

extern "C" int cpu_number(void);
extern "C" void lapic_end_of_interrupt(void);

#define super IOCPUInterruptController
OSDefineMetaClassAndStructors(ACPICPUInterruptController, IOCPUInterruptController);

bool ACPICPUInterruptController::init(void)
{
    if (!super::init())
        return false;
    for (int i = 0; i < 256; i++) {
        _strays[i] = 0;
        _strayLogged[i] = false;
    }
    return true;
}

void ACPICPUInterruptController::free(void)
{
    OSSafeReleaseNULL(_messaged);
    super::free();
}

void ACPICPUInterruptController::setMessagedController(IOPCIMessagedInterruptController *controller)
{
    _messaged = controller;
}

IOReturn ACPICPUInterruptController::handleInterrupt(void *refCon, IOService *nub, int source)
{
    int cpu, vector;

    if (source < 0x100) {
        cpu = (int)cpu_number();
        vector = source;
    }
    else {
        cpu = (source >> 8) & 0xff;
        vector = source & 0xff;
    }

    if (_messaged && vector >= kMessagedBase && vector < kMessagedBase + kMessagedCount) {
        _messaged->handleInterrupt(refCon, nub, vector);
        lapic_end_of_interrupt();
        return kIOReturnSuccess;
    }

    if (vector >= 0 && vector < numSources && vector < LAPIC_DEFAULT_INTERRUPT_BASE) {
        IOInterruptVector *v = &vectors[vector];
        if (v->interruptRegistered && v->handler) {
            v->handler(v->target, v->refCon, v->nub, v->source);
            return kIOReturnSuccess;
        }
    }

    if (vector >= 0 && vector < 256) {
        _strays[vector]++;
        if (!_strayLogged[vector]) {
            OSData *counts;
            _strayLogged[vector] = true;
            IOLog("ACPICPU: stray vector 0x%x on cpu %u\n", vector, (unsigned)cpu);
            counts = OSData::withBytes(_strays, sizeof(_strays));
            if (counts) {
                setProperty("IOInterruptStrays", counts);
                counts->release();
            }
        }
    }

    lapic_end_of_interrupt();
    return kIOReturnInvalid;
}
