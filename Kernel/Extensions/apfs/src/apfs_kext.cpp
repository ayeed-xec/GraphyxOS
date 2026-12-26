/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The extension's IOKit side. It matches the IOBSD resource, and the kernel does not look for a
 * root until everything that matches it has started: the file system is registered by then.
 */

#include <IOKit/IOLib.h>
#include <IOKit/IOService.h>

#include "apfs_module.h"

class APFSFileSystem : public IOService {
    OSDeclareDefaultStructors(APFSFileSystem);

  public:
    bool start(IOService *provider) override;
    void stop(IOService *provider) override;

  private:
    vfstable_t table;
};

#define super IOService
OSDefineMetaClassAndStructors(APFSFileSystem, IOService);

bool APFSFileSystem::start(IOService *provider)
{
    errno_t error;

    if (!super::start(provider))
        return false;
    error = vfs_fsadd(&apfs_fsentry, &table);
    if (error != 0) {
        IOLog("apfs: the file system is not registered (%d)\n", error);
        super::stop(provider);
        return false;
    }
    registerService();
    return true;
}

void APFSFileSystem::stop(IOService *provider)
{
    /* A mounted volume keeps the operations in use, and the extension loaded with them. */
    if (table != NULL && vfs_fsremove(table) != 0) {
        IOLog("apfs: still mounted\n");
        retain();
    }
    table = NULL;
    super::stop(provider);
}

extern "C" kern_return_t apfs_start(struct kmod_info *, void *);
extern "C" kern_return_t apfs_stop(struct kmod_info *, void *);

extern "C" kern_return_t apfs_start(struct kmod_info *, void *)
{
    return apfs_locks_init() == 0 ? KERN_SUCCESS : KERN_RESOURCE_SHORTAGE;
}

extern "C" kern_return_t apfs_stop(struct kmod_info *, void *)
{
    apfs_locks_free();
    return KERN_SUCCESS;
}
