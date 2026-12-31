/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef VIRTBOARD_PMGR_H
#define VIRTBOARD_PMGR_H

#include <IOKit/IOPMGR.h>

#include "virtboard.h"

/*
 * CPU power for the VIRTBOARD board over PSCI (design-arm64-board.md 2.9 step 6):
 * cpu_boot_thread waits for an IOPMGR before it registers the CPUs. One
 * always-on cluster; no idle state deeper than WFI.
 */
class VirtBoardPMGR : public IOPMGR {
    OSDeclareDefaultStructors(VirtBoardPMGR);

    enum virtboard_conduit _conduit;
    // By logical id: enableCPUCore is no place for the registry's locks.
    uint64_t _mpidr[VIRTBOARD_MAX_CPUS];
    bool _known[VIRTBOARD_MAX_CPUS];

  public:
    virtual bool start(IOService *provider) override;
    virtual void enableCPUCore(unsigned int cpu_id, uint64_t entry_pa) override;
    virtual void disableCPUCore(unsigned int cpu_id) override;
    virtual void enableCPUCluster(unsigned int cluster_id) override;
    virtual void disableCPUCluster(unsigned int cluster_id) override;
    virtual void initCPUIdle(ml_processor_info_t *info) override;
    virtual void enterCPUIdle(UInt64 *newIdleTimeoutTicks) override;
    virtual void exitCPUIdle(UInt64 *newIdleTimeoutTicks) override;
    virtual void updateCPUIdle(UInt64 *newIdleTimeoutTicks) override;
};

#endif /* VIRTBOARD_PMGR_H */
