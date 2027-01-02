// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors
#ifndef LOADER_RUNTIME_H
#define LOADER_RUNTIME_H

#include "efi.h"
#include "memmap.h"

/*
 * EFI runtime services after the hand-off (UEFI 2.10, 8.4; x86_64 XNU,
 * osfmk/i386/AT386/model_dep.c efi_init).
 *
 * XNU maps every EFI_MEMORY_RUNTIME descriptor at its VirtualStart with
 * pmap_map_bd(), which needs page tables that already exist. When efi_init
 * runs, the only kernel addresses that still have them are the static map of
 * [0, kaddr + ksize) at KERNEL_BASE, so the virtual addresses have to come
 * from there. The loader therefore reserves a window of pages inside ksize
 * (boot_args.efiRuntimeServicesPageStart/PageCount), gives each runtime
 * region the next free pages of that window as its VirtualStart, and calls
 * SetVirtualAddressMap with the result. The window's own physical pages are
 * never used: the kernel repoints their virtual addresses at the firmware's
 * regions, which stay where the firmware put them.
 */
struct runtime_window {
    uint64_t phys;  // physical address of the window's first page
    uint64_t pages; // pages reserved
    uint64_t virt;  // virtual address the kernel's static map gives phys
    uint64_t used;  // pages handed to runtime regions
    uint32_t regions;
};

// Pages in descriptors that carry EFI_MEMORY_RUNTIME: what the window must hold.
uint64_t count_runtime_pages(const struct firmware_memory_map *map);

// Writes VirtualStart for every runtime descriptor, in map order, from the
// start of the window, and zero for every other descriptor. Returns 0, or -1
// when the window is too small or a descriptor is malformed; the map is not
// touched in that case.
int runtime_assign(struct firmware_memory_map *map, struct runtime_window *window);

// The virtual address runtime_assign() gave the physical address, or 0 when
// no runtime descriptor holds it.
uint64_t runtime_virtual(const struct firmware_memory_map *map, uint64_t phys);

// SetVirtualAddressMap with the arguments in the order the specification
// gives them. Call once, after ExitBootServices and runtime_assign(), with
// the map ExitBootServices accepted.
efi_status apply_virtual_address_map(struct efi_runtime_services *rt,
                                     struct firmware_memory_map *map);

/*
 * Code and data of the firmware's runtime images.
 *
 * XNU maps a region of type EfiRuntimeServicesCode so that it can be read and
 * executed, and every other runtime region so that it can be read and
 * written. Firmware built from edk2 reports each runtime image, code and data
 * sections together, as one region of the code type: written as the map says,
 * the first store of a runtime service into one of its own variables would be
 * a write fault in the kernel. What each page is for is in the firmware's
 * memory attributes table (UEFI 2.10, 4.6.4; configuration table GUID
 * dcfa911d-26eb-469f-a220-38b7dc461220).
 *
 * runtime_split() rewrites the runtime code descriptors of the map the kernel
 * receives by that table. The rule is the kernel's own, that no page is both
 * written and executed: a page is code when the firmware holds it read-only
 * and does not forbid executing it, and data otherwise. Data is what the
 * table marks as not executed, and also what it marks as neither: edk2
 * reports the part of its code region that holds no image that way. Each
 * piece becomes a descriptor of the code or the data type, VirtualStart kept
 * in step. It is applied after SetVirtualAddressMap, which takes the map as
 * the firmware gave it.
 *
 * The kernel can only be given runtime services when every page of a code
 * region is known to be one or the other. Anything else is an error and the
 * map is not touched: no table, a table that does not read as one, or a page
 * of a code region the table does not cover.
 */
enum runtime_split_result {
    RUNTIME_SPLIT_OK = 0,
    RUNTIME_SPLIT_NO_TABLE = 1,  // the firmware has no memory attributes table
    RUNTIME_SPLIT_MALFORMED = 2, // the table or the map does not read as one
    RUNTIME_SPLIT_UNCOVERED = 3, // a page of a code region is not in the table
    RUNTIME_SPLIT_NO_ROOM = 4,   // the map's buffer cannot hold the pieces
};

struct efi_memory_attributes_table {
    uint32_t version;
    uint32_t number_of_entries;
    uint32_t descriptor_size;
    uint32_t flags;
    // number_of_entries descriptors of descriptor_size bytes follow
};

extern const uint8_t efi_memory_attributes_guid[16];

// The firmware's memory attributes table among `count` configuration tables,
// or 0.
const struct efi_memory_attributes_table *
runtime_attributes(const struct efi_configuration_table *tables, efi_uintn count);

// Entry `index` of the table, or 0 past its end or when the table does not
// read as one. `table` may be 0.
const struct efi_memory_descriptor *
runtime_attributes_entry(const struct efi_memory_attributes_table *table, uint32_t index);

// `table` may be 0. *code and *data get the pages of each kind the code
// regions were split into.
enum runtime_split_result runtime_split(struct firmware_memory_map *map,
                                        const struct efi_memory_attributes_table *table,
                                        uint64_t *code, uint64_t *data);

// The CRC-32 the firmware's table headers carry (UEFI 2.10, 4.2).
uint32_t efi_crc32(const void *data, efi_uintn length);

// Takes the runtime services out of a system table and makes its header
// right again: the kernel then has a system table and no runtime services.
void runtime_withhold(struct efi_system_table *st);

#endif
