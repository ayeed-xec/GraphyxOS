// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors
//
// Host-side tests for leave_boot_services() against a scripted firmware
// (BUG-04). After the first ExitBootServices call, failed or not, a loader may
// call only GetMemoryMap (UEFI 2.10, 7.4); the map the kernel receives must be
// the one whose key ExitBootServices accepted; and a map that no longer fits
// once boot services are partly gone has to be reported, not grown.
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "memmap.h"

#define DESC_SIZE 48u

static struct {
    efi_uintn descriptors;
    efi_uintn key;
    int exit_failures;
    efi_uintn grow_on_failure;
    int exit_calls;
    int late_calls;
    efi_uintn accepted_size;
} fw;

static efi_status fake_allocate_pages(int type, int memory_type, efi_uintn pages, uint64_t *memory)
{
    (void)type;
    (void)memory_type;
    if (fw.exit_calls)
        fw.late_calls++;
    void *p = aligned_alloc(EFI_PAGE_SIZE, pages * EFI_PAGE_SIZE);
    if (!p)
        return EFI_LOAD_ERROR;
    *memory = (uint64_t)(uintptr_t)p;
    fw.descriptors++;
    fw.key++;
    return EFI_SUCCESS;
}

static efi_status fake_free_pages(uint64_t memory, efi_uintn pages)
{
    (void)pages;
    if (fw.exit_calls)
        fw.late_calls++;
    free((void *)(uintptr_t)memory);
    fw.key++;
    return EFI_SUCCESS;
}

static efi_status fake_get_memory_map(efi_uintn *size, struct efi_memory_descriptor *map,
                                      efi_uintn *key, efi_uintn *descriptor_size,
                                      uint32_t *descriptor_version)
{
    efi_uintn need = fw.descriptors * DESC_SIZE;
    *descriptor_size = DESC_SIZE;
    *descriptor_version = 1;
    if (*size < need) {
        *size = need;
        return EFI_BUFFER_TOO_SMALL;
    }
    memset(map, 0xa5, need);
    *size = need;
    *key = fw.key;
    return EFI_SUCCESS;
}

static efi_status fake_allocate_pool(int pool_type, efi_uintn size, void **buffer)
{
    (void)pool_type;
    if (fw.exit_calls)
        fw.late_calls++;
    *buffer = malloc(size);
    return *buffer ? EFI_SUCCESS : EFI_LOAD_ERROR;
}

static efi_status fake_free_pool(void *buffer)
{
    if (fw.exit_calls)
        fw.late_calls++;
    free(buffer);
    return EFI_SUCCESS;
}

// A failed call stands for an event that changed the map between
// GetMemoryMap and ExitBootServices.
static efi_status fake_exit_boot_services(efi_handle image, efi_uintn key)
{
    (void)image;
    fw.exit_calls++;
    if (fw.exit_failures > 0) {
        fw.exit_failures--;
        fw.descriptors += fw.grow_on_failure;
        fw.key++;
        return EFI_INVALID_PARAMETER;
    }
    if (key != fw.key)
        return EFI_INVALID_PARAMETER;
    fw.accepted_size = fw.descriptors * DESC_SIZE;
    return EFI_SUCCESS;
}

static struct efi_boot_services bs = {
    .allocate_pages = fake_allocate_pages,
    .free_pages = fake_free_pages,
    .get_memory_map = fake_get_memory_map,
    .allocate_pool = fake_allocate_pool,
    .free_pool = fake_free_pool,
    .exit_boot_services = fake_exit_boot_services,
};

static int passed;
static int failed;

static void check(int cond, const char *name)
{
    if (cond) {
        passed++;
        printf("ok: %s\n", name);
    }
    else {
        failed++;
        printf("FAIL: %s\n", name);
    }
}

static efi_status run(efi_uintn descriptors, int exit_failures, efi_uintn grow_on_failure,
                      struct firmware_memory_map *map)
{
    memset(&fw, 0, sizeof(fw));
    fw.descriptors = descriptors;
    fw.key = 1;
    fw.exit_failures = exit_failures;
    fw.grow_on_failure = grow_on_failure;
    memset(map, 0, sizeof(*map));
    return leave_boot_services(&bs, (efi_handle)0, map);
}

int main(void)
{
    struct firmware_memory_map map;
    efi_status status;

    status = run(40, 0, 0, &map);
    check(status == EFI_SUCCESS && map.size == fw.accepted_size && fw.exit_calls == 1,
          "the first ExitBootServices succeeds with the map it was given");

    // Two failures that each add a descriptor: the retry reads the map again
    // into the same buffer, within its slack, and allocates nothing.
    status = run(40, 2, 1, &map);
    check(status == EFI_SUCCESS && fw.exit_calls == 3,
          "EFI_INVALID_PARAMETER is retried with a fresh map");
    check(map.size == fw.accepted_size && map.descriptor_size == DESC_SIZE,
          "the map handed on is the one ExitBootServices accepted");
    check(fw.late_calls == 0, "nothing but GetMemoryMap is called after a failed exit");

    // A failure that adds far more descriptors than the slack holds: growing
    // the buffer would need AllocatePages, which may be gone.
    status = run(40, 1, 4096, &map);
    check(status == EFI_BUFFER_TOO_SMALL && map.exit_called && fw.late_calls == 0,
          "a map that outgrows its buffer after a failed exit is reported, not grown");

    // Firmware that never accepts the key: the loop gives up, and says the
    // firmware may no longer be returned to.
    status = run(40, 1000, 0, &map);
    check(status == EFI_INVALID_PARAMETER && map.exit_called,
          "a firmware that never accepts the key ends the loop");

    printf("exit boot services tests: %d passed, %d failed\n", passed, failed);
    return failed == 0 ? 0 : 1;
}
