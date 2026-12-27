/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The extension's IOKit side. It matches the IOBSD resource, as the other file systems do, so
 * that it is there for the first process.
 */

#include <IOKit/IOLib.h>
#include <IOKit/IOService.h>

#include "tmpfs_module.h"

class TemporaryFileSystem : public IOService {
    OSDeclareDefaultStructors(TemporaryFileSystem);

  public:
    bool start(IOService *provider) override;
    void stop(IOService *provider) override;

  private:
    vfstable_t table;
};

#define super IOService
OSDefineMetaClassAndStructors(TemporaryFileSystem, IOService);

bool TemporaryFileSystem::start(IOService *provider)
{
    errno_t error;

    if (!super::start(provider))
        return false;
    error = vfs_fsadd(&tmpfs_fsentry, &table);
    if (error != 0) {
        IOLog("tmpfs: the file system is not registered (%d)\n", error);
        super::stop(provider);
        return false;
    }
    registerService();
    return true;
}

void TemporaryFileSystem::stop(IOService *provider)
{
    /* A mounted volume keeps the operations in use, and the extension loaded with them. */
    if (table != NULL && vfs_fsremove(table) != 0) {
        IOLog("tmpfs: still mounted\n");
        retain();
    }
    table = NULL;
    super::stop(provider);
}

extern "C" kern_return_t tmpfs_start(struct kmod_info *, void *);
extern "C" kern_return_t tmpfs_stop(struct kmod_info *, void *);

extern "C" kern_return_t tmpfs_start(struct kmod_info *, void *)
{
    return tmpfs_locks_init() == 0 ? KERN_SUCCESS : KERN_RESOURCE_SHORTAGE;
}

extern "C" kern_return_t tmpfs_stop(struct kmod_info *, void *)
{
    tmpfs_locks_free();
    return KERN_SUCCESS;
}
