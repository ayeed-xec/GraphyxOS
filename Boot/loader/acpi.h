// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors
#ifndef LOADER_ACPI_H
#define LOADER_ACPI_H

#include <stdint.h>

#include "efi.h"

// S04: the PCI configuration window boot_args carries (pciConfigSpace*).
struct pci_window {
    uint64_t base;      // ECAM base address
    uint32_t start_bus; // first bus number the window covers
    uint32_t end_bus;   // last bus number the window covers
};

// Whether the UEFI configuration table carries an ACPI RSDP.
int acpi_present(const struct efi_system_table *st);

// Read the firmware's ACPI tables through the UEFI configuration table and
// return the memory-mapped PCI configuration window MCFG describes.
// Returns 1 and fills *out when an allocation is found, 0 otherwise.
int acpi_pci_window(const struct efi_system_table *st, struct pci_window *out);

// A free-running counter the firmware describes, for calibrating the TSC.
enum acpi_timer_kind {
    ACPI_TIMER_NONE = 0,
    ACPI_TIMER_PM_IO = 1,     // ACPI PM timer behind an I/O port
    ACPI_TIMER_PM_MEMORY = 2, // ACPI PM timer behind a memory address
    ACPI_TIMER_HPET = 3       // HPET register block (memory)
};

struct acpi_timer {
    enum acpi_timer_kind kind;
    uint64_t address; // I/O port or physical address
    uint32_t bits;    // counter width the timer guarantees: 24 or 32
};

// The ACPI PM timer (3.579545 MHz, ACPI 6.5 4.8.3.3) from the FADT; the HPET
// from its own table. Each returns 1 and fills *out, or 0 when the firmware
// describes none.
int acpi_pm_timer(const struct efi_system_table *st, struct acpi_timer *out);
int acpi_hpet(const struct efi_system_table *st, struct acpi_timer *out);

#endif
