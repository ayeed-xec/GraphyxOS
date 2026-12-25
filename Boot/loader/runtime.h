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

#endif
