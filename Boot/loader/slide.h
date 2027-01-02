// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors
#ifndef LOADER_SLIDE_H
#define LOADER_SLIDE_H

#include "kernelimg.h"
#include "memmap.h"

/*
 * The kernel's place in memory (Docs/design/BOOT-TRUST.md section 10).
 *
 * An x86_64 XNU kernel is linked for one address and runs at that address
 * plus a slide, physical and virtual together (PA = VA - 0xffffff8000000000).
 * The loader chooses the slide, loads the image that much higher and adds the
 * slide to every address the kernel proper holds; the kernel's own relocation
 * records say where those are. xnu then does the same for the kexts of the
 * collection from the collection's chains (i386_slide_and_rebase_image,
 * osfmk/i386/i386_init.c), and checks boot_args' kslide against the address
 * it was entered at (i386_vm_init.c).
 *
 * The slide is a whole number of 2 MiB steps, 1 to 255 of them: the kernel's
 * text stays on the 2 MiB boundary its page tables are built for, and the
 * image stays inside the kernel's early map (placement.h). Step 0 is the
 * address the image was linked for, and is used only when the signed policy
 * asks for a fixed address.
 *
 * Nothing here calls the firmware, so the host tests run it as it is.
 */
#define SLIDE_STEP 0x200000ull
#define SLIDE_STEPS 255u

/*
 * arm64 XNU is loaded at one physical address and runs at the virtual address
 * boot_args' virtBase gives it; it moves every address of the collection
 * itself, from the collection's chains (arm_slide_rebase_and_sign_image,
 * osfmk/arm/arm_init.c). The slide is therefore virtual only: 1 to 255 steps
 * of 32 MiB, the size of the blocks xnu's first mapping is made of
 * (start.s), so that virtual and physical addresses keep the same offset
 * inside a block. The kernel then stays inside the first 64 GiB of the
 * kernel's address space, below where its heap begins
 * (KERNEL_PMAP_HEAP_RANGE_START, osfmk/arm/pmap/pmap.h).
 */
#define SLIDE_STEP_ARM64 0x2000000ull

// The arm64 slide for these random bits: every step is as likely as any other.
uint64_t slide_virtual(uint64_t random);

// What must hold at a slide for the kernel to be loaded there.
struct slide_request {
    uint64_t start;     // first page of the image at slide 0
    uint64_t end;       // end of the memory the kernel takes for itself at slide 0
    uint64_t map_bytes; // how much physical memory the kernel's first page tables describe
};

/*
 * Chooses among the slides at which [start, end) is memory the kernel can
 * have (placement_check: free, or free after ExitBootServices) and lies
 * inside the early map: xnu fills its first page tables for everything below
 * its first free page (Idle_PTs_init), and has them for map_bytes only. Every
 * such slide is as
 * likely as any other; `random` decides. Returns how many there were, and 0
 * when there is none and no slide is written.
 */
uint32_t slide_pick(const struct firmware_memory_map *map, const struct slide_request *request,
                    uint64_t random, uint64_t *slide_out);

/*
 * Checks the kernel's relocation records against the file, with the image as
 * parsed (slide 0): each record is a plain 4- or 8-byte address, lies in bytes
 * the file provides for a segment, and holds an address of the image itself.
 * 0 when the records can be applied, -1 otherwise.
 */
int slide_records_check(const uint8_t *data, uint64_t size, const struct kernel_image *image);

// Moves every address the loader keeps for the image by `slide`.
void slide_image(struct kernel_image *image, uint64_t slide);

/*
 * Adds the image's slide to every place the records name. `memory` holds the
 * image as it will lie at physical address `memory_paddr`; the records are
 * read from the file, which slide_records_check has accepted.
 */
void slide_rebase(const uint8_t *data, const struct kernel_image *image, uint8_t *memory,
                  uint64_t memory_paddr);

#endif
