// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors
#ifndef LOADER_ADT_ARM64_H
#define LOADER_ADT_ARM64_H

#include <stdint.h>

#include "dtree.h"
#include "fdt.h"
#include "nvram.h"
#include "pci.h"

/*
 * The VIRTBOARD board's Apple device tree (design-arm64-board.md 4.3), built from
 * the flattened tree QEMU's virt machine hands the firmware. The facts xnu
 * and the VirtBoard kexts read are taken from the FDT into arm64_platform;
 * adt_arm64_build lays them out the way pexpert and IOKit look for them.
 */

// Why arm64_platform_from_fdt refused a tree.
enum arm64_fdt_error {
    ARM64_FDT_OK = 0,
    ARM64_FDT_NO_MEMORY = 1,
    ARM64_FDT_NO_GIC = 2,
    ARM64_FDT_NO_UART = 3,
    ARM64_FDT_NO_CPU = 4,
    ARM64_FDT_NO_PMU = 5,
    ARM64_FDT_NO_PSCI = 6,
    ARM64_FDT_NO_RTC = 7,
    ARM64_FDT_SOC_RANGE = 8,
    // The processor the loader runs on is not among the cpu@ nodes, or not one
    // the board can hold.
    ARM64_FDT_BOOT_CPU = 9,
    // A device the tree describes without an interrupt.
    ARM64_FDT_NO_INTERRUPT = 10,
    // A PCI host bridge whose node does not read.
    ARM64_FDT_PCI = 11,
};

#define ARM64_SOC_ALIGN 0x1000000ull // the I/O window starts on 16 MiB
#define ARM64_SEED_MAX 64u
// arm64 xnu asks the boot loader for 4 * SHA512_DIGEST_LENGTH seed bytes
// (osfmk/prng/prng_random.c BOOTLOADER_ENTROPY_REQUEST_SIZE) and panics on fewer.
#define ADT_SEED_LENGTH 256u

// The affinity fields of MPIDR_EL1.
#define ARM64_MPIDR_AFFINITY 0xff00ffffffull
// What the VIRTBOARD board of xnu holds (ADR-571, ADR-573): Aff1 0 and 1, and
// the 16 processors of each that one SGI can name.
#define ARM64_CPU_MAX 32u
#define ARM64_CPU_AFFINITY 0x10full

// Why a processor is left out of the tree; ARM64_CPU_OK when it is not.
enum arm64_cpu_fault {
    ARM64_CPU_OK = 0,
    ARM64_CPU_STATUS,    // its node is not "okay"
    ARM64_CPU_METHOD,    // it does not start through PSCI
    ARM64_CPU_RANGE,     // its affinity is not one the board holds
    ARM64_CPU_DUPLICATE, // another node has its affinity
    ARM64_CPU_REFUSED,   // CPU_ON returned an error
    ARM64_CPU_SILENT,    // it did not run, or did not go off again
    ARM64_CPU_LEVEL,     // it starts above EL1
    ARM64_CPU_NO_PROBE,  // there is no memory to test it with
};

struct arm64_cpu {
    uint64_t mpidr; // affinity fields only
    enum arm64_cpu_fault fault;
    int32_t psci_error; // with ARM64_CPU_REFUSED
};

// The nodes looked at. QEMU's machine can have 512, which the board cannot.
#define ARM64_CPU_NODES 64u

struct arm64_platform {
    uint64_t ram_base, ram_size;
    uint64_t soc_base, soc_size; // the /arm-io window, below RAM
    uint64_t gicd, gicd_size, gicr, gicr_size;
    uint64_t its, its_size; // size 0: the GIC translates no message interrupts
    uint64_t uart, uart_size;
    uint64_t rtc, rtc_size;
    uint64_t flash, flash_size;             // the flash unit with the NVRAM banks; size 0: none
    uint64_t nvram, nvram_size;             // the banks, at the unit's end
    struct arm64_cpu cpus[ARM64_CPU_NODES]; // in the order of the FDT
    uint32_t cpu_count;                     // of cpus
    uint32_t cpu_nodes;                     // in the FDT, which may be more
    uint32_t boot_cpu;                      // the one the loader runs on, in cpus
    uint32_t uart_intid, rtc_intid, pmu_intid;
    char psci_method[8];
    char model[64];
    uint8_t fdt_seed[ARM64_SEED_MAX];
    uint32_t fdt_seed_len;
    struct pci_host pci; // window_count 0: no PCI
};

// GIC INTIDs from an FDT "interrupts" triple <type number flags>.
uint32_t arm64_intid(uint32_t type, uint32_t number);

// boot_mpidr is the MPIDR_EL1 of the processor the loader runs on.
int arm64_platform_from_fdt(const struct fdt *fdt, uint64_t boot_mpidr, struct arm64_platform *out);

// The flash the board's variables are kept in: the second unit of QEMU virt's
// "cfi-flash" (the first holds the firmware's code), 32 bits wide. The unit
// and its firmware are not required; without them the board has no NVRAM.
#define ARM64_FLASH_UNIT 1u
#define ARM64_FLASH_WIDTH 4u

// The phandles the tree gives the nodes other nodes name.
#define ADT_PHANDLE_GIC 1u
#define ADT_PHANDLE_UART 2u
#define ADT_PHANDLE_RTC 4u
#define ADT_PHANDLE_ARM_IO 5u
#define ADT_PHANDLE_PSCI 6u
#define ADT_PHANDLE_CPU(id) (16u + (id))

// The CPU nub's interrupt specifiers, one cell each (2.9 step 3): SGI 0 is the
// immediate IPI, the PMU's PPI the PMI, SGI 1 the deferred IPI. An INTID below
// 32 is another interrupt on each processor, and has a number for each (ADR-574);
// GICv3.kext knows the same rule.
#define ADT_SGI_IPI 0u
#define ADT_SGI_DEFERRED 1u
#define ADT_PRIVATE_BASE 1024u
#define ADT_PRIVATE_INTERRUPT(id, intid) (ADT_PRIVATE_BASE + 32u * (id) + (intid))

struct adt_arm64 {
    int chosen;
    int memory_map;
};

/*
 * Adds the VIRTBOARD nodes to `dt`, whose root and /chosen exist: the root's
 * identity, /chosen's RAM range, seed and debug flag, /cpus with a cpuN for each
 * processor that has no fault, /arm-io and
 * its gic, uart0, rtc, psci and (with NVRAM banks) nvram, /defaults and /product. `cntfrq` is
 * CNTFRQ_EL0. `unsealed_root` is the boot policy that lets xnu start from a
 * volume without a seal. Returns 0, or -1 when the tree storage is full.
 */
int adt_arm64_build(struct device_tree *dt, int root, int chosen, const struct arm64_platform *p,
                    uint32_t cntfrq, const uint8_t seed[ADT_SEED_LENGTH], int debug_enabled,
                    int unsealed_root, int have_integrity_mask, uint64_t integrity_mask);

// What iBoot sets aside for the text of a panic (PE_init_panicheader's comment
// in pexpert/arm/pe_init.c gives this size).
#define ADT_PANIC_LOG_SIZE 0x80000u

// Names the memory arm64 xnu writes a panic to: /pram and
// /chosen/embedded-panic-log-size. Returns 0, or -1 when the storage is full.
int adt_panic_region(struct device_tree *dt, int root, int chosen, uint64_t base);

/*
 * Hands the kernel its variable store: in /chosen the image (NVRAM_BANK_SIZE
 * bytes), the bank geometry, the bank the image is of, and nvram-raw, which
 * tells xnu's V3 handler that its driver writes NOR flash (appends, and
 * clears bits in place). Returns 0, or -1 when the storage is full.
 */
int adt_nvram(struct device_tree *dt, int chosen, uint32_t current_bank, const uint8_t *image);

#endif
