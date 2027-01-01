/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef NORNVRAMCONTROLLER_H
#define NORNVRAMCONTROLLER_H

#include <IOKit/IOLocks.h>
#include <IOKit/IOMemoryDescriptor.h>
#include <IOKit/nvram/IONVRAMController.h>

#include "../include/cfi_flash.h"
#include "../include/nvram_flash.h"

/*
 * The board's variable store (Docs/design/platform-nvram.md, section 6): the
 * NVRAM banks of the NOR flash, each one erase block or more, written for
 * xnu's IODTNVRAM the way its V3 handler asks a "raw" controller to: bytes
 * appended into erased space, bits cleared in place, and a bank erased when
 * the store moves to it. The loader hands the kernel a copy of the current
 * bank in /chosen; this driver is what makes a change last.
 */
class NORNVRAMController : public IONVRAMController {
    OSDeclareDefaultStructors(NORNVRAMController);

    IOMemoryMap *_map;
    volatile uint8_t *_base;
    IOLock *_lock; /* one command sequence on the flash at a time */
    struct cfi_flash _flash;
    uint32_t _bankSize;
    uint32_t _bankCount;
    uint32_t _bank; /* the one read, write and eraseBank work on */

    static uint32_t read32(void *context, uint64_t offset);
    static void write32(void *context, uint64_t offset, uint32_t value);
    static void delay(void *context, uint32_t microseconds);

  public:
    virtual bool start(IOService *provider) override;
    virtual void free(void) override;

    virtual IOReturn select(uint32_t bank) override;
    virtual IOReturn eraseBank(void) override;
    virtual IOReturn read(IOByteCount offset, UInt8 *buffer, IOByteCount length) override;
    virtual IOReturn write(IOByteCount offset, UInt8 *buffer, IOByteCount length) override;
};

#endif /* NORNVRAMCONTROLLER_H */
