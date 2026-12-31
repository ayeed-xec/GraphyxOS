// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors
//
// The PCI host bridge the x86_64 loader describes to the kernel, from the ACPI
// resource descriptors of a UEFI root bridge (Boot/loader/pci.c, ADR-201).
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "pci.h"
#include "util.h"

static int passed, failed;

static void check(int ok, const char *what)
{
    printf("%s: %s\n", ok ? "ok" : "FAIL", what);
    ok ? passed++ : failed++;
}

// What dtree.c takes from the loader's util.c, which holds x86_64 port code.
void fill_bytes(void *dst, uint8_t value, uint64_t size)
{
    memset(dst, value, size);
}

void copy_bytes(void *dst, const void *src, uint64_t size)
{
    memcpy(dst, src, size);
}

int streq(const char *a, const char *b)
{
    return strcmp(a, b) == 0;
}

static void put(uint8_t *p, uint64_t value, int n)
{
    for (int i = 0; i < n; i++)
        p[i] = (uint8_t)(value >> (8 * i));
}

static uint32_t qword(uint8_t *p, int type, int flags, int bits, uint64_t min, uint64_t size,
                      uint64_t translation)
{
    memset(p, 0, 46);
    p[0] = 0x8a;
    put(p + 1, 43, 2);
    p[3] = (uint8_t)type;
    p[5] = (uint8_t)flags;
    put(p + 6, (uint64_t)bits, 8);
    put(p + 14, min, 8);
    put(p + 22, min + size - 1, 8);
    put(p + 30, translation, 8);
    put(p + 38, size, 8);
    return 46;
}

static uint32_t end(uint8_t *p)
{
    p[0] = 0x79;
    p[1] = 0;
    return 2;
}

static int parse(const uint8_t *list, uint32_t size, struct pci_host *host)
{
    // An exact copy, so that the sanitizers see a read past the end.
    uint8_t *copy = malloc(size ? size : 1);
    memcpy(copy, list, size);
    memset(host, 0, sizeof(*host));
    int result = pci_from_resources(copy, size, host);
    free(copy);
    return result;
}

int main(void)
{
    uint8_t list[1024];
    struct pci_host host;
    uint32_t n = 0;

    n += qword(list + n, 1, 0, 0, 0x6000, 0xa000, 0);
    n += qword(list + n, 0, 0, 32, 0xc0000000, 0x1200000, 0);
    n += qword(list + n, 0, 6, 64, 0x380000000000ull, 0x100000000ull, 0);
    n += qword(list + n, 0, 6, 32, 0, 0, 0);
    n += qword(list + n, 2, 0, 0, 0, 256, 0);
    n += end(list + n);
    check(parse(list, n, &host) == 0 && host.window_count == 3,
          "three windows, an empty one left out");
    check(host.bus_start == 0 && host.bus_end == 255, "buses 0 to 255");
    check(host.windows[0].space == PCI_SPACE_IO && host.windows[0].cpu == 0x6000 &&
              host.windows[0].size == 0xa000,
          "the I/O window");
    check(host.windows[1].space == PCI_SPACE_MEM32 && host.windows[1].cpu == 0xc0000000,
          "the 32-bit memory window");
    check(host.windows[2].space == (PCI_SPACE_MEM64 | PCI_SPACE_PREFETCH) &&
              host.windows[2].size == 0x100000000ull,
          "the prefetchable 64-bit window");

    int short_ok = 1;
    for (uint32_t cut = 0; cut < n - 2; cut++)
        short_ok &= parse(list, cut, &host) != 0;
    check(short_ok, "a list without its end is refused at every length");

    n = qword(list, 0, 0, 32, 0x10000000, 0x1000000, 0x30000000);
    n += qword(list + n, 2, 0, 0, 0x80, 0x10, 0);
    n += end(list + n);
    check(parse(list, n, &host) == 0 && host.windows[0].cpu == 0x10000000 &&
              host.windows[0].pci == 0x40000000 && host.bus_start == 0x80 && host.bus_end == 0x8f,
          "a translated window and a bridge that starts at bus 0x80");

    n = qword(list, 0, 0, 32, 0x10000000, 0x1000000, 0);
    n += end(list + n);
    check(parse(list, n, &host) != 0, "a bridge without a bus is refused");
    n = qword(list, 2, 0, 0, 0xf0, 0x11, 0);
    n += end(list + n);
    check(parse(list, n, &host) != 0, "buses past 255 are refused");
    n = qword(list, 2, 0, 0, 0, 256, 0);
    n += qword(list + n, 0, 0, 64, UINT64_MAX - 0xfff, 0x2000, 0);
    n += end(list + n);
    check(parse(list, n, &host) != 0, "a window that wraps is refused");
    n = qword(list, 2, 0, 0, 0, 256, 0);
    for (int i = 0; i < 9; i++)
        n += qword(list + n, 0, 0, 32, 0x10000000ull * (unsigned)(i + 1), 0x1000, 0);
    n += end(list + n);
    check(parse(list, n, &host) != 0, "a ninth window is refused, not dropped");
    n = qword(list, 2, 0, 0, 0, 256, 0);
    list[1] = 42;
    n += end(list + n);
    check(parse(list, n, &host) != 0, "a descriptor of another length is refused");

    // Damage: whatever the bytes, no read outside the list.
    uint32_t seed = 1;
    for (int round = 0; round < 200000; round++) {
        n = qword(list, 2, 0, 0, 0, 256, 0);
        n += qword(list + n, 0, 6, 64, 0xc0000000, 0x1000000, 0);
        n += end(list + n);
        for (int k = 0; k < 3; k++) {
            seed = seed * 1664525u + 1013904223u;
            list[(seed >> 8) % n] = (uint8_t)(seed >> 24);
        }
        if (parse(list, n, &host) == 0 &&
            (host.window_count > PCI_MAX_WINDOWS || host.bus_end > 255))
            failed++;
    }
    check(failed == 0, "200000 damaged lists stay within bounds");

    static uint64_t storage[4096];
    struct device_tree dt;
    dt_init(&dt, storage, sizeof(storage), 8);
    int root = dt_root(&dt, "/");
    memset(&host, 0, sizeof(host));
    host.ecam = 0xe0000000;
    host.ecam_size = 0x10000000;
    host.bus_end = 255;
    pci_add_window(&host, PCI_SPACE_MEM32, 0xc0000000, 0xc0000000, 0x1000);
    check(pci_host_node(&dt, root, &host) == 0, "the node is added");
    pci_add_window(&host, PCI_SPACE_IO, 0, 0x3eff0000, 0x10000);
    check(pci_host_has(&host, 0xc0000000) && pci_host_has(&host, 0xc0000fff),
          "an address in a memory window is the bridge's");
    check(!pci_host_has(&host, 0xbfffffff) && !pci_host_has(&host, 0xc0001000) &&
              !pci_host_has(&host, 0x3eff0000),
          "one beside it, or in an I/O window, is not");
    uint32_t size = dt_size(&dt);
    uint8_t *tree = malloc(size);
    int named = 0;
    dt_build(&dt, tree, size);
    for (uint32_t i = 0; i + 14 <= size; i++)
        named |= memcmp(tree + i, "pcie@e0000000", 14) == 0;
    check(named, "its name is its address");
    free(tree);

    printf("pci-host tests: %d passed, %d failed\n", passed, failed);
    return failed == 0 ? 0 : 1;
}
