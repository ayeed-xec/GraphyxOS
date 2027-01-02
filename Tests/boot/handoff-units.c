// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors
//
// Host-side tests for the parts of the x86_64 hand-off that are arithmetic
// and bookkeeping (Docs/BootArgs.md): where the kernel can be placed, how the
// arena is laid out, which virtual addresses the firmware's runtime regions
// get and how the firmware is told, what the two frequencies and their error
// bounds are for a given pair of observations, how a seed is put together,
// and the device tree builder. The smokes prove the same code against a real
// firmware; these cases are the ones a real firmware does not produce.
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "dtree.h"
#include "placement.h"
#include "rng.h"
#include "runtime.h"
#include "slide.h"
#include "tsc.h"
#include "util.h"

// The loader's own freestanding helpers (Boot/loader/util.c), which also
// drive the serial port and so cannot be linked into a host program.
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

uint64_t string_length(const char *s)
{
    return strlen(s);
}

static int failures;
static int checks;

static void check(const char *name, int ok)
{
    checks++;
    if (!ok) {
        printf("handoff-units: %s: FAIL\n", name);
        failures++;
    }
}

// Firmware descriptors are longer than the structure the loader knows.
#define DESC_SIZE 48u
#define MAX_DESC 16u
static uint8_t map_bytes[MAX_DESC * DESC_SIZE];
static struct firmware_memory_map map;

static void map_reset(void)
{
    memset(map_bytes, 0xa5, sizeof(map_bytes));
    memset(&map, 0, sizeof(map));
    map.buf = (struct efi_memory_descriptor *)(void *)map_bytes;
    map.capacity = sizeof(map_bytes);
    map.descriptor_size = DESC_SIZE;
    map.descriptor_version = EFI_MEMORY_DESCRIPTOR_VERSION;
}

static void map_add(uint32_t type, uint64_t start, uint64_t pages, uint64_t attribute)
{
    struct efi_memory_descriptor *d = memory_map_at(&map, memory_map_count(&map));
    d->type = type;
    d->pad = 0;
    d->physical_start = start;
    d->virtual_start = 0x1111;
    d->number_of_pages = pages;
    d->attribute = attribute;
    map.size += DESC_SIZE;
}

// The shape OVMF gives a q35 machine that offers S3 (W2d notes): free memory
// from 1 MB, ACPI NVS at 8 MB, boot-services data from 9 MB.
static void map_ovmf(uint32_t type_at_8m)
{
    map_reset();
    map_add(EfiConventionalMemory, 0x0, 0xa0, 0xf);
    map_add(EfiConventionalMemory, 0x100000, 0x700, 0xf);
    map_add(type_at_8m, 0x800000, 0x100, 0xf);
    map_add(EfiBootServicesData, 0x900000, 0xe80, 0xf);
    map_add(EfiConventionalMemory, 0x1780000, 0x10000, 0xf);
    map_add(EfiRuntimeServicesData, 0x7f00e000, 0xc1, EFI_MEMORY_RUNTIME | 0xf);
    map_add(EfiRuntimeServicesCode, 0x7f9ed000, 0x100, EFI_MEMORY_RUNTIME | 0xf);
    map_add(EfiMemoryMappedIO, 0xffc00000, 0x400, EFI_MEMORY_RUNTIME | 1);
}

static void test_placement(void)
{
    struct kernel_placement p;

    map_ovmf(EfiACPIMemoryNVS);
    placement_check(&map, 0x100000, 0x800000, &p);
    check("placement: free range",
          p.kind == PLACEMENT_FREE && p.free_pages == 0x700 && p.reclaim_pages == 0);
    placement_check(&map, 0x100000, 0x801000, &p);
    check("placement: ACPI NVS blocks", p.kind == PLACEMENT_BLOCKED && p.blocked_at == 0x800000 &&
                                            p.blocked_type == EfiACPIMemoryNVS);
    placement_check(&map, 0x900000, 0x1800000, &p);
    check("placement: boot-services data is reclaimed",
          p.kind == PLACEMENT_RECLAIM && p.reclaim_pages == 0xe80 && p.free_pages == 0x80);

    map_ovmf(EfiBootServicesData);
    placement_check(&map, 0x100000, 0x2000000, &p);
    check("placement: whole kernel range without S3", p.kind == PLACEMENT_RECLAIM &&
                                                          p.free_pages == 0x700 + 0x880 &&
                                                          p.reclaim_pages == 0x100 + 0xe80);
    placement_check(&map, 0xa0000, 0x200000, &p);
    check("placement: a hole in the map blocks", p.kind == PLACEMENT_BLOCKED &&
                                                     p.blocked_at == 0xa0000 &&
                                                     p.blocked_type == PLACEMENT_NO_DESCRIPTOR);
    placement_check(&map, 0x7f00e000, 0x7f010000, &p);
    check("placement: runtime memory blocks", p.kind == PLACEMENT_BLOCKED &&
                                                  p.blocked_at == 0x7f00e000 &&
                                                  p.blocked_type == EfiRuntimeServicesData);

    // Loader memory that carries the runtime attribute is the firmware's.
    map_reset();
    map_add(EfiLoaderData, 0x100000, 0x10, EFI_MEMORY_RUNTIME | 0xf);
    placement_check(&map, 0x100000, 0x110000, &p);
    check("placement: the runtime attribute blocks any type", p.kind == PLACEMENT_BLOCKED);
    map_reset();
    map_add(EfiLoaderCode, 0x100000, 0x8, 0xf);
    map_add(EfiLoaderData, 0x108000, 0x8, 0xf);
    map_add(EfiBootServicesCode, 0x110000, 0x10, 0xf);
    placement_check(&map, 0x100000, 0x120000, &p);
    check("placement: loader and boot-services code are reclaimed",
          p.kind == PLACEMENT_RECLAIM && p.reclaim_pages == 0x20);
    placement_check(&map, 0x100000, 0x100000, &p);
    check("placement: an empty range is free", p.kind == PLACEMENT_FREE && p.free_pages == 0);
}

static void test_arena(void)
{
    struct boot_arena a;
    int ok = arena_layout(0x211234, 0xd10, 0x1800, 0, 0, 0x785, &a) == 0;
    check("arena: layout",
          ok && a.base == 0x212000 && a.boot_args == 0x212000 && a.device_tree == 0x213000 &&
              a.device_tree_pages == 1 && a.memory_map == 0x214000 && a.memory_map_pages == 2 &&
              a.runtime == 0x216000 && a.runtime_pages == 0x785 && a.ramdisk == 0x99b000 &&
              a.ramdisk_pages == 0 && a.trust_cache == 0x99b000 && a.trust_cache_pages == 0 &&
              a.end == 0x99b000 && a.content_pages == 4);
    ok = arena_layout(0x212000, 0x1001, 0x1000, 0x2345, 0, 0, &a) == 0;
    check("arena: sized from content, no window",
          ok && a.base == 0x212000 && a.device_tree_pages == 2 && a.memory_map == 0x215000 &&
              a.memory_map_pages == 1 && a.runtime == 0x216000 && a.ramdisk == 0x216000 &&
              a.ramdisk_pages == 3 && a.end == 0x219000 && a.content_pages == 7);
    ok = arena_layout(0x212000, 0x1000, 0x1000, 0x1108, 0xc8, 0x10, &a) == 0;
    check("arena: the window, then the RAM disk, then the trust cache",
          ok && a.runtime == 0x215000 && a.ramdisk == 0x225000 && a.ramdisk_pages == 2 &&
              a.trust_cache == 0x227000 && a.trust_cache_pages == 1 && a.end == 0x228000 &&
              a.content_pages == 6);
    // BOOT-TRUST.md section 14: the window's place does not depend on the
    // size of the RAM disk.
    struct boot_arena big;
    ok = arena_layout(0x212000, 0x1000, 0x1000, 0x1108, 0xc8, 0x10, &a) == 0 &&
         arena_layout(0x212000, 0x1000, 0x1000, 0x60000000, 0xc8, 0x10, &big) == 0;
    check("arena: a large RAM disk leaves the window where it was",
          ok && big.runtime == a.runtime && big.runtime_pages == a.runtime_pages &&
              big.ramdisk == a.ramdisk && big.end > 0x60000000);
    check("arena: ends exactly at 4 GB",
          arena_layout(0xfffff000ull - 0x3000, 0x1000, 0x1000, 0, 0, 1, &a) == 0 &&
              a.end == 0x100000000ull);
    check("arena: past 4 GB refused",
          arena_layout(0xfffff000ull - 0x3000, 0x1000, 0x1000, 0, 0, 2, &a) != 0 &&
              arena_layout(0xfffff000ull - 0x3000, 0x1000, 0x1000, 0, 1, 1, &a) != 0);
    check("arena: absurd sizes refused",
          arena_layout(0x200000, UINT64_MAX, 0x1000, 0, 0, 0, &a) != 0 &&
              arena_layout(0x200000, 0x1000, UINT64_MAX, 0, 0, 0, &a) != 0 &&
              arena_layout(0x200000, 0x1000, 0x1000, UINT64_MAX, 0, 0, &a) != 0 &&
              arena_layout(0x200000, 0x1000, 0x1000, 0, UINT64_MAX, 0, &a) != 0 &&
              arena_layout(0x200000, 0x1000, 0x1000, 0, 0, UINT64_MAX, &a) != 0 &&
              arena_layout(UINT64_MAX, 0x1000, 0x1000, 0, 0, 0, &a) != 0);
    ok = arena_layout_aligned(0x211234, 0xd10, 0x1800, 0x5000, 0x4000, 0, 0, &a) == 0;
    check("arena: ramdisk in whole 16 KiB pages",
          ok && a.memory_map == 0x214000 && a.memory_map_pages == 2 && a.runtime == 0x216000 &&
              a.ramdisk == 0x218000 && a.ramdisk_pages == 8 && a.end == 0x220000 &&
              a.content_pages == 14);
    ok = arena_layout_aligned(0x212000, 0x1001, 0x1000, 0x2345, 0x1000, 0, 0, &a) == 0;
    check("arena: 4 KiB alignment is the plain layout",
          ok && a.ramdisk == 0x216000 && a.ramdisk_pages == 3 && a.end == 0x219000);
    check("arena: unusable ramdisk alignments refused",
          arena_layout_aligned(0x200000, 0x1000, 0x1000, 0, 0x800, 0, 0, &a) != 0 &&
              arena_layout_aligned(0x200000, 0x1000, 0x1000, 0, 0x3000, 0, 0, &a) != 0 &&
              arena_layout_aligned(0x200000, 0x1000, 0x1000, 0, UINT64_MAX, 0, 0, &a) != 0);
    ok = arena_layout_aligned(0x211234, 0xd10, 0x1800, 0x5000, 0x4000, 0xc8, 0, &a) == 0;
    check("arena: the trust cache follows a 16 KiB-page RAM disk",
          ok && a.ramdisk == 0x218000 && a.ramdisk_pages == 8 && a.trust_cache == 0x220000 &&
              a.trust_cache_pages == 1 && a.runtime == 0x216000 && a.end == 0x221000 &&
              a.content_pages == 15);
}

static void test_static_map(void)
{
    const uint64_t base = STATIC_MAP_BASE;
    uint64_t pa = 1;
    check("static map: an address is its offset from the base",
          static_map_physical(base + 0x219000, 0x1000, &pa) == 0 && pa == 0x219000);
    check("static map: the first byte", static_map_physical(base, 1, &pa) == 0 && pa == 0);
    check("static map: a range may end at the limit",
          static_map_physical(base + STATIC_MAP_BYTES - 0x1000, 0x1000, &pa) == 0 &&
              pa == STATIC_MAP_BYTES - 0x1000);
    pa = 7;
    check("static map: a range past the limit is outside",
          static_map_physical(base + STATIC_MAP_BYTES - 0x1000, 0x1001, &pa) != 0 && pa == 7);
    check("static map: 1 GiB is outside", static_map_physical(base + 0x40000000, 1, &pa) != 0);
    check("static map: an address below the base is outside",
          static_map_physical(0x219000, 0x1000, &pa) != 0 &&
              static_map_physical(base - 1, 1, &pa) != 0);
    check("static map: a size that wraps is outside",
          static_map_physical(base + 0x1000, UINT64_MAX, &pa) != 0 &&
              static_map_physical(UINT64_MAX, 2, &pa) != 0);
}

// SetVirtualAddressMap as a firmware sees it: the arguments, in the order the
// specification gives them.
static struct {
    int calls;
    efi_uintn size;
    efi_uintn descriptor_size;
    uint32_t version;
    struct efi_memory_descriptor *buf;
    efi_status result;
} svam;

static efi_status EFIAPI fake_svam(efi_uintn size, efi_uintn descriptor_size, uint32_t version,
                                   struct efi_memory_descriptor *buf)
{
    svam.calls++;
    svam.size = size;
    svam.descriptor_size = descriptor_size;
    svam.version = version;
    svam.buf = buf;
    return svam.result;
}

#define KERNEL_BASE 0xffffff8000000000ull

static void test_runtime(void)
{
    map_ovmf(EfiBootServicesData);
    check("runtime: pages counted by attribute", count_runtime_pages(&map) == 0xc1 + 0x100 + 0x400);

    struct runtime_window w = {0x234000, 0xc1 + 0x100 + 0x400, KERNEL_BASE + 0x234000, 0, 0};
    int ok = runtime_assign(&map, &w) == 0;
    const struct efi_memory_descriptor *data = memory_map_at(&map, 5);
    const struct efi_memory_descriptor *code = memory_map_at(&map, 6);
    const struct efi_memory_descriptor *mmio = memory_map_at(&map, 7);
    check("runtime: regions packed into the window in map order",
          ok && w.regions == 3 && w.used == 0x5c1 &&
              data->virtual_start == KERNEL_BASE + 0x234000 &&
              code->virtual_start == KERNEL_BASE + 0x234000 + 0xc1 * 0x1000ull &&
              mmio->virtual_start == KERNEL_BASE + 0x234000 + 0x1c1 * 0x1000ull);
    int boot_zero = 1;
    for (efi_uintn i = 0; i < 5; i++)
        boot_zero = boot_zero && memory_map_at(&map, i)->virtual_start == 0;
    check("runtime: other memory gets no virtual address", boot_zero);
    check("runtime: a table's new address",
          runtime_virtual(&map, 0x7f9ee018) == code->virtual_start + 0x1018 &&
              runtime_virtual(&map, 0xffffffff) == mmio->virtual_start + 0x3fffff);
    check("runtime: an address outside every runtime region has none",
          runtime_virtual(&map, 0x900000) == 0 && runtime_virtual(&map, 0x7f9ed000 - 1) == 0 &&
              runtime_virtual(&map, 0x100000000ull) == 0);

    struct efi_runtime_services rt;
    memset(&rt, 0, sizeof(rt));
    rt.set_virtual_address_map = fake_svam;
    memset(&svam, 0, sizeof(svam));
    svam.result = EFI_SUCCESS;
    check("runtime: SetVirtualAddressMap argument order",
          apply_virtual_address_map(&rt, &map) == EFI_SUCCESS && svam.calls == 1 &&
              svam.size == 8 * DESC_SIZE && svam.descriptor_size == DESC_SIZE &&
              svam.version == EFI_MEMORY_DESCRIPTOR_VERSION && svam.buf == map.buf);
    svam.result = EFI_UNSUPPORTED;
    check("runtime: the firmware's refusal is reported",
          apply_virtual_address_map(&rt, &map) == EFI_UNSUPPORTED);
    svam.calls = 0;
    rt.set_virtual_address_map = 0;
    check("runtime: no service, no call",
          apply_virtual_address_map(&rt, &map) == EFI_INVALID_PARAMETER &&
              apply_virtual_address_map(0, &map) == EFI_INVALID_PARAMETER && svam.calls == 0);

    // A window one page short changes nothing.
    map_ovmf(EfiBootServicesData);
    struct runtime_window small = {0x234000, 0x5c0, KERNEL_BASE + 0x234000, 0, 0};
    check("runtime: window too small refused, map untouched",
          runtime_assign(&map, &small) != 0 && memory_map_at(&map, 5)->virtual_start == 0x1111 &&
              memory_map_at(&map, 0)->virtual_start == 0x1111);
    struct runtime_window odd = {0x234000, 0x1000, KERNEL_BASE + 0x234800, 0, 0};
    check("runtime: unaligned window refused", runtime_assign(&map, &odd) != 0);
    struct runtime_window wrap = {0x234000, 0x1000, 0xfffffffffffff000ull, 0, 0};
    check("runtime: window that wraps refused", runtime_assign(&map, &wrap) != 0);

    map_reset();
    map_add(EfiConventionalMemory, 0x100000, 0x100, 0xf);
    struct runtime_window none = {0x234000, 0, KERNEL_BASE + 0x234000, 7, 7};
    check("runtime: a firmware without runtime regions", count_runtime_pages(&map) == 0 &&
                                                             runtime_assign(&map, &none) == 0 &&
                                                             none.used == 0 && none.regions == 0);
}

// A memory attributes table with descriptors as long as the map's.
static uint8_t mat_bytes[16 + 12 * DESC_SIZE];

static struct efi_memory_attributes_table *mat_reset(void)
{
    struct efi_memory_attributes_table *t = (void *)mat_bytes;
    memset(mat_bytes, 0x5a, sizeof(mat_bytes));
    t->version = 1;
    t->number_of_entries = 0;
    t->descriptor_size = DESC_SIZE;
    t->flags = 0;
    return t;
}

static void mat_add(uint32_t type, uint64_t start, uint64_t pages, uint64_t attribute)
{
    struct efi_memory_attributes_table *t = (void *)mat_bytes;
    struct efi_memory_descriptor *d =
        (void *)(mat_bytes + 16 + (size_t)t->number_of_entries * DESC_SIZE);
    d->type = type;
    d->pad = 0;
    d->physical_start = start;
    d->virtual_start = 0;
    d->number_of_pages = pages;
    d->attribute = attribute;
    t->number_of_entries++;
}

// Two runtime images in the firmware's one code region, as edk2 reports
// them: headers and data not executed, text read-only.
static struct efi_memory_attributes_table *mat_ovmf(void)
{
    struct efi_memory_attributes_table *t = mat_reset();
    const uint64_t rt = EFI_MEMORY_RUNTIME;
    mat_add(EfiRuntimeServicesData, 0x7f00e000, 0xc1, rt | EFI_MEMORY_XP);
    mat_add(EfiRuntimeServicesCode, 0x7f9ed000, 0x1, rt | EFI_MEMORY_XP);
    mat_add(EfiRuntimeServicesCode, 0x7f9ee000, 0x20, rt | EFI_MEMORY_RO);
    mat_add(EfiRuntimeServicesCode, 0x7fa0e000, 0x8, rt | EFI_MEMORY_XP);
    mat_add(EfiRuntimeServicesCode, 0x7fa16000, 0x1, rt | EFI_MEMORY_XP);
    mat_add(EfiRuntimeServicesCode, 0x7fa17000, 0x30, rt | EFI_MEMORY_RO);
    mat_add(EfiRuntimeServicesCode, 0x7fa47000, 0xa6, rt | EFI_MEMORY_XP);
    return t;
}

static int desc_is(efi_uintn index, uint32_t type, uint64_t start, uint64_t pages, uint64_t virt)
{
    const struct efi_memory_descriptor *d = memory_map_at(&map, index);
    return d->type == type && d->physical_start == start && d->number_of_pages == pages &&
           d->virtual_start == virt;
}

static void test_runtime_split(void)
{
    struct efi_memory_attributes_table *t = mat_ovmf();
    struct runtime_window w = {0x234000, 0xc1 + 0x100 + 0x400, KERNEL_BASE + 0x234000, 0, 0};
    uint64_t code = 7, data = 7;
    uint8_t before[sizeof(map_bytes)];
    const uint64_t v = KERNEL_BASE + 0x234000 + 0xc1 * 0x1000ull;

    map_ovmf(EfiBootServicesData);
    runtime_assign(&map, &w);
    check("split: code and data of the runtime images come apart",
          runtime_split(&map, t, &code, &data) == RUNTIME_SPLIT_OK &&
              memory_map_count(&map) == 12 &&
              desc_is(5, EfiRuntimeServicesData, 0x7f00e000, 0xc1, KERNEL_BASE + 0x234000) &&
              desc_is(6, EfiRuntimeServicesData, 0x7f9ed000, 0x1, v) &&
              desc_is(7, EfiRuntimeServicesCode, 0x7f9ee000, 0x20, v + 0x1000) &&
              desc_is(8, EfiRuntimeServicesData, 0x7fa0e000, 0x9, v + 0x21000) &&
              desc_is(9, EfiRuntimeServicesCode, 0x7fa17000, 0x30, v + 0x2a000) &&
              desc_is(10, EfiRuntimeServicesData, 0x7fa47000, 0xa6, v + 0x5a000) &&
              desc_is(11, EfiMemoryMappedIO, 0xffc00000, 0x400, v + 0x100000));
    check("split: the pages of each kind are counted", code == 0x50 && data == 0xb0);
    int kept = 1;
    for (efi_uintn i = 6; i <= 10; i++) {
        const struct efi_memory_descriptor *d = memory_map_at(&map, i);
        kept &= d->attribute == (EFI_MEMORY_RUNTIME | 0xf) && ((const uint8_t *)d)[47] == 0xa5;
    }
    check("split: every piece keeps the descriptor's attribute and the firmware's extra bytes",
          kept && count_runtime_pages(&map) == 0xc1 + 0x100 + 0x400);
    check("split: a table's address is the same before and after",
          runtime_virtual(&map, 0x7f9ee018) == v + 0x1018 &&
              runtime_virtual(&map, 0x7fa47000) == v + 0x5a000);
    check("split: a second pass changes nothing",
          runtime_split(&map, t, &code, &data) == RUNTIME_SPLIT_OK && memory_map_count(&map) == 12);

#define REFUSED(result, what)                                                                      \
    do {                                                                                           \
        memcpy(before, map_bytes, sizeof(before));                                                 \
        efi_uintn size_before = map.size;                                                          \
        check(what, runtime_split(&map, t, &code, &data) == (result) &&                            \
                        memcmp(before, map_bytes, sizeof(before)) == 0 &&                          \
                        map.size == size_before && code == 0 && data == 0);                        \
    } while (0)

    map_ovmf(EfiBootServicesData);
    runtime_assign(&map, &w);
    t = 0;
    REFUSED(RUNTIME_SPLIT_NO_TABLE, "split: no table, no split, map untouched");
    // What the table leaves open is written, not executed: the unused part
    // of edk2's code region comes that way.
    t = mat_ovmf();
    ((struct efi_memory_descriptor *)(void *)(mat_bytes + 16 + 2 * DESC_SIZE))->attribute =
        EFI_MEMORY_RUNTIME;
    check("split: a page the table leaves open is data",
          runtime_split(&map, t, &code, &data) == RUNTIME_SPLIT_OK &&
              memory_map_count(&map) == 10 &&
              desc_is(6, EfiRuntimeServicesData, 0x7f9ed000, 0x2a, v) &&
              desc_is(7, EfiRuntimeServicesCode, 0x7fa17000, 0x30, v + 0x2a000) && code == 0x30);
    ((struct efi_memory_descriptor *)(void *)(mat_bytes + 16 + 5 * DESC_SIZE))->attribute =
        EFI_MEMORY_RUNTIME | EFI_MEMORY_RO | EFI_MEMORY_XP;
    map_ovmf(EfiBootServicesData);
    runtime_assign(&map, &w);
    check("split: read-only and not executed is data too",
          runtime_split(&map, t, &code, &data) == RUNTIME_SPLIT_OK && memory_map_count(&map) == 8 &&
              desc_is(6, EfiRuntimeServicesData, 0x7f9ed000, 0x100, v) && code == 0 &&
              data == 0x100);
    map_ovmf(EfiBootServicesData);
    runtime_assign(&map, &w);
    t = mat_ovmf();
    t->number_of_entries = 6;
    REFUSED(RUNTIME_SPLIT_UNCOVERED, "split: the end of a code region not in the table");
    t = mat_reset();
    mat_add(EfiRuntimeServicesCode, 0x7f9ee000, 0xff, EFI_MEMORY_RUNTIME | EFI_MEMORY_RO);
    REFUSED(RUNTIME_SPLIT_UNCOVERED, "split: the first page of a code region not in the table");
    t = mat_ovmf();
    ((struct efi_memory_descriptor *)(void *)(mat_bytes + 16 + 4 * DESC_SIZE))->physical_start =
        0x7fa20000;
    REFUSED(RUNTIME_SPLIT_MALFORMED, "split: two entries for one page");
    t = mat_ovmf();
    t->number_of_entries = 0;
    REFUSED(RUNTIME_SPLIT_MALFORMED, "split: an empty table");
    t->number_of_entries = 0xffffffffu;
    REFUSED(RUNTIME_SPLIT_MALFORMED, "split: a table of 2^32-1 entries is not walked");
    t = mat_ovmf();
    t->descriptor_size = 8;
    REFUSED(RUNTIME_SPLIT_MALFORMED, "split: descriptors shorter than a descriptor");
    t->descriptor_size = 0xfffffff0u;
    REFUSED(RUNTIME_SPLIT_MALFORMED, "split: descriptors of 4 GiB");
    t = mat_ovmf();
    ((struct efi_memory_descriptor *)(void *)(mat_bytes + 16 + 2 * DESC_SIZE))->physical_start =
        0x7f9ee800;
    REFUSED(RUNTIME_SPLIT_MALFORMED, "split: an entry that is not whole pages");
    t = mat_ovmf();
    ((struct efi_memory_descriptor *)(void *)(mat_bytes + 16 + 6 * DESC_SIZE))->number_of_pages =
        0xfffffffffffff000ull;
    REFUSED(RUNTIME_SPLIT_MALFORMED, "split: an entry whose end wraps");
    t = mat_ovmf();
    ((struct efi_memory_descriptor *)(void *)(mat_bytes + 16 + 2 * DESC_SIZE))->number_of_pages = 0;
    REFUSED(RUNTIME_SPLIT_MALFORMED, "split: an entry of no pages");
    t = mat_ovmf();
    map.capacity = map.size + 3 * DESC_SIZE;
    REFUSED(RUNTIME_SPLIT_NO_ROOM, "split: a buffer one descriptor short");
    map.capacity = map.size + 4 * DESC_SIZE;
    check("split: a buffer that just holds the pieces",
          runtime_split(&map, t, &code, &data) == RUNTIME_SPLIT_OK && memory_map_count(&map) == 12);
#undef REFUSED

    // A region the table calls all code stays one descriptor.
    map_ovmf(EfiBootServicesData);
    runtime_assign(&map, &w);
    t = mat_reset();
    mat_add(EfiRuntimeServicesCode, 0x7f9ed000, 0x80, EFI_MEMORY_RUNTIME | EFI_MEMORY_RO);
    mat_add(EfiRuntimeServicesCode, 0x7fa6d000, 0x80, EFI_MEMORY_RUNTIME | EFI_MEMORY_RO);
    check("split: entries of one kind that touch are one piece",
          runtime_split(&map, t, &code, &data) == RUNTIME_SPLIT_OK && memory_map_count(&map) == 8 &&
              desc_is(6, EfiRuntimeServicesCode, 0x7f9ed000, 0x100, v) && code == 0x100 &&
              data == 0);

    t = mat_ovmf();
    check("split: the table's entries for the log",
          runtime_attributes_entry(t, 0)->physical_start == 0x7f00e000 &&
              runtime_attributes_entry(t, 6)->number_of_pages == 0xa6 &&
              runtime_attributes_entry(t, 7) == 0 && runtime_attributes_entry(0, 0) == 0);
    t->descriptor_size = 8;
    check("split: no entries of a table that does not read", runtime_attributes_entry(t, 0) == 0);

    // The table's address among the configuration tables.
    struct efi_configuration_table tables[3];
    memset(tables, 0x11, sizeof(tables));
    check("split: a firmware without the table", runtime_attributes(tables, 3) == 0 &&
                                                     runtime_attributes(0, 3) == 0 &&
                                                     runtime_attributes(tables, 0) == 0);
    memcpy(tables[2].guid, efi_memory_attributes_guid, 16);
    tables[2].table = mat_bytes;
    check("split: the table is found by its GUID",
          runtime_attributes(tables, 3) == (void *)mat_bytes);

    // The system table without runtime services still passes the kernel's check.
    struct efi_system_table st;
    memset(&st, 0x33, sizeof(st));
    st.hdr.header_size = sizeof(st);
    runtime_withhold(&st);
    uint32_t crc = st.hdr.crc32;
    st.hdr.crc32 = 0;
    check("split: a withheld system table has no runtime services and a right checksum",
          st.runtime_services == 0 && crc == efi_crc32(&st, sizeof(st)) &&
              efi_crc32("123456789", 9) == 0xcbf43926u);
}

static void test_tsc(void)
{
    struct tsc_result r;
    // 2.5 GHz TSC, PM timer at 3579545 Hz, a 50 ms window: 178977 counts
    // (rounded down) and 125 000 000 TSC ticks. Brackets of 2000 ticks.
    struct tsc_sample a = {1000000, 0xfffff0, 1002000, 0xffffffffu, 1004000};
    struct tsc_sample b = {126000000, (0xfffff0 + 178977) & 0xffffff, 126002000,
                           0xffffffffu - 50000000u, 126004000};
    int ok = tsc_compute(&a, &b, 3579545, 0xffffff, 0, 1, &r) == 0;
    // 125e6 * 3579545 / 178977 = 2 500 003 492: the count was rounded down.
    check("tsc: frequency from the PM timer across its 24-bit wrap",
          ok && r.tsc_hz == 2500003492ull && r.reference_ticks == 178977);
    // Half of each bracket (2000 ticks) over 125e6, plus two counts in 178977.
    check("tsc: error bound is bracket plus quantisation", ok && r.tsc_error_ppm == 16 + 12);
    check("tsc: the true frequency lies inside the bound",
          ok && 2500000000ull >= r.tsc_hz - r.tsc_hz / 1000000 * r.tsc_error_ppm &&
              2500000000ull <= r.tsc_hz + r.tsc_hz / 1000000 * r.tsc_error_ppm);
    // 50e6 APIC counts in 125e6 TSC ticks at the measured rate.
    check("tsc: bus frequency from the APIC count", ok && r.bus_hz == 1000001396ull &&
                                                        r.bus_error_ppm >= r.tsc_error_ppm &&
                                                        r.bus_error_ppm <= r.tsc_error_ppm + 17);

    ok = tsc_compute(&a, &b, 3579545, 0xffffff, 0, 0, &r) == 0;
    check("tsc: no APIC, no bus frequency", ok && r.bus_hz == 0 && r.bus_error_ppm == 0);

    ok = tsc_compute(&a, &b, 0, 0, 2400000000ull, 1, &r) == 0;
    check("tsc: a stated frequency is taken as is",
          ok && r.tsc_hz == 2400000000ull && r.tsc_error_ppm == 0 && r.bus_hz == 960000000ull);
    check("tsc: nothing to go by is refused", tsc_compute(&a, &b, 0, 0, 0, 1, &r) != 0);

    struct tsc_sample stuck = b;
    stuck.reference = a.reference;
    check("tsc: a reference that stood still is refused",
          tsc_compute(&a, &stuck, 3579545, 0xffffff, 0, 1, &r) != 0);
    stuck = b;
    stuck.lapic = a.lapic;
    check("tsc: an APIC count that stood still is refused",
          tsc_compute(&a, &stuck, 3579545, 0xffffff, 0, 1, &r) != 0);
    check("tsc: a window that runs backwards is refused",
          tsc_compute(&b, &a, 3579545, 0xffffff, 0, 0, &r) != 0);
    struct tsc_sample torn = a;
    torn.tsc_b = torn.tsc_a - 1;
    check("tsc: a bracket that runs backwards is refused",
          tsc_compute(&torn, &b, 3579545, 0xffffff, 0, 0, &r) != 0);
    struct tsc_sample huge = b;
    huge.tsc_a = UINT64_MAX - 4000;
    huge.tsc_b = UINT64_MAX - 2000;
    huge.tsc_c = UINT64_MAX;
    check("tsc: a product that does not fit is refused",
          tsc_compute(&a, &huge, 3579545, 0xffffff, 0, 0, &r) != 0);
}

// EFI_RNG_PROTOCOL as a firmware offers it.
static struct {
    int present;
    int fail;
    int calls;
    uint8_t byte;
} rng;

static efi_status EFIAPI fake_get_rng(struct efi_rng_protocol *self, const uint8_t *algorithm,
                                      efi_uintn length, uint8_t *value)
{
    (void)self;
    (void)algorithm;
    rng.calls++;
    if (rng.fail)
        return EFI_UNSUPPORTED;
    for (efi_uintn i = 0; i < length; i++)
        value[i] = (uint8_t)(rng.byte + i);
    return EFI_SUCCESS;
}

static struct efi_rng_protocol rng_protocol;

static efi_status fake_locate_protocol(const uint8_t *guid, void *registration, void **interface)
{
    (void)registration;
    if (!rng.present || memcmp(guid, EFI_RNG_PROTOCOL_GUID, 16) != 0)
        return EFI_NOT_FOUND;
    *interface = &rng_protocol;
    return EFI_SUCCESS;
}

static int all_zero(const uint8_t *p, uint32_t n)
{
    for (uint32_t i = 0; i < n; i++)
        if (p[i] != 0)
            return 0;
    return 1;
}

static void test_rng(void)
{
    struct efi_boot_services bs;
    memset(&bs, 0, sizeof(bs));
    bs.locate_protocol = fake_locate_protocol;
    rng_protocol.get_rng = fake_get_rng;

    uint8_t cpu_only[RANDOM_SEED_LENGTH], with_protocol[RANDOM_SEED_LENGTH];
    memset(cpu_only, 0xee, sizeof(cpu_only));
    memset(&rng, 0, sizeof(rng));
    uint32_t cpu = random_seed(&bs, cpu_only);
    check("rng: without a protocol only the processor contributes",
          (cpu & RNG_SOURCE_PROTOCOL) == 0 && rng.calls == 0);
    check("rng: no source means no seed, and zero bytes rather than stale ones",
          cpu != 0 || all_zero(cpu_only, RANDOM_SEED_LENGTH));

    rng.present = 1;
    rng.byte = 0x40;
    uint32_t both = random_seed(&bs, with_protocol);
    check("rng: the firmware's generator is used when present",
          both == (cpu | RNG_SOURCE_PROTOCOL) && rng.calls == 1 &&
              !all_zero(with_protocol, RANDOM_SEED_LENGTH));
    if (cpu == 0) {
        int same = 1;
        for (uint32_t i = 0; i < RANDOM_SEED_LENGTH; i++)
            same = same && with_protocol[i] == (uint8_t)(0x40 + i);
        check("rng: the protocol's bytes are the seed when nothing else answers", same);
    }
    else {
        // The processor's bytes are mixed in, so the seed is not what the
        // firmware returned and two seeds are not the same.
        uint8_t again[RANDOM_SEED_LENGTH];
        random_seed(&bs, again);
        check("rng: sources are mixed, seeds differ",
              memcmp(again, with_protocol, sizeof(again)) != 0);
    }

    rng.fail = 1;
    uint8_t failed[RANDOM_SEED_LENGTH];
    uint32_t after = random_seed(&bs, failed);
    check("rng: a protocol that fails contributes nothing",
          after == cpu && (cpu != 0 || all_zero(failed, RANDOM_SEED_LENGTH)));
}

// XNU's walk of a flattened tree (pexpert/pexpert/device_tree.h): a node is
// {properties, children}; a property is a 32-byte name, a 32-bit length and
// the value padded to four bytes.
static uint32_t word(const uint8_t *p)
{
    uint32_t v;
    memcpy(&v, p, 4);
    return v;
}

static const uint8_t *flat_prop(const uint8_t *node, const char *name, uint32_t *length)
{
    const uint8_t *p = node + 8;
    for (uint32_t i = 0; i < word(node); i++) {
        uint32_t len = word(p + 32);
        if (strcmp((const char *)p, name) == 0) {
            *length = len;
            return p + 36;
        }
        p += 36 + ((len + 3u) & ~3u);
    }
    return 0;
}

static const uint8_t *flat_skip(const uint8_t *node)
{
    const uint8_t *p = node + 8;
    for (uint32_t i = 0; i < word(node); i++)
        p += 36 + ((word(p + 32) + 3u) & ~3u);
    for (uint32_t i = 0; i < word(node + 4); i++)
        p = flat_skip(p);
    return p;
}

static const uint8_t *flat_child(const uint8_t *node, const char *name)
{
    const uint8_t *p = node + 8;
    for (uint32_t i = 0; i < word(node); i++)
        p += 36 + ((word(p + 32) + 3u) & ~3u);
    for (uint32_t i = 0; i < word(node + 4); i++) {
        uint32_t len = 0;
        const uint8_t *n = flat_prop(p, "name", &len);
        if (n != 0 && strcmp((const char *)n, name) == 0)
            return p;
        p = flat_skip(p);
    }
    return 0;
}

static void test_dtree(void)
{
    static uint64_t storage[512];
    static uint8_t flat[4096];
    struct device_tree dt;
    uint32_t len = 0;

    dt_init(&dt, storage, sizeof(storage), 8);
    check("dtree: a node needs a root first", dt_node(&dt, 0, "early") < 0);
    dt_init(&dt, storage, sizeof(storage), 8);
    int root = dt_root(&dt, "/");
    int chosen = dt_node(&dt, root, "chosen");
    int map_node = dt_node(&dt, chosen, "memory-map");
    int efi = dt_node(&dt, root, "efi");
    char line[40];
    strcpy(line, "debug=0x14e");
    int ok = root == 0 && chosen > 0 && map_node > 0 && efi > 0 &&
             dt_string(&dt, chosen, "boot-args", line) == 0 && dt_u64(&dt, efi, "table", 0) == 0 &&
             dt_u32(&dt, efi, "revision", 0x10000) == 0;
    // The builder keeps no pointer into the caller's memory.
    memset(line, 'x', sizeof(line) - 1);
    static const uint32_t range[2] = {0x213000, 0xd10};
    ok = ok && dt_prop(&dt, map_node, "DeviceTree", range, sizeof(range)) == 0;
    check("dtree: build", ok);
    check("dtree: a second root is refused", dt_root(&dt, "/") < 0);
    dt_init(&dt, storage, sizeof(storage), 8);
    root = dt_root(&dt, "/");
    chosen = dt_node(&dt, root, "chosen");
    map_node = dt_node(&dt, chosen, "memory-map");
    efi = dt_node(&dt, root, "efi");
    strcpy(line, "debug=0x14e");
    dt_string(&dt, chosen, "boot-args", line);
    memset(line, 'x', sizeof(line) - 1);
    dt_u64(&dt, efi, "table", 0);
    dt_u32(&dt, efi, "revision", 0x10000);
    dt_prop(&dt, map_node, "DeviceTree", range, sizeof(range));
    check("dtree: a duplicate property is refused",
          dt_u32(&dt, efi, "revision", 1) != 0 && dt_size(&dt) == 0);

    // A failed builder stays failed; start again for the rest.
    dt_init(&dt, storage, sizeof(storage), 8);
    root = dt_root(&dt, "/");
    chosen = dt_node(&dt, root, "chosen");
    map_node = dt_node(&dt, chosen, "memory-map");
    efi = dt_node(&dt, root, "efi");
    strcpy(line, "debug=0x14e");
    dt_string(&dt, chosen, "boot-args", line);
    memset(line, 'x', sizeof(line) - 1);
    dt_u64(&dt, efi, "table", 0);
    dt_u32(&dt, efi, "revision", 0x10000);
    dt_prop(&dt, map_node, "DeviceTree", range, sizeof(range));
    uint32_t size = dt_size(&dt);
    // Four nodes with a name each, plus four properties: 4 * 8 bytes of node
    // headers, 8 * 36 of property headers, and the padded values.
    uint32_t values = 4 /* "/" */ + 8 /* chosen */ + 12 /* memory-map */ + 4 /* efi */ +
                      12 /* boot-args */ + 8 + 4 + 8;
    check("dtree: size is the content's", size == 4 * 8 + 8 * 36 + values);
    check("dtree: a late value of the same length replaces the old one",
          dt_set_u64(&dt, efi, "table", 0xffffff80003f4b98ull) == 0 && dt_size(&dt) == size);
    check("dtree: a late value of another length is refused",
          dt_set(&dt, efi, "table", range, 4) != 0 && dt_set(&dt, efi, "absent", range, 8) != 0 &&
              dt_size(&dt) == size);
    check("dtree: a buffer that is too small gets nothing", dt_build(&dt, flat, size - 1) == 0);
    memset(flat, 0xcc, sizeof(flat));
    check("dtree: flatten", dt_build(&dt, flat, sizeof(flat)) == size);
    const uint8_t *f_chosen = flat_child(flat, "chosen");
    const uint8_t *f_efi = flat_child(flat, "efi");
    const uint8_t *f_map = f_chosen != 0 ? flat_child(f_chosen, "memory-map") : 0;
    check("dtree: XNU's walk finds every node", word(flat) == 1 && word(flat + 4) == 2 &&
                                                    f_chosen != 0 && f_efi != 0 && f_map != 0 &&
                                                    flat_skip(flat) == flat + size);
    const uint8_t *v = f_chosen != 0 ? flat_prop(f_chosen, "boot-args", &len) : 0;
    check("dtree: strings are copied with their NUL",
          v != 0 && len == 12 && strcmp((const char *)v, "debug=0x14e") == 0);
    uint64_t table = 0;
    v = f_efi != 0 ? flat_prop(f_efi, "table", &len) : 0;
    if (v != 0)
        memcpy(&table, v, 8);
    check("dtree: the late value is in the flattened tree",
          v != 0 && len == 8 && table == 0xffffff80003f4b98ull);
    v = f_map != 0 ? flat_prop(f_map, "DeviceTree", &len) : 0;
    check("dtree: a range is two 32-bit words",
          v != 0 && len == 8 && word(v) == 0x213000 && word(v + 4) == 0xd10);
    check("dtree: padding is zero, not what the buffer held",
          f_chosen != 0 && flat_prop(f_chosen, "name", &len) != 0 && len == 7 &&
              flat_prop(f_chosen, "name", &len)[7] == 0);

    // Storage that runs out fails the builder for good, never a short tree.
    static uint64_t tiny[32];
    dt_init(&dt, tiny, sizeof(tiny), 2);
    root = dt_root(&dt, "/");
    static const uint8_t blob[512];
    check("dtree: storage exhausted is an error",
          root == 0 && dt_prop(&dt, root, "blob", blob, sizeof(blob)) != 0 && dt_size(&dt) == 0 &&
              dt_u32(&dt, root, "small", 1) != 0);
    dt_init(&dt, storage, sizeof(storage), 2);
    root = dt_root(&dt, "/");
    check("dtree: the node table is bounded",
          dt_node(&dt, root, "a") > 0 && dt_node(&dt, root, "b") < 0 && dt_size(&dt) == 0);
    dt_init(&dt, storage, sizeof(storage), 4);
    root = dt_root(&dt, "/");
    check("dtree: a property name must fit XNU's 32 bytes",
          dt_u32(&dt, root, "a-property-name-of-thirty-two-ch", 1) != 0);
}

static void test_memory_window(void)
{
    check("window: no framebuffer", memory_window_end(0x80000000, 0x50000000, 0) == 0x80000000);
    check("window: ends below a framebuffer in RAM",
          memory_window_end(0x80000000, 0x50000000, 0x7c001000) == 0x7c000000);
    check("window: ends below the lower of two",
          memory_window_end(memory_window_end(0x80000000, 0x50000000, 0x7c001000), 0x50000000,
                            0x7bf00000) == 0x7bf00000 &&
              memory_window_end(memory_window_end(0x80000000, 0x50000000, 0x7c001000), 0x50000000,
                                0x7f000000) == 0x7c000000);
    check("window: no page is left between the kernel and a framebuffer",
          memory_window_end(0x80000000, 0x50003000, 0x50003000) == 0 &&
              memory_window_end(memory_window_end(0x80000000, 0x50003000, 0x50003000), 0x50003000,
                                0x7bf00000) == 0 &&
              memory_window_end(0x80000000, 0x50003000, 0x50004000) == 0x50004000);
    check("window: a framebuffer of a device is not RAM",
          memory_window_end(0x80000000, 0x50000000, 0x10000000) == 0x80000000 &&
              memory_window_end(0x80000000, 0x50000000, 0x80000000) == 0x80000000);
}

// The kernel's slide (slide.h, BOOT-TRUST.md section 10).
static void put_record(uint8_t *file, uint32_t index, int32_t address, uint32_t length,
                       uint32_t other)
{
    uint32_t word = (length << 25) | other;
    memcpy(file + 0x3000 + 8 * index, &address, 4);
    memcpy(file + 0x3000 + 8 * index + 4, &word, 4);
}

static void slide_fixture(uint8_t *file, struct kernel_image *image)
{
    // Two segments of one page each at 1 MiB and 1 MiB + 8 KiB, file pages 1
    // and 2, and the records in file page 3. The second is the writable one.
    memset(file, 0, 0x4000);
    memset(image, 0, sizeof(*image));
    image->kind = KERNEL_MACHO;
    image->segment_count = 2;
    image->segments[0] = (struct image_segment){0x100000, 0x1000, 0x1000, 0x1000};
    image->segments[1] = (struct image_segment){0x102000, 0x2000, 0x800, 0x1000};
    image->base_paddr = 0x100000;
    image->base_vaddr = KERNEL_BASE_X86_64 + 0x100000;
    image->end_paddr = 0x103000;
    image->entry_paddr = 0x100010;
    image->records_offset = 0x3000;
    image->records_count = 3;
    image->records_base = KERNEL_BASE_X86_64 + 0x102000;
    image->can_slide = 1;
    // An address in the writable segment, one below it (a negative offset),
    // and a 4-byte physical one.
    uint64_t v0 = KERNEL_BASE_X86_64 + 0x100040;
    uint64_t v1 = KERNEL_BASE_X86_64 + 0x102ff8;
    uint32_t v2 = 0x100020;
    memcpy(file + 0x2000 + 0x10, &v0, 8);
    memcpy(file + 0x1000 + 0x20, &v1, 8);
    memcpy(file + 0x1000 + 0x30, &v2, 4);
    put_record(file, 0, 0x10, 3, 0);
    put_record(file, 1, -0x2000 + 0x20, 3, 0);
    put_record(file, 2, -0x2000 + 0x30, 2, 0);
}

static void test_slide(void)
{
    // Choosing. The OVMF map: free from 1 MiB to 8 MiB, firmware data the
    // kernel may take after ExitBootServices from 9 MiB, free from 23.5 MiB
    // for 256 MiB, and ACPI NVS at 8 MiB, which no kernel may lie on.
    map_ovmf(EfiACPIMemoryNVS);
    struct slide_request request = {.start = 0x100000, .end = 0x500000, .map_bytes = 500ull << 21};
    uint64_t slide = 0;
    // A 4 MiB kernel fits at 2 MiB (ends at 7 MiB), then not until it starts
    // above the NVS page at 9 MiB: steps 1, then 4 (start 9 MiB) up to where
    // the free memory ends at 0x11780000.
    uint32_t count = slide_pick(&map, &request, 0, &slide);
    uint32_t last_step = (uint32_t)((0x11780000ull - 0x500000) / SLIDE_STEP);
    check("slide: every place that is the kernel's to take is a choice",
          count == 1 + (last_step - 4 + 1));
    check("slide: the first choice", slide == 1 * SLIDE_STEP);
    slide_pick(&map, &request, 1, &slide);
    check("slide: the second choice skips what the firmware keeps", slide == 4 * SLIDE_STEP);
    slide_pick(&map, &request, count - 1, &slide);
    check("slide: the last choice", slide == last_step * SLIDE_STEP);
    slide_pick(&map, &request, (uint64_t)count * 7 + 2, &slide);
    check("slide: the random word picks among the choices only", slide == 5 * SLIDE_STEP);
    check("slide: never the address the image was linked for",
          slide != 0 && (slide % SLIDE_STEP) == 0);

    // arm64: the slide is virtual, so every step is a choice.
    check("slide: arm64, the first step", slide_virtual(0) == SLIDE_STEP_ARM64);
    check("slide: arm64, the last step", slide_virtual(254) == 255 * SLIDE_STEP_ARM64);
    check("slide: arm64, never the linked address", slide_virtual(255) == SLIDE_STEP_ARM64);
    check("slide: arm64, the kernel stays in the first 64 GiB of its address space",
          0x7004000ull + slide_virtual(~0ull) + (1ull << 30) < (64ull << 30) &&
              slide_virtual(~0ull) % SLIDE_STEP_ARM64 == 0);

    // The kernel's first page tables bound it.
    struct slide_request bounded = request;
    bounded.map_bytes = 0x500000 + 4 * SLIDE_STEP;
    check("slide: nothing beyond the early map is a choice",
          slide_pick(&map, &bounded, 0, &slide) == 2);
    slide_pick(&map, &bounded, 1, &slide);
    check("slide: the last choice inside the early map", slide == 4 * SLIDE_STEP);
    bounded.map_bytes = 0x500000;
    slide = 0x1234;
    check("slide: no place gives no slide",
          slide_pick(&map, &bounded, 0, &slide) == 0 && slide == 0x1234);
    struct slide_request huge = request;
    huge.end = 0xfff00000;
    check("slide: nothing at or above 4 GB", slide_pick(&map, &huge, 0, &slide) == 0);

    // The records.
    static uint8_t file[0x4000];
    static uint8_t memory[0x3000];
    struct kernel_image image;
    slide_fixture(file, &image);
    check("slide: the kernel's records are accepted",
          slide_records_check(file, sizeof(file), &image) == 0);

    slide_image(&image, 3 * SLIDE_STEP);
    check("slide: the image's addresses move together",
          image.slide == 3 * SLIDE_STEP && image.base_paddr == 0x700000 &&
              image.end_paddr == 0x703000 && image.entry_paddr == 0x700010 &&
              image.segments[0].paddr == 0x700000 && image.segments[1].paddr == 0x702000 &&
              image.base_vaddr == KERNEL_BASE_X86_64 + 0x100000);
    memset(memory, 0, sizeof(memory));
    memcpy(memory, file + 0x1000, 0x1000);
    memcpy(memory + 0x2000, file + 0x2000, 0x800);
    uint8_t before[sizeof(memory)];
    memcpy(before, memory, sizeof(memory));
    slide_rebase(file, &image, memory, image.base_paddr);
    uint64_t v0, v1;
    uint32_t v2;
    memcpy(&v0, memory + 0x2010, 8);
    memcpy(&v1, memory + 0x20, 8);
    memcpy(&v2, memory + 0x30, 4);
    check("slide: each address has the slide added", v0 == KERNEL_BASE_X86_64 + 0x700040 &&
                                                         v1 == KERNEL_BASE_X86_64 + 0x702ff8 &&
                                                         v2 == 0x700020);
    memcpy(memory + 0x2010, before + 0x2010, 8);
    memcpy(memory + 0x20, before + 0x20, 8);
    memcpy(memory + 0x30, before + 0x30, 4);
    check("slide: and nothing else changes", memcmp(memory, before, sizeof(memory)) == 0);

    // What is refused.
    struct {
        const char *name;
        uint32_t index;
        int32_t address;
        uint32_t length;
        uint32_t other;
    } bad[] = {
        {"slide: a record that names a symbol is refused", 0, 0x10, 3, 1u << 27},
        {"slide: a relative record is refused", 0, 0x10, 3, 1u << 24},
        {"slide: another kind of record is refused", 0, 0x10, 3, 1u << 28},
        {"slide: a 2-byte place is refused", 0, 0x10, 1, 0},
        {"slide: a place outside the image is refused", 0, 0x4000, 3, 0},
        {"slide: a place below the image is refused", 0, -0x3000, 3, 0},
        {"slide: a place in a segment's zero fill is refused", 0, 0x800, 3, 0},
        {"slide: a place that runs off the file's bytes is refused", 0, 0x7fc, 3, 0},
        {"slide: a place between segments is refused", 1, -0x1000, 3, 0},
        {"slide: a place that holds no address of the image is refused", 0, 0x18, 3, 0},
    };
    for (unsigned i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        slide_fixture(file, &image);
        put_record(file, bad[i].index, bad[i].address, bad[i].length, bad[i].other);
        check(bad[i].name, slide_records_check(file, sizeof(file), &image) != 0);
    }
    slide_fixture(file, &image);
    uint32_t outside = 0x200000;
    memcpy(file + 0x1030, &outside, 4);
    check("slide: a 4-byte place that holds no address of the image is refused",
          slide_records_check(file, sizeof(file), &image) != 0);
    slide_fixture(file, &image);
    check("slide: records that run off the file are refused",
          slide_records_check(file, 0x3010, &image) != 0);
    image.records_count = 0;
    check("slide: an image without records is refused",
          slide_records_check(file, sizeof(file), &image) != 0);
}

int main(void)
{
    test_placement();
    test_slide();
    test_memory_window();
    test_arena();
    test_static_map();
    test_runtime();
    test_runtime_split();
    test_tsc();
    test_rng();
    test_dtree();
    if (failures != 0) {
        printf("handoff-units: %d of %d checks failed\n", failures, checks);
        return 1;
    }
    printf("handoff-units: all cases passed\n");
    return 0;
}
