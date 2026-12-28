/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef IONVME_BLOCK_STORAGE_DEVICE_H
#define IONVME_BLOCK_STORAGE_DEVICE_H

#include "IONVMeController.h"

/* A namespace, as the block device IOBlockStorageDriver drives. */
class IONVMeBlockStorageDevice : public IOBlockStorageDevice {
    OSDeclareDefaultStructors(IONVMeBlockStorageDevice);

    IONVMeController *_controller;
    uint32_t _nsid;
    struct nvme_namespace_info _namespace;

    bool publishProperties(void);

  public:
    static IONVMeBlockStorageDevice *withNamespace(IONVMeController *controller, uint32_t nsid,
                                                   const struct nvme_namespace_info *info);

    virtual IOReturn doAsyncReadWrite(IOMemoryDescriptor *buffer, UInt64 block, UInt64 nblks,
                                      IOStorageAttributes *attributes,
                                      IOStorageCompletion *completion) override;
    virtual IOReturn doSynchronize(UInt64 block, UInt64 nblks,
                                   IOStorageSynchronizeOptions options = 0) override;
    virtual IOReturn doUnmap(IOBlockStorageDeviceExtent *extents, UInt32 extentsCount,
                             IOStorageUnmapOptions options = 0) override;
    virtual IOReturn doEjectMedia(void) override;
    virtual IOReturn doFormatMedia(UInt64 byteCapacity) override;
    virtual UInt32 doGetFormatCapacities(UInt64 *capacities,
                                         UInt32 capacitiesMaxCount) const override;
    virtual char *getVendorString(void) override;
    virtual char *getProductString(void) override;
    virtual char *getRevisionString(void) override;
    virtual char *getAdditionalDeviceInfoString(void) override;
    virtual IOReturn reportBlockSize(UInt64 *blockSize) override;
    virtual IOReturn reportEjectability(bool *isEjectable) override;
    virtual IOReturn reportMaxValidBlock(UInt64 *maxBlock) override;
    virtual IOReturn reportMediaState(bool *mediaPresent, bool *changedState = 0) override;
    virtual IOReturn reportRemovability(bool *isRemovable) override;
    virtual IOReturn reportWriteProtection(bool *isWriteProtected) override;
    virtual IOReturn getWriteCacheState(bool *enabled) override;
    virtual IOReturn setWriteCacheState(bool enabled) override;
};

#endif /* IONVME_BLOCK_STORAGE_DEVICE_H */
