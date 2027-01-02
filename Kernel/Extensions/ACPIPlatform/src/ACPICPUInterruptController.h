/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef ACPICPU_INTERRUPT_CONTROLLER_H
#define ACPICPU_INTERRUPT_CONTROLLER_H

typedef void (*ipi_handler_t)(void);
#include <IOKit/IOCPU.h>
#include <IOKit/pci/IOPCIPrivate.h>
#include <kern/thread_call.h>

class ACPICPUInterruptController : public IOCPUInterruptController {
    OSDeclareDefaultStructors(ACPICPUInterruptController);

    /*
     * Vectors nobody registered for. The handler runs in the interrupt, where
     * nothing may wait: it counts, and the first time a vector strays it asks
     * a thread to log it and publish the counts as IOInterruptStrays.
     */
    volatile uint32_t _strays[256];
    volatile bool _strayNew[256];
    bool _strayLogged[256]; /* the reporting thread's own */
    thread_call_t _strayReport;

    static void reportStrays(thread_call_param_t self, thread_call_param_t unused);
    IOPCIMessagedInterruptController *_messaged;

  public:
    /* The vectors PCI devices send as messages: below the local APIC's own. */
    static const int kMessagedBase = 0x90;
    static const int kMessagedCount = 0x40;

    /* Takes the reference: the controller lives as long as this one. */
    void setMessagedController(IOPCIMessagedInterruptController *controller);
    IOPCIMessagedInterruptController *messagedController(void) const { return _messaged; }
    virtual void free(void) override;
    virtual bool init(void) override;
    virtual IOReturn handleInterrupt(void *refCon, IOService *nub, int source) override;
};

#endif /* ACPICPU_INTERRUPT_CONTROLLER_H */
