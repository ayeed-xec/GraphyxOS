// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors
#ifndef LOADER_PCI_H
#define LOADER_PCI_H

#include <stdint.h>

#include "dtree.h"

/*
 * PCI host bridges (ADR-201). The firmware describes one differently on each
 * architecture: ACPI's MCFG and the PCI root bridge protocol on x86_64, a
 * flattened tree node on arm64. The kernel reads one node for both,
 * /pcie@<address>, whose properties are in the kernel's byte order:
 *
 *   compatible  "pci-host-ecam-generic"
 *   domain-id   u32, the segment
 *   bus-range   u32 {first, last}
 *   ecam        u64 {address of the first bus's configuration space, size}
 *   ranges      seven cells {space, PCI address, CPU address, size} for each
 *               window, addresses and sizes with the low cell first. space is
 *               the first cell of the Devicetree PCI bus binding. IOKit finds the
 *               addresses of the devices with it (IODTResolveAddressCell), so
 *               #address-cells is 3 and #size-cells is 2
 *   msi-map     u32 {requester id, phandle, device id, count}, when the
 *               firmware gives one
 */

#define PCI_SPACE_IO 0x01000000u
#define PCI_SPACE_MEM32 0x02000000u
#define PCI_SPACE_MEM64 0x03000000u
#define PCI_SPACE_MASK 0x03000000u
#define PCI_SPACE_PREFETCH 0x40000000u

#define PCI_MAX_WINDOWS 8u
#define PCI_RANGE_CELLS 7u
#define PCI_MAX_HOSTS 4u
// More than any root bridge's descriptors: a bus range and eight windows are 416 bytes.
#define PCI_RESOURCES_MAX 1024u

struct pci_range {
    uint32_t space;
    uint64_t pci;
    uint64_t cpu;
    uint64_t size;
};

struct pci_host {
    uint32_t segment;
    uint32_t bus_start, bus_end;
    uint64_t ecam, ecam_size;
    uint32_t window_count;
    struct pci_range windows[PCI_MAX_WINDOWS];
    uint32_t msi_map[4]; // {requester id, phandle, device id, count}; count 0: none
};

/* Appends a window; 0, or -1 when it is empty, wraps or there is no room. */
int pci_add_window(struct pci_host *host, uint32_t space, uint64_t pci, uint64_t cpu,
                   uint64_t size);

/*
 * Reads the ACPI resource descriptors EFI_PCI_ROOT_BRIDGE_IO_PROTOCOL's
 * Configuration() returns (UEFI 2.10, 14.2): the bus numbers and the windows.
 * They end with a tag, and `limit` bounds a list without one. Returns 0, or
 * -1 when the list is malformed or names no bus.
 */
int pci_from_resources(const uint8_t *list, uint32_t limit, struct pci_host *host);

/* Whether a memory window of the bridge has the address of the CPU. */
int pci_host_has(const struct pci_host *host, uint64_t cpu);

/* Adds the node of a host bridge under `parent`. Returns 0 or -1. */
int pci_host_node(struct device_tree *dt, int parent, const struct pci_host *host);

#endif
