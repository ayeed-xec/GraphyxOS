/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * What the VirtBoardPlatform classes share: PSCI calls (Arm DEN 0022) through
 * the conduit the device tree's /arm-io/psci "method" names, and what the CPU
 * nubs IODTPlatformExpert published say of a logical CPU.
 */

#ifndef VIRTBOARD_H
#define VIRTBOARD_H

#include <IOKit/IOService.h>
#include <stdint.h>

#define VIRTBOARD_MAX_CPUS 32 /* of xnu's board */

#define PSCI_SYSTEM_OFF 0x84000008u
#define PSCI_SYSTEM_RESET 0x84000009u
#define PSCI_CPU_ON_64 0xC4000003u

enum virtboard_conduit {
    VIRTBOARD_CONDUIT_NONE = 0,
    VIRTBOARD_CONDUIT_HVC,
    VIRTBOARD_CONDUIT_SMC,
};

/* The conduit from a "method" property ("hvc" or "smc"). */
enum virtboard_conduit virtboard_conduit_from(IORegistryEntry *entry);
/* The conduit of the device tree's /arm-io/psci node. */
enum virtboard_conduit virtboard_psci_conduit(void);
/* A PSCI call; returns its signed 32-bit result, 0 or a PSCI_E_*. */
int32_t virtboard_psci(enum virtboard_conduit conduit, uint64_t fn, uint64_t a1, uint64_t a2,
                       uint64_t a3);
/*
 * The CPU nub xnu gave the logical id cpu_id: the MPIDR affinity in its "reg" and
 * the place in the tree in its "cpu-id". Takes the registry's locks.
 */
bool virtboard_cpu(unsigned int cpu_id, uint64_t *mpidr, uint32_t *index);

#endif /* VIRTBOARD_H */
