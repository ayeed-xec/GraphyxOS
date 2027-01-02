/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef ACPICPU_H
#define ACPICPU_H

typedef void (*ipi_handler_t)(void);
#include <IOKit/IOCPU.h>

class ACPIPlatformExpert;

/* xnu's: once for each processor without `start`, and then again to start each. */
extern "C" kern_return_t ml_processor_register(cpu_id_t cpu_id, uint32_t lapic_id,
                                               processor_t *processor_out, boolean_t boot_cpu,
                                               boolean_t start);

class ACPICPU : public IOCPU {
    OSDeclareDefaultStructors(ACPICPU);

    ACPIPlatformExpert *_pe;
    uint32_t _apicID;
    bool _bootCPU;
    bool _takesInterrupts;

  public:
    virtual bool start(IOService *provider) override;
    virtual void initCPU(bool boot) override;
    virtual void quiesceCPU(void) override;
    virtual kern_return_t startCPU(vm_offset_t start_paddr, vm_offset_t arg_paddr) override;
    virtual void haltCPU(void) override;
    virtual const OSSymbol *getCPUName(void) override;

    kern_return_t startPhase2(void);
    uint32_t apicID(void) const { return _apicID; }
    bool isBootCPU(void) const { return _bootCPU; }
    bool takesInterrupts(void) const { return _takesInterrupts; }
};

#endif /* ACPICPU_H */
