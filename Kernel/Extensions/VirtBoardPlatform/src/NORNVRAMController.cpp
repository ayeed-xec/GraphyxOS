/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include <IOKit/IOLib.h>

#include "NORNVRAMController.h"

#define super IONVRAMController
OSDefineMetaClassAndStructors(NORNVRAMController, IONVRAMController);

uint32_t NORNVRAMController::read32(void *context, uint64_t offset)
{
    return *(volatile uint32_t *)(((NORNVRAMController *)context)->_base + offset);
}

void NORNVRAMController::write32(void *context, uint64_t offset, uint32_t value)
{
    *(volatile uint32_t *)(((NORNVRAMController *)context)->_base + offset) = value;
}

/* Called with _lock held, from a thread: short waits spin, long ones sleep. */
void NORNVRAMController::delay(void *context, uint32_t microseconds)
{
    (void)context;
    if (microseconds < 1000)
        IODelay(microseconds);
    else
        IOSleep((microseconds + 999) / 1000);
}

static IOReturn status(int error)
{
    switch (error) {
    case CFI_FLASH_OK:
        return kIOReturnSuccess;
    case CFI_FLASH_RANGE:
        return kIOReturnBadArgument;
    case CFI_FLASH_NEEDS_ERASE:
        return kIOReturnNotWritable;
    case CFI_FLASH_TIMEOUT:
        return kIOReturnTimeout;
    case CFI_FLASH_LOCKED:
        return kIOReturnLockedWrite;
    case CFI_FLASH_NOT_CFI:
    case CFI_FLASH_GEOMETRY:
        return kIOReturnUnsupported;
    default:
        return kIOReturnIOError;
    }
}

static bool number(IOService *provider, const char *name, unsigned int length, uint64_t *value)
{
    OSData *data = OSDynamicCast(OSData, provider->getProperty(name));

    if (!data || data->getLength() != length)
        return false;
    *value = 0;
    memcpy(value, data->getBytesNoCopy(), length); /* little-endian, as the tree is */
    return true;
}

bool NORNVRAMController::start(IOService *provider)
{
    const struct cfi_flash_io io = {this, read32, write32, delay};
    uint64_t offset = 0, size = 0, bank = 0;
    int error;

    if (!super::start(provider))
        return false;
    _lock = IOLockAlloc();
    _map = provider->mapDeviceMemoryWithIndex(0, kIOMapInhibitCache);
    if (!_lock || !_map) {
        IOLog("NORNVRAMController: cannot map the flash\n");
        return false;
    }
    _base = (volatile uint8_t *)_map->getVirtualAddress();
    if (!number(provider, "nvram-offset", sizeof(uint64_t), &offset) ||
        !number(provider, "nvram-size", sizeof(uint64_t), &size) ||
        !number(provider, "bank-size", sizeof(uint32_t), &bank) || bank == 0 || size % bank != 0 ||
        size / bank < 2 || size / bank > 0xffffffffull || offset > _map->getLength() ||
        size > _map->getLength() - offset) {
        IOLog("NORNVRAMController: the device tree does not describe the banks\n");
        return false;
    }
    error = cfi_flash_probe(&_flash, &io, offset, size);
    if (error != CFI_FLASH_OK || bank % _flash.block_size != 0) {
        IOLog("NORNVRAMController: no flash the banks fit (error %d, block %u bytes)\n", error,
              _flash.block_size);
        return false;
    }
    _bankSize = (uint32_t)bank;
    _bankCount = (uint32_t)(size / bank);
    IOLog("NORNVRAMController: %u banks of %u bytes, erase block %u bytes\n", _bankCount, _bankSize,
          _flash.block_size);
    /* IONVRAMController hands this to the platform expert, which gives it to
     * IODTNVRAM and publishes the IONVRAM resource. */
    registerService();
    return true;
}

void NORNVRAMController::free(void)
{
    OSSafeReleaseNULL(_map);
    if (_lock) {
        IOLockFree(_lock);
        _lock = NULL;
    }
    super::free();
}

IOReturn NORNVRAMController::select(uint32_t bank)
{
    if (bank >= _bankCount)
        return kIOReturnBadArgument;
    IOLockLock(_lock);
    _bank = bank;
    IOLockUnlock(_lock);
    return kIOReturnSuccess;
}

IOReturn NORNVRAMController::eraseBank(void)
{
    int error = CFI_FLASH_OK;

    IOLockLock(_lock);
    const uint64_t base = (uint64_t)_bank * _bankSize;
    for (uint32_t at = 0; at < _bankSize && error == CFI_FLASH_OK; at += _flash.block_size)
        error = cfi_flash_erase_block(&_flash, base + at);
    IOLockUnlock(_lock);
    if (error != CFI_FLASH_OK)
        IOLog("NORNVRAMController: erasing bank %u failed (error %d)\n", _bank, error);
    return status(error);
}

IOReturn NORNVRAMController::read(IOByteCount offset, UInt8 *buffer, IOByteCount length)
{
    int error;

    if (!buffer || offset > _bankSize || length > _bankSize - offset)
        return kIOReturnBadArgument;
    IOLockLock(_lock);
    error = cfi_flash_read(&_flash, (uint64_t)_bank * _bankSize + offset, buffer, length);
    IOLockUnlock(_lock);
    return status(error);
}

IOReturn NORNVRAMController::write(IOByteCount offset, UInt8 *buffer, IOByteCount length)
{
    int error;

    if (!buffer || offset > _bankSize || length > _bankSize - offset)
        return kIOReturnBadArgument;
    IOLockLock(_lock);
    error = cfi_flash_program(&_flash, (uint64_t)_bank * _bankSize + offset, buffer, length);
    IOLockUnlock(_lock);
    if (error != CFI_FLASH_OK)
        IOLog("NORNVRAMController: writing %llu bytes at %llu of bank %u failed (error %d)\n",
              (unsigned long long)length, (unsigned long long)offset, _bank, error);
    return status(error);
}
