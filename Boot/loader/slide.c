// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors
#include "slide.h"

#include "placement.h"

static int slide_fits(const struct firmware_memory_map *map, const struct slide_request *request,
                      uint64_t slide)
{
    if (request->end > request->map_bytes || slide > request->map_bytes - request->end)
        return 0;
    if (request->end > PHYS_LIMIT_32 || slide > PHYS_LIMIT_32 - request->end)
        return 0;
    struct kernel_placement place;
    placement_check(map, request->start + slide, request->end + slide, &place);
    return place.kind != PLACEMENT_BLOCKED;
}

uint32_t slide_pick(const struct firmware_memory_map *map, const struct slide_request *request,
                    uint64_t random, uint64_t *slide_out)
{
    if (request->start > request->end)
        return 0;
    uint32_t count = 0;
    for (uint32_t step = 1; step <= SLIDE_STEPS; step++)
        count += (uint32_t)slide_fits(map, request, step * SLIDE_STEP);
    if (count == 0)
        return 0;
    // 64 random bits over at most 255 choices: no choice is more likely than
    // another by more than one part in 2^56.
    uint32_t chosen = (uint32_t)(random % count);
    for (uint32_t step = 1; step <= SLIDE_STEPS; step++) {
        if (!slide_fits(map, request, step * SLIDE_STEP))
            continue;
        if (chosen == 0) {
            *slide_out = step * SLIDE_STEP;
            break;
        }
        chosen--;
    }
    return count;
}

uint64_t slide_virtual(uint64_t random)
{
    return (1 + random % SLIDE_STEPS) * SLIDE_STEP_ARM64;
}

// mach-o/reloc.h, relocation_info: r_address, then r_symbolnum:24, r_pcrel:1,
// r_length:2, r_extern:1, r_type:4.
#define RECORD_BYTES 8u
#define RECORD_PCREL(word) (((word) >> 24) & 1u)
#define RECORD_LENGTH(word) (((word) >> 25) & 3u)
#define RECORD_EXTERN(word) (((word) >> 27) & 1u)
#define RECORD_TYPE(word) ((word) >> 28)

static uint32_t record32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint64_t record64(const uint8_t *p)
{
    return (uint64_t)record32(p) | ((uint64_t)record32(p + 4) << 32);
}

// The physical address, at the image's present slide, of the place a record
// names. r_address is signed and counts from the first writable segment.
static uint64_t record_place(const struct kernel_image *image, const uint8_t *record)
{
    uint64_t vaddr = image->records_base + (uint64_t)(int64_t)(int32_t)record32(record);
    return vaddr - image->base_vaddr + image->base_paddr;
}

int slide_records_check(const uint8_t *data, uint64_t size, const struct kernel_image *image)
{
    if (image->records_count == 0 || image->slide != 0)
        return -1;
    if (image->records_offset > size ||
        (uint64_t)image->records_count * RECORD_BYTES > size - image->records_offset)
        return -1;
    uint64_t span = image->end_paddr - image->base_paddr;
    const struct image_segment *last = &image->segments[0];
    for (uint32_t i = 0; i < image->records_count; i++) {
        const uint8_t *record = data + image->records_offset + (uint64_t)i * RECORD_BYTES;
        uint32_t word = record32(record + 4);
        // X86_64_RELOC_UNSIGNED of a local address: nothing to look up.
        if (RECORD_TYPE(word) != 0 || RECORD_EXTERN(word) != 0 || RECORD_PCREL(word) != 0)
            return -1;
        uint32_t length = RECORD_LENGTH(word);
        if (length != 2 && length != 3)
            return -1;
        uint64_t bytes = 1ull << length;
        uint64_t place = record_place(image, record);
        if (place < last->paddr || place - last->paddr > last->file_size ||
            bytes > last->file_size - (place - last->paddr)) {
            const struct image_segment *found = 0;
            for (uint32_t j = 0; j < image->segment_count && found == 0; j++) {
                const struct image_segment *seg = &image->segments[j];
                if (place >= seg->paddr && place - seg->paddr <= seg->file_size &&
                    bytes <= seg->file_size - (place - seg->paddr))
                    found = seg;
            }
            if (found == 0)
                return -1;
            last = found;
        }
        const uint8_t *at = data + last->file_offset + (place - last->paddr);
        // Eight bytes hold an address the kernel runs at; four hold a
        // physical one, for the code that runs before paging is on.
        uint64_t value = length == 3 ? record64(at) : record32(at);
        uint64_t origin = length == 3 ? image->base_vaddr : image->base_paddr;
        if (value < origin || value - origin > span)
            return -1;
    }
    return 0;
}

void slide_image(struct kernel_image *image, uint64_t slide)
{
    for (uint32_t i = 0; i < image->segment_count; i++)
        image->segments[i].paddr += slide;
    image->entry_paddr += slide;
    image->base_paddr += slide;
    image->end_paddr += slide;
    if (image->from_fileset) {
        image->kc_hdrs_paddr += slide;
        image->prelink_paddr += slide;
        image->linkedit_paddr += slide;
    }
    image->slide += slide;
}

void slide_rebase(const uint8_t *data, const struct kernel_image *image, uint8_t *memory,
                  uint64_t memory_paddr)
{
    uint64_t slide = image->slide;
    for (uint32_t i = 0; i < image->records_count; i++) {
        const uint8_t *record = data + image->records_offset + (uint64_t)i * RECORD_BYTES;
        uint8_t *at = memory + (record_place(image, record) - memory_paddr);
        uint32_t bytes = 1u << RECORD_LENGTH(record32(record + 4));
        uint64_t value = (bytes == 8 ? record64(at) : record32(at)) + slide;
        for (uint32_t b = 0; b < bytes; b++)
            at[b] = (uint8_t)(value >> (8 * b));
    }
}
