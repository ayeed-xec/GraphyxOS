/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The ACPI tables ACPIPlatformExpert reads before it publishes its nubs: the
 * RSDP, the RSDT or XSDT behind it, the MADT (local and IO APICs) and the
 * FADT (reset register, century byte, boot architecture flags). Every table is
 * found by physical address through the caller's map function and is checked
 * for bounds and checksum before a byte of it is trusted (ACPI 6.5 chapter 5).
 * Tables of any other kind are passed over with only their signature read.
 */
#ifndef ACPI_TABLES_H
#define ACPI_TABLES_H

#include <stdint.h>

/* Equal to xnu's MAX_CPUS: more would overrun its per-CPU arrays. */
#define ACPI_MAX_CPUS 64
#define ACPI_MAX_IOAPICS 16

/* Negative results; ACPI_OK is 0. Each failure leaves the output untouched. */
enum acpi_status {
    ACPI_OK = 0,
    ACPI_ERR_MAP = -1,               /* map failed or returned fewer bytes */
    ACPI_ERR_RSDP_SIGNATURE = -2,    /* RSDP does not start with "RSD PTR " */
    ACPI_ERR_RSDP_CHECKSUM = -3,     /* first 20 bytes do not sum to 0 */
    ACPI_ERR_RSDP_EXT_CHECKSUM = -4, /* 36 bytes do not sum to 0 */
    ACPI_ERR_ROOT_SIGNATURE = -5,    /* RSDT/XSDT signature not as expected */
    ACPI_ERR_ROOT_CHECKSUM = -6,     /* root table checksum is not 0 */
    ACPI_ERR_TABLE_CHECKSUM = -7,    /* a table reached through the root is bad */
    ACPI_ERR_ENTRY = -8,             /* MADT length or entry is malformed */
    ACPI_ERR_TOO_MANY = -9,          /* more CPUs or IO APICs than the arrays hold */
    ACPI_ERR_NO_MADT = -10,          /* no APIC table in the root */
};

/* One mapped physical range. base is the first byte, phys the address mapped
 * and len the bytes the mapping covers. */
struct acpi_map {
    const uint8_t *base;
    uint64_t phys;
    uint64_t len;
};

/* Map [phys, phys + len) read-only. Returns 0 on success and stores a mapping
 * of at least len bytes in *out, or nonzero on failure. */
typedef int (*acpi_map_fn)(uint64_t phys, uint64_t len, struct acpi_map *out);

/* ACPI 6.5 5.2.3.1 generic address structure. */
struct acpi_gas {
    uint8_t space_id;
    uint8_t bit_width;
    uint8_t bit_offset;
    uint8_t access_width;
    uint64_t address;
};

struct acpi_cpu {
    uint32_t apic_id;
    uint32_t uid;
    uint8_t x2apic;
};

struct acpi_ioapic {
    uint8_t id;
    uint32_t address;
    uint32_t gsi_base;
};

struct acpi_platform {
    uint64_t lapic_address;
    uint8_t rsdp_rev; /* RSDP revision (offset 15) */
    uint32_t madt_flags;
    uint8_t irst;          /* FADT IA-PC boot architecture flags (offset 109) */
    uint8_t century;       /* FADT century index (offset 108), 0 if none */
    uint32_t fadt_flags;   /* FADT flags (offset 112) */
    int reset_reg_present; /* table long enough to hold RESET_REG and RESET_VALUE */
    struct acpi_gas reset_reg;
    uint8_t reset_value;
    uint32_t ncpus;
    uint32_t cpus_disabled;              /* MADT type 0/9 entries with the enable bit clear */
    uint32_t cpus_duplicate;             /* enabled entries for an APIC id already held */
    uint32_t cpus_dropped;               /* enabled entries above ACPI_MAX_CPUS */
    int boot_cpu_listed;                 /* the MADT names the boot processor */
    struct acpi_cpu cpus[ACPI_MAX_CPUS]; /* the boot processor is the first */
    uint32_t nioapics;
    struct acpi_ioapic ioapics[ACPI_MAX_IOAPICS];
};

/* Parse the tables starting at rsdp_phys. On success returns ACPI_OK and fills
 * *out; MADT is required, FADT is used when present. The list of processors
 * starts with boot_apic_id, the one that is running, whether or not the MADT
 * names it. */
#ifdef __cplusplus
extern "C" {
#endif
int acpi_parse(acpi_map_fn map, uint64_t rsdp_phys, uint32_t boot_apic_id,
               struct acpi_platform *out);
#ifdef __cplusplus
}
#endif

#endif
