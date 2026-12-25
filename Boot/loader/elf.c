// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors
#include "kernelimg.h"

static uint16_t rd16(const uint8_t *p)
{
    return (uint16_t)(p[0] | ((uint16_t)p[1] << 8));
}

static uint32_t rd32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint64_t rd64(const uint8_t *p)
{
    return (uint64_t)rd32(p) | ((uint64_t)rd32(p + 4) << 32);
}

int parse_elf(const uint8_t *data, uint64_t size, struct kernel_image *image)
{
    if (size < 64 || data[0] != 0x7f || data[1] != 'E' || data[2] != 'L' || data[3] != 'F')
        return -1;
    if (data[4] != 2 || data[5] != 1)
        return -1;
    // ET_EXEC: the loader copies segments to fixed addresses and applies no
    // relocations, so a relocatable object or shared object cannot run.
    if (rd16(data + 16) != 2 || rd16(data + 18) != ELF_MACHINE)
        return -1;

    uint64_t phoff = rd64(data + 32);
    uint16_t phentsize = rd16(data + 54);
    uint16_t phnum = rd16(data + 56);
    uint64_t entry = rd64(data + 24);

    if (phoff == 0 || phnum == 0 || phnum > MAX_ELF_PHDRS || phentsize < 56)
        return -1;
    if (phoff > size || (uint64_t)phnum * phentsize > size - phoff)
        return -1;

    uint64_t min_addr = UINT64_MAX;
    uint64_t max_addr = 0;

    for (uint16_t i = 0; i < phnum; i++) {
        const uint8_t *ph = data + phoff + (uint64_t)i * phentsize;
        uint32_t p_type = rd32(ph);
        if (p_type != 1)
            continue;
        uint64_t p_offset = rd64(ph + 8);
        uint64_t p_vaddr = rd64(ph + 16);
        uint64_t p_paddr = rd64(ph + 24);
        uint64_t p_filesz = rd64(ph + 32);
        uint64_t p_memsz = rd64(ph + 40);

        if (p_memsz == 0)
            continue;
        // ELF test kernels link VA = PA (S04): the loader copies each segment
        // to its address and jumps to e_entry with the MMU off, so a segment
        // whose physical address differs from its virtual one cannot run.
        if (p_paddr != 0 && p_paddr != p_vaddr)
            return -1;
        uint64_t target = p_vaddr;
        if (p_filesz > p_memsz)
            return -1;
        if (p_offset > size || p_filesz > size - p_offset)
            return -1;
        if (p_memsz > UINT64_MAX - target)
            return -1;
        // S04 places the x86_64 kernel below 4 GB for boot_args' 32-bit fields.
        if (ELF_BELOW_4G && (target >= PHYS_LIMIT_32 || p_memsz > PHYS_LIMIT_32 - target))
            return -1;
        if (image->segment_count >= MAX_SEGMENTS)
            return -1;
        // Two segments copied to the same pages would overwrite each other.
        for (uint32_t j = 0; j < image->segment_count; j++) {
            const struct image_segment *other = &image->segments[j];
            if (target < other->paddr + other->mem_size && other->paddr < target + p_memsz)
                return -1;
        }
        if (target < min_addr)
            min_addr = target;
        if (target + p_memsz > max_addr)
            max_addr = target + p_memsz;
        struct image_segment *seg = &image->segments[image->segment_count++];
        seg->paddr = target;
        seg->file_offset = p_offset;
        seg->file_size = p_filesz;
        seg->mem_size = p_memsz;
    }

    // With VA = PA the entry is a physical address; it must lie in bytes the
    // file supplies, not in a gap or a zero-filled tail (as macho.c checks).
    int entry_loaded = 0;
    for (uint32_t i = 0; i < image->segment_count; i++) {
        const struct image_segment *seg = &image->segments[i];
        if (entry >= seg->paddr && entry - seg->paddr < seg->file_size)
            entry_loaded = 1;
    }
    if (!entry_loaded)
        return -1;

    image->kind = KERNEL_ELF;
    image->entry_paddr = entry;
    image->base_paddr = min_addr;
    image->base_vaddr = min_addr;
    image->end_paddr = max_addr;
    return 0;
}
