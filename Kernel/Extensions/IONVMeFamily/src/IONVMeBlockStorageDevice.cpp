/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include <IOKit/IOKitKeys.h>
#include <IOKit/IOLib.h>
#include <IOKit/storage/IOStorageDeviceCharacteristics.h>
#include <IOKit/storage/IOStorageProtocolCharacteristics.h>

#include "IONVMeBlockStorageDevice.h"

#define super IOBlockStorageDevice
OSDefineMetaClassAndStructors(IONVMeBlockStorageDevice, IOBlockStorageDevice);

IONVMeBlockStorageDevice *
IONVMeBlockStorageDevice::withNamespace(IONVMeController *controller, uint32_t nsid,
                                        const struct nvme_namespace_info *info)
{
    IONVMeBlockStorageDevice *me = new IONVMeBlockStorageDevice;

    if (!me)
        return NULL;
    me->_controller = controller;
    me->_nsid = nsid;
    me->_namespace = *info;
    if (!me->init(NULL) || !me->publishProperties()) {
        me->release();
        return NULL;
    }
    return me;
}

static void setString(OSDictionary *dictionary, const char *key, const char *value)
{
    OSString *string = OSString::withCString(value);

    if (string)
        dictionary->setObject(key, string);
    OSSafeReleaseNULL(string);
}

/* What IOStorageFamily and its clients look up (IOStorage*Characteristics.h). */
bool IONVMeBlockStorageDevice::publishProperties(void)
{
    const struct nvme_controller_info *info = _controller->info();
    OSDictionary *protocol = OSDictionary::withCapacity(2);
    OSDictionary *device = OSDictionary::withCapacity(5);
    OSDictionary *features = OSDictionary::withCapacity(2);
    bool ok = protocol && device && features;

    if (ok) {
        setString(protocol, kIOPropertyPhysicalInterconnectTypeKey,
                  kIOPropertyPhysicalInterconnectTypePCIExpress);
        setString(protocol, kIOPropertyPhysicalInterconnectLocationKey, kIOPropertyInternalKey);
        setString(device, kIOPropertyProductNameKey, info->model);
        setString(device, kIOPropertyProductRevisionLevelKey, info->firmware);
        setString(device, kIOPropertyProductSerialNumberKey, info->serial);
        setString(device, kIOPropertyMediumTypeKey, kIOPropertyMediumTypeSolidStateKey);
        if (OSNumber *size = OSNumber::withNumber(_namespace.physical_block, 32)) {
            device->setObject(kIOPropertyPhysicalBlockSizeKey, size);
            size->release();
        }
        features->setObject(kIOStorageFeatureForceUnitAccess, kOSBooleanTrue);
        if (info->dataset_management)
            features->setObject(kIOStorageFeatureUnmap, kOSBooleanTrue);
        setProperty(kIOPropertyProtocolCharacteristicsKey, protocol);
        setProperty(kIOPropertyDeviceCharacteristicsKey, device);
        setProperty(kIOStorageFeaturesKey, features);
        setProperty(kIOMaximumByteCountReadKey, _controller->maxTransfer(), 64);
        setProperty(kIOMaximumByteCountWriteKey, _controller->maxTransfer(), 64);
        setProperty(kIOMinimumSegmentAlignmentByteCountKey, 4, 64);
        setProperty(kIOMaximumSegmentAddressableBitCountKey, 64, 64);
        setProperty("Namespace", _nsid, 32);
    }
    OSSafeReleaseNULL(protocol);
    OSSafeReleaseNULL(device);
    OSSafeReleaseNULL(features);
    return ok;
}

IOReturn IONVMeBlockStorageDevice::doAsyncReadWrite(IOMemoryDescriptor *buffer, UInt64 block,
                                                    UInt64 nblks, IOStorageAttributes *attributes,
                                                    IOStorageCompletion *completion)
{
    if (block > _namespace.blocks || nblks > _namespace.blocks - block)
        return kIOReturnBadArgument;
    return _controller->readWrite(_nsid, _namespace.block_shift, buffer, block, nblks, attributes,
                                  completion);
}

IOReturn IONVMeBlockStorageDevice::doSynchronize(UInt64, UInt64, IOStorageSynchronizeOptions)
{
    /* A flush covers the namespace. It serves as a barrier too. */
    return _controller->flush(_nsid);
}

IOReturn IONVMeBlockStorageDevice::doUnmap(IOBlockStorageDeviceExtent *extents, UInt32 extentsCount,
                                           IOStorageUnmapOptions)
{
    if (!_controller->info()->dataset_management)
        return kIOReturnUnsupported;
    return _controller->deallocate(_nsid, _namespace.blocks, extents, extentsCount);
}

IOReturn IONVMeBlockStorageDevice::doEjectMedia(void)
{
    return kIOReturnUnsupported;
}

IOReturn IONVMeBlockStorageDevice::doFormatMedia(UInt64)
{
    return kIOReturnUnsupported;
}

UInt32 IONVMeBlockStorageDevice::doGetFormatCapacities(UInt64 *capacities,
                                                       UInt32 capacitiesMaxCount) const
{
    if (capacities && capacitiesMaxCount > 0)
        capacities[0] = _namespace.blocks << _namespace.block_shift;
    return 1;
}

char *IONVMeBlockStorageDevice::getVendorString(void)
{
    /* The model number has the vendor's name in it. */
    return const_cast<char *>("");
}

char *IONVMeBlockStorageDevice::getProductString(void)
{
    return const_cast<char *>(_controller->info()->model);
}

char *IONVMeBlockStorageDevice::getRevisionString(void)
{
    return const_cast<char *>(_controller->info()->firmware);
}

char *IONVMeBlockStorageDevice::getAdditionalDeviceInfoString(void)
{
    return const_cast<char *>("");
}

IOReturn IONVMeBlockStorageDevice::reportBlockSize(UInt64 *blockSize)
{
    *blockSize = 1ull << _namespace.block_shift;
    return kIOReturnSuccess;
}

IOReturn IONVMeBlockStorageDevice::reportEjectability(bool *isEjectable)
{
    *isEjectable = false;
    return kIOReturnSuccess;
}

IOReturn IONVMeBlockStorageDevice::reportMaxValidBlock(UInt64 *maxBlock)
{
    *maxBlock = _namespace.blocks - 1;
    return kIOReturnSuccess;
}

IOReturn IONVMeBlockStorageDevice::reportMediaState(bool *mediaPresent, bool *changedState)
{
    *mediaPresent = true;
    if (changedState)
        *changedState = false;
    return kIOReturnSuccess;
}

IOReturn IONVMeBlockStorageDevice::reportRemovability(bool *isRemovable)
{
    *isRemovable = false;
    return kIOReturnSuccess;
}

IOReturn IONVMeBlockStorageDevice::reportWriteProtection(bool *isWriteProtected)
{
    *isWriteProtected = false;
    return kIOReturnSuccess;
}

IOReturn IONVMeBlockStorageDevice::getWriteCacheState(bool *enabled)
{
    *enabled = _controller->writeCache();
    return kIOReturnSuccess;
}

IOReturn IONVMeBlockStorageDevice::setWriteCacheState(bool enabled)
{
    return _controller->setWriteCache(enabled);
}
