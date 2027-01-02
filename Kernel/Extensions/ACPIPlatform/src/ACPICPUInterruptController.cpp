/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include <IOKit/IOLib.h>
#include <libkern/c++/OSData.h>

#include "ACPICPUInterruptController.h"

#define LAPIC_DEFAULT_INTERRUPT_BASE 0xD0

extern "C" void lapic_end_of_interrupt(void);

#define super IOCPUInterruptController
OSDefineMetaClassAndStructors(ACPICPUInterruptController, IOCPUInterruptController);

bool ACPICPUInterruptController::init(void)
{
    if (!super::init())
        return false;
    for (int i = 0; i < 256; i++) {
        _strays[i] = 0;
        _strayNew[i] = false;
        _strayLogged[i] = false;
    }
    _strayReport = thread_call_allocate(&ACPICPUInterruptController::reportStrays, this);
    return _strayReport != NULL;
}

/* On a thread: what the handler may not do itself. */
void ACPICPUInterruptController::reportStrays(thread_call_param_t self, thread_call_param_t unused)
{
    ACPICPUInterruptController *me = (ACPICPUInterruptController *)self;
    uint32_t counts[256];
    OSData *data;

    (void)unused;
    for (int vector = 0; vector < 256; vector++) {
        counts[vector] = me->_strays[vector];
        if (me->_strayNew[vector] && !me->_strayLogged[vector]) {
            me->_strayLogged[vector] = true;
            IOLog("ACPICPU: stray vector 0x%x\n", vector);
        }
    }
    data = OSData::withBytes(counts, sizeof(counts));
    if (data) {
        me->setProperty("IOInterruptStrays", data);
        data->release();
    }
}

void ACPICPUInterruptController::free(void)
{
    if (_strayReport) {
        thread_call_cancel_wait(_strayReport);
        thread_call_free(_strayReport);
        _strayReport = NULL;
    }
    OSSafeReleaseNULL(_messaged);
    super::free();
}

void ACPICPUInterruptController::setMessagedController(IOPCIMessagedInterruptController *controller)
{
    _messaged = controller;
}

IOReturn ACPICPUInterruptController::handleInterrupt(void *refCon, IOService *nub, int source)
{
    /* The vector alone, or the processor above it. */
    const int vector = source & 0xff;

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

    /* In the interrupt: count, and leave the rest to a thread. */
    if (vector >= 0 && vector < 256) {
        _strays[vector]++;
        if (!_strayNew[vector]) {
            _strayNew[vector] = true;
            thread_call_enter(_strayReport);
        }
    }

    lapic_end_of_interrupt();
    return kIOReturnInvalid;
}
