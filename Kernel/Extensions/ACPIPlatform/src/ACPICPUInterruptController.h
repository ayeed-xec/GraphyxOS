/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef ACPICPU_INTERRUPT_CONTROLLER_H
#define ACPICPU_INTERRUPT_CONTROLLER_H

typedef void (*ipi_handler_t)(void);
#include <IOKit/IOCPU.h>

class ACPICPUInterruptController : public IOCPUInterruptController {
    OSDeclareDefaultStructors(ACPICPUInterruptController);

    uint32_t _strays[256];
    bool _strayLogged[256];

  public:
    virtual bool init(void) override;
    virtual IOReturn handleInterrupt(void *refCon, IOService *nub, int source) override;
};

#endif /* ACPICPU_INTERRUPT_CONTROLLER_H */
