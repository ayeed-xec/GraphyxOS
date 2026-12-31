// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors
#include "pci.h"

// ACPI 6.5, 6.4.3.5.1: a QWord address space descriptor, by byte offset.
#define QWORD_TAG 0x8au
#define QWORD_LENGTH 46u
#define QWORD_TYPE 3u
#define QWORD_FLAGS 5u
#define QWORD_GRANULARITY 6u
#define QWORD_MIN 14u
#define QWORD_TRANSLATION 30u
#define QWORD_SIZE 38u
#define END_TAG 0x79u
#define TYPE_MEMORY 0u
#define TYPE_IO 1u
#define TYPE_BUS 2u
#define MEMORY_PREFETCH 0x06u // cacheable, write combining, prefetchable

static uint64_t load_le(const uint8_t *p, uint32_t n)
{
    uint64_t value = 0;
    for (uint32_t i = 0; i < n; i++)
        value |= (uint64_t)p[i] << (8 * i);
    return value;
}

int pci_add_window(struct pci_host *host, uint32_t space, uint64_t pci, uint64_t cpu, uint64_t size)
{
    if (size == 0 || pci + (size - 1) < pci || cpu + (size - 1) < cpu ||
        host->window_count >= PCI_MAX_WINDOWS)
        return -1;
    host->windows[host->window_count++] = (struct pci_range){space, pci, cpu, size};
    return 0;
}

int pci_from_resources(const uint8_t *list, uint32_t limit, struct pci_host *host)
{
    int have_bus = 0;

    for (uint32_t at = 0; at < limit; at += QWORD_LENGTH) {
        const uint8_t *d = list + at;
        if (d[0] == END_TAG)
            return have_bus ? 0 : -1;
        if (d[0] != QWORD_TAG || limit - at < QWORD_LENGTH ||
            load_le(d + 1, 2) != QWORD_LENGTH - 3u)
            return -1;
        uint64_t base = load_le(d + QWORD_MIN, 8);
        uint64_t size = load_le(d + QWORD_SIZE, 8);
        // A PCI address is the CPU's plus the translation.
        uint64_t pci = base + load_le(d + QWORD_TRANSLATION, 8);
        if (size == 0) // the bridge has none of this kind
            continue;
        switch (d[QWORD_TYPE]) {
        case TYPE_BUS:
            if (base > 255 || size > 256 - base)
                return -1;
            host->bus_start = (uint32_t)base;
            host->bus_end = (uint32_t)(base + size - 1);
            have_bus = 1;
            break;
        case TYPE_IO:
            if (pci_add_window(host, PCI_SPACE_IO, pci, base, size) != 0)
                return -1;
            break;
        case TYPE_MEMORY: {
            uint32_t space =
                load_le(d + QWORD_GRANULARITY, 8) == 64 ? PCI_SPACE_MEM64 : PCI_SPACE_MEM32;
            if ((d[QWORD_FLAGS] & MEMORY_PREFETCH) == MEMORY_PREFETCH)
                space |= PCI_SPACE_PREFETCH;
            if (pci_add_window(host, space, pci, base, size) != 0)
                return -1;
            break;
        }
        default:
            return -1;
        }
    }
    return -1;
}

int pci_host_has(const struct pci_host *host, uint64_t cpu)
{
    for (uint32_t i = 0; i < host->window_count; i++) {
        const struct pci_range *window = &host->windows[i];

        if ((window->space & PCI_SPACE_MASK) != PCI_SPACE_IO && cpu >= window->cpu &&
            cpu - window->cpu < window->size)
            return 1;
    }
    return 0;
}

int pci_host_node(struct device_tree *dt, int parent, const struct pci_host *host)
{
    static const char digits[] = "0123456789abcdef";
    char name[DT_NODE_NAME_LENGTH] = "pcie@";
    uint32_t n = 5;
    int shift = 60;
    while (shift > 0 && (host->ecam >> shift) == 0)
        shift -= 4;
    for (; shift >= 0; shift -= 4)
        name[n++] = digits[(host->ecam >> shift) & 0xf];
    name[n] = '\0';

    int node = dt_node(dt, parent, name);
    if (node < 0)
        return -1;
    const uint32_t bus[2] = {host->bus_start, host->bus_end};
    const uint64_t ecam[2] = {host->ecam, host->ecam_size};
    uint32_t ranges[PCI_MAX_WINDOWS * PCI_RANGE_CELLS];
    for (uint32_t i = 0; i < host->window_count; i++) {
        const struct pci_range *window = &host->windows[i];
        const uint64_t values[3] = {window->pci, window->cpu, window->size};
        uint32_t *cells = &ranges[i * PCI_RANGE_CELLS];

        cells[0] = window->space;
        for (uint32_t v = 0; v < 3; v++) {
            cells[1 + 2 * v] = (uint32_t)values[v];
            cells[2 + 2 * v] = (uint32_t)(values[v] >> 32);
        }
    }
    int bad = dt_string(dt, node, "compatible", "pci-host-ecam-generic");
    bad |= dt_u32(dt, node, "domain-id", host->segment);
    bad |= dt_prop(dt, node, "bus-range", bus, sizeof(bus));
    bad |= dt_prop(dt, node, "ecam", ecam, sizeof(ecam));
    bad |= dt_u32(dt, node, "#address-cells", 3);
    bad |= dt_u32(dt, node, "#size-cells", 2);
    bad |= dt_prop(dt, node, "ranges", ranges, host->window_count * PCI_RANGE_CELLS * 4u);
    if (host->msi_map[3] != 0)
        bad |= dt_prop(dt, node, "msi-map", host->msi_map, sizeof(host->msi_map));
    return bad ? -1 : 0;
}
