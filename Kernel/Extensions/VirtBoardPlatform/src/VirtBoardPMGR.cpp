/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include <IOKit/IOLib.h>

#include "VirtBoardPMGR.h"

#define super IOPMGR
OSDefineMetaClassAndStructors(VirtBoardPMGR, IOPMGR);

bool VirtBoardPMGR::start(IOService *provider)
{
    if (!super::start(provider))
        return false;
    _conduit = virtboard_conduit_from(provider);
    if (_conduit == VIRTBOARD_CONDUIT_NONE) {
        IOLog("VirtBoardPMGR: /arm-io/psci names no hvc or smc method\n");
        return false;
    }
    IOLog("VirtBoardPMGR: PSCI over %s\n", _conduit == VIRTBOARD_CONDUIT_HVC ? "hvc" : "smc");
    registerService();
    return true;
}

void VirtBoardPMGR::enableCPUCore(unsigned int cpu_id, uint64_t entry_pa)
{
    uint64_t mpidr;
    int64_t ret;

    if (!virtboard_cpu_phys_id(cpu_id, &mpidr)) {
        IOLog("VirtBoardPMGR: no CPU node for logical CPU %u\n", cpu_id);
        return;
    }
    ret = virtboard_psci(_conduit, PSCI_CPU_ON_64, mpidr, entry_pa, 0);
    if (ret != 0)
        IOLog("VirtBoardPMGR: PSCI CPU_ON 0x%llx at 0x%llx returned %lld\n",
              (unsigned long long)mpidr, (unsigned long long)entry_pa, (long long)ret);
}

void VirtBoardPMGR::disableCPUCore(unsigned int cpu_id)
{
    // Runs on the CPU going down, before it parks in WFI (PE_cpu_down); the
    // core stays powered, as disableCPUCore's contract allows.
    (void)cpu_id;
}

void VirtBoardPMGR::enableCPUCluster(unsigned int cluster_id)
{
    (void)cluster_id;
}

void VirtBoardPMGR::disableCPUCluster(unsigned int cluster_id)
{
    (void)cluster_id;
}

void VirtBoardPMGR::initCPUIdle(ml_processor_info_t *info)
{
    IOLog("VirtBoardPMGR: CPU phys 0x%x registering\n", (unsigned)info->phys_id);
}

void VirtBoardPMGR::enterCPUIdle(UInt64 *newIdleTimeoutTicks)
{
    (void)newIdleTimeoutTicks;
}

void VirtBoardPMGR::exitCPUIdle(UInt64 *newIdleTimeoutTicks)
{
    (void)newIdleTimeoutTicks;
}

void VirtBoardPMGR::updateCPUIdle(UInt64 *newIdleTimeoutTicks)
{
    (void)newIdleTimeoutTicks;
}
