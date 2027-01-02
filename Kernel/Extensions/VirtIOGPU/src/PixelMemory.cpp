/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "VirtIOGPUFramebuffer.h"

#define super OSObject

OSDefineMetaClassAndStructors(PixelMemory, OSObject)

    /* Zeroed: what is not drawn yet is black, and nobody's old data. */
    PixelMemory *PixelMemory::withSize(UInt32 width, UInt32 height, bool drawnInPlace)
{
    PixelMemory *memory = OSTypeAlloc(PixelMemory);
    const IOByteCount length = (IOByteCount)width * height * 4;
    struct vgpu_entry *entry;
    IOBufferMemoryDescriptor *read;
    IOByteCount offset, piece;
    UInt32 count = 0;

    if (!memory)
        return NULL;
    if (!memory->init()) {
        memory->release();
        return NULL;
    }
    memory->width = width;
    memory->height = height;
    memory->pixels = IOBufferMemoryDescriptor::inTaskWithOptions(
        kernel_task, kIODirectionInOut | kIOMemoryKernelUserShared, round_page(length), page_size);
    if (drawnInPlace)
        memory->sent = IOBufferMemoryDescriptor::inTaskWithOptions(kernel_task, kIODirectionOut,
                                                                   round_page(length), page_size);
    if (!memory->pixels || (drawnInPlace && !memory->sent)) {
        memory->release();
        return NULL;
    }
    if (drawnInPlace)
        bzero(memory->sent->getBytesNoCopy(), round_page(length));
    read = drawnInPlace ? memory->sent : memory->pixels;
    for (offset = 0; offset < length; offset += piece, count++) {
        if (read->getPhysicalSegment(offset, &piece, kIOMemoryMapperNone) == 0 || piece == 0 ||
            count == VGPU_MAX_ENTRIES) {
            memory->release();
            return NULL;
        }
    }
    memory->entries = IOBufferMemoryDescriptor::inTaskWithPhysicalMask(
        kernel_task, kIODirectionOut | kIOMemoryPhysicallyContiguous | kIOMemoryMapperNone,
        count * sizeof(struct vgpu_entry), ~(mach_vm_address_t)PAGE_MASK);
    if (!memory->entries) {
        memory->release();
        return NULL;
    }
    entry = (struct vgpu_entry *)memory->entries->getBytesNoCopy();
    for (offset = 0; offset < length; offset += piece, entry++) {
        entry->bus = read->getPhysicalSegment(offset, &piece, kIOMemoryMapperNone);
        piece = IOMin(piece, length - offset);
        entry->length = (UInt32)piece;
        entry->zero = 0;
    }
    memory->entryCount = count;
    memory->entriesBus = memory->entries->getPhysicalSegment(0, NULL, kIOMemoryMapperNone);
    return memory;
}

/* Eight pixels are compared at a time. */
enum { kBlockWords = 4, kBlockPixels = 8 };

static inline bool same(const UInt64 *a, const UInt64 *b)
{
    return ((a[0] ^ b[0]) | (a[1] ^ b[1]) | (a[2] ^ b[2]) | (a[3] ^ b[3])) == 0;
}

/*
 * What changed, from the first to the last of it, goes to what the device reads.
 * Somebody may draw meanwhile: the device gets what was copied, so the next
 * comparison is with what it really has. Not while it may be reading.
 */
bool PixelMemory::copyChanges(struct vgpu_rect *changed)
{
    const UInt64 *from = (const UInt64 *)pixels->getBytesNoCopy();
    UInt64 *to = (UInt64 *)sent->getBytesNoCopy();
    /* The memory ends with a page, so the last block is whole. */
    const size_t count = ((size_t)width * height + kBlockPixels - 1) / kBlockPixels;
    size_t first = 0, last = count - 1;
    UInt32 bottom;

    while (first < count && same(from + first * kBlockWords, to + first * kBlockWords))
        first++;
    if (first == count)
        return false;
    while (last > first && same(from + last * kBlockWords, to + last * kBlockWords))
        last--;
    memcpy(to + first * kBlockWords, from + first * kBlockWords,
           (last - first + 1) * kBlockWords * sizeof(*to));
    bottom = IOMin((UInt32)((last * kBlockPixels + kBlockPixels - 1) / width), height - 1);
    changed->x = 0;
    changed->y = IOMin((UInt32)(first * kBlockPixels / width), bottom);
    changed->width = width;
    changed->height = bottom - changed->y + 1;
    return true;
}

void PixelMemory::free()
{
    OSSafeReleaseNULL(pixels);
    OSSafeReleaseNULL(sent);
    OSSafeReleaseNULL(entries);
    super::free();
}
