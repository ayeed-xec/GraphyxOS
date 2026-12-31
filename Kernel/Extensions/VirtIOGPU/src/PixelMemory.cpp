/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "VirtIOGPUFramebuffer.h"

#define super OSObject

OSDefineMetaClassAndStructors(PixelMemory, OSObject)

    /* Zeroed: what is not drawn yet is black, and nobody's old data. */
    PixelMemory *PixelMemory::withSize(UInt32 width, UInt32 height)
{
    PixelMemory *memory = OSTypeAlloc(PixelMemory);
    const IOByteCount length = (IOByteCount)width * height * 4;
    struct vgpu_entry *entry;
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
    memory->fresh = true;
    memory->pixels = IOBufferMemoryDescriptor::inTaskWithOptions(
        kernel_task, kIODirectionInOut | kIOMemoryKernelUserShared, round_page(length), page_size);
    if (!memory->pixels) {
        memory->release();
        return NULL;
    }
    for (offset = 0; offset < length; offset += piece, count++) {
        if (memory->pixels->getPhysicalSegment(offset, &piece, kIOMemoryMapperNone) == 0 ||
            piece == 0 || count == VGPU_MAX_ENTRIES) {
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
        entry->bus = memory->pixels->getPhysicalSegment(offset, &piece, kIOMemoryMapperNone);
        piece = IOMin(piece, length - offset);
        entry->length = (UInt32)piece;
        entry->zero = 0;
    }
    memory->entryCount = count;
    memory->entriesBus = memory->entries->getPhysicalSegment(0, NULL, kIOMemoryMapperNone);
    return memory;
}

void PixelMemory::free()
{
    OSSafeReleaseNULL(pixels);
    OSSafeReleaseNULL(entries);
    super::free();
}
