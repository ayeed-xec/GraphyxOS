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
    for (unsigned int cpu = 0; cpu < VIRTBOARD_MAX_CPUS; cpu++) {
        uint32_t index;

        _known[cpu] = virtboard_cpu(cpu, &_mpidr[cpu], &index);
    }
    IOLog("VirtBoardPMGR: PSCI over %s\n", _conduit == VIRTBOARD_CONDUIT_HVC ? "hvc" : "smc");
    registerService();
    return true;
}

void VirtBoardPMGR::enableCPUCore(unsigned int cpu_id, uint64_t entry_pa)
{
    int32_t ret;

    if (cpu_id >= VIRTBOARD_MAX_CPUS || !_known[cpu_id]) {
        IOLog("VirtBoardPMGR: no CPU node for logical CPU %u\n", cpu_id);
        return;
    }
    // What xnu wrote for the new CPU is in memory before the CPU runs.
    __builtin_arm_dsb(15);
    ret = virtboard_psci(_conduit, PSCI_CPU_ON_64, _mpidr[cpu_id], entry_pa, 0);
    // The loader has seen this CPU start (ADR-572). xnu gives it some seconds
    // more and then panics; this line says why.
    if (ret != 0)
        IOLog("VirtBoardPMGR: PSCI CPU_ON 0x%llx at 0x%llx returned %d\n",
              (unsigned long long)_mpidr[cpu_id], (unsigned long long)entry_pa, ret);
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
