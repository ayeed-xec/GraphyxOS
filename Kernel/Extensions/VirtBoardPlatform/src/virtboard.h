/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * What the VirtBoardPlatform classes share: PSCI calls (Arm DEN 0022) through
 * the conduit the device tree's /arm-io/psci "method" names, and the
 * physical CPU id (the "reg" of a /cpus node, MPIDR affinity) of a logical
 * CPU, read from the CPU nubs IODTPlatformExpert published.
 */

#ifndef VIRTBOARD_H
#define VIRTBOARD_H

#include <IOKit/IOService.h>
#include <stdint.h>

#define PSCI_SYSTEM_OFF 0x84000008u
#define PSCI_SYSTEM_RESET 0x84000009u
#define PSCI_CPU_OFF 0x84000002u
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
/* A PSCI call; returns x0 (PSCI_E_* for the calls above). */
int64_t virtboard_psci(enum virtboard_conduit conduit, uint64_t fn, uint64_t a1, uint64_t a2,
                       uint64_t a3);
/* The "reg" of the CPU node whose "logical-cpu-id" is cpu_id. */
bool virtboard_cpu_phys_id(unsigned int cpu_id, uint64_t *phys_id);

#endif /* VIRTBOARD_H */
