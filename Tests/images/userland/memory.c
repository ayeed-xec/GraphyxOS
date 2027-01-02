/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* malloc, of the sizes each of its zones serves, the functions that fill and copy memory, and what
   the kernel keeps of a mapping that is gone. */

#include <mach/mach.h>
#include <mach/mach_vm.h>
#include <mach_debug/mach_debug.h>
#include <malloc/malloc.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "check.h"

#define BLOCKS 2000

static size_t size_of(size_t i)
{
    /* Up to 128 KiB, small ones more often. */
    return (i * 2654435761u >> 7) % (1u << (4 + i % 14)) + 1;
}

static int holds(const unsigned char *block, size_t size, unsigned char value)
{
    for (size_t i = 0; i < size; i++) {
        if (block[i] != value)
            return 0;
    }
    return 1;
}

enum { ROOM = 1024, FIRST = 384, LONGEST = 200 };

static unsigned char area[ROOM], model[ROOM];

/* Gives every byte of both areas its own value. */
static void refill(void)
{
    for (size_t i = 0; i < ROOM; i++)
        area[i] = model[i] = (unsigned char)(i * 7 + (i >> 8) + 1);
}

/* Whether the areas are the same, also before and behind what a function wrote. */
static int same(void)
{
    for (size_t i = 0; i < ROOM; i++) {
        if (area[i] != model[i])
            return 0;
    }
    return 1;
}

/* How often memset or bzero differs from a loop, over sizes and alignments. */
static size_t wrong_fills(void)
{
    size_t wrong = 0;

    for (size_t size = 0; size <= LONGEST; size++) {
        for (size_t at = FIRST; at < FIRST + 16; at++) {
            /* The value is an int, of which only the last byte counts. */
            int const value = at % 2 != 0 ? 0x1234ab : 0;

            refill();
            for (size_t i = 0; i < size; i++)
                model[at + i] = (unsigned char)value;
            wrong += memset(area + at, value, size) != area + at || !same();
            refill();
            for (size_t i = 0; i < size; i++)
                model[at + i] = 0;
            bzero(area + at, size);
            wrong += !same();
        }
    }
    return wrong;
}

/* The same of memmove, and of memcpy where the two do not overlap. */
static size_t wrong_copies(void)
{
    static const int apart[] = {-300, -65, -33, -17, -8, -3, -1, 0, 1, 3, 8, 17, 33, 65, 300};
    size_t wrong = 0;

    for (size_t size = 0; size <= LONGEST; size++) {
        for (size_t at = FIRST; at < FIRST + 16; at += 3) {
            for (size_t n = 0; n < sizeof(apart) / sizeof(apart[0]); n++) {
                size_t const from = (size_t)((int)at + apart[n]);

                refill();
                for (size_t i = 0; i < size; i++)
                    model[at + i] = area[from + i];
                if (abs(apart[n]) == 300)
                    wrong += memcpy(area + at, area + from, size) != area + at || !same();
                else
                    wrong += memmove(area + at, area + from, size) != area + at || !same();
            }
        }
    }
    return wrong;
}

enum { ZONES = 2048, MAPPINGS = 20000 };

/* How many elements each zone of the kernel has in use; returns the number of zones, or 0. */
static size_t zones_in_use(uint64_t *used)
{
    mach_zone_name_array_t names = NULL;
    mach_zone_info_array_t zones = NULL;
    mach_msg_type_number_t name_count = 0;
    mach_msg_type_number_t count = 0;

    if (mach_zone_info(mach_host_self(), &names, &name_count, &zones, &count) != KERN_SUCCESS)
        return 0;
    for (size_t i = 0; i < count && i < ZONES; i++)
        used[i] = zones[i].mzi_count;
    vm_deallocate(mach_task_self(), (vm_address_t)names, name_count * sizeof(*names));
    vm_deallocate(mach_task_self(), (vm_address_t)zones, count * sizeof(*zones));
    return count <= ZONES ? count : 0;
}

/* A page is mapped a second time, used there and unmapped again. Nothing of that may stay with the
   kernel, which has an entry for each further mapping of a page. It fills its stock of them by
   2000 at a time, so less than half of the rounds is no loss. */
static void map_again(void)
{
    static uint64_t before[ZONES], after[ZONES];
    mach_vm_address_t page = 0;
    size_t failed = 0, grown = 0, zones;

    CHECK(mach_vm_allocate(mach_task_self(), &page, vm_page_size, VM_FLAGS_ANYWHERE) ==
          KERN_SUCCESS);
    *(volatile char *)page = 1;
    zones = zones_in_use(before);
    CHECK(zones != 0);
    for (size_t i = 0; i < MAPPINGS && failed == 0; i++) {
        mach_vm_address_t again = 0;
        vm_prot_t now = 0, most = 0;

        if (mach_vm_remap(mach_task_self(), &again, vm_page_size, 0, VM_FLAGS_ANYWHERE,
                          mach_task_self(), page, FALSE, &now, &most,
                          VM_INHERIT_NONE) != KERN_SUCCESS) {
            failed++;
            break;
        }
        failed += *(volatile char *)again != 1;
        mach_vm_deallocate(mach_task_self(), again, vm_page_size);
    }
    CHECK(failed == 0);
    CHECK(zones_in_use(after) == zones);
    for (size_t i = 0; i < zones; i++) {
        if (after[i] > before[i] + MAPPINGS / 2) {
            printf("memory: zone %zu has %llu elements more\n", i,
                   (unsigned long long)(after[i] - before[i]));
            grown++;
        }
    }
    CHECK(grown == 0);
    mach_vm_deallocate(mach_task_self(), page, vm_page_size);
}

int main(void)
{
    static unsigned char *blocks[BLOCKS];
    size_t wrong = 0;
    size_t small = 0;
    size_t unaligned = 0;
    void *aligned = NULL;
    unsigned char *large;

    for (size_t i = 0; i < BLOCKS; i++) {
        blocks[i] = malloc(size_of(i));
        if (blocks[i] == NULL)
            abort();
        small += malloc_size(blocks[i]) < size_of(i);
        unaligned += (uintptr_t)blocks[i] % 16 != 0;
        memset(blocks[i], (int)(i % 251), size_of(i));
    }
    /* Every other one is freed and made anew, so that the zones use space again. */
    for (size_t i = 0; i < BLOCKS; i += 2) {
        wrong += !holds(blocks[i], size_of(i), (unsigned char)(i % 251));
        free(blocks[i]);
    }
    for (size_t i = 0; i < BLOCKS; i += 2) {
        blocks[i] = calloc(1, size_of(i));
        wrong += blocks[i] == NULL || !holds(blocks[i], size_of(i), 0);
    }
    for (size_t i = 1; i < BLOCKS; i += 2) {
        blocks[i] = realloc(blocks[i], size_of(i) * 3);
        wrong += blocks[i] == NULL || !holds(blocks[i], size_of(i), (unsigned char)(i % 251));
    }
    CHECK(wrong == 0);
    CHECK(small == 0);
    CHECK(unaligned == 0);
    for (size_t i = 0; i < BLOCKS; i++)
        free(blocks[i]);

    large = calloc(1, 64u << 20);
    CHECK(large != NULL && large[0] == 0 && large[(64u << 20) - 1] == 0);
    if (large != NULL)
        memset(large, 7, 64u << 20);
    CHECK(large != NULL && large[(64u << 20) - 1] == 7);
    free(large);
    CHECK(posix_memalign(&aligned, 65536, 100) == 0 && (uintptr_t)aligned % 65536 == 0);
    free(aligned);
    CHECK(malloc_zone_from_ptr(blocks) == NULL);
    CHECK(wrong_fills() == 0);
    CHECK(wrong_copies() == 0);
    map_again();
    return finish("memory");
}
