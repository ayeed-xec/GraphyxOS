/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* The tables of operations: of files, directories and links, and of a device or FIFO on APFS. */

#include <sys/param.h>

#include <sys/errno.h>
#include <sys/namei.h>
#include <sys/systm.h>
#include <sys/unistd.h>
#include <sys/vnode_if.h>

#include <miscfs/fifofs/fifo.h>
#include <miscfs/specfs/specdev.h>

#include "apfs_vfs.h"

typedef int (*vnop_t)(void *);

/* What macOS answers (probes M.1). */
static int apfs_vnop_pathconf(struct vnop_pathconf_args *ap)
{
    const struct apfs_mounted *m = apfs_node_of(ap->a_vp)->mounted;
    const int folds = (m->volume.incompat_flags & APFS_INCOMPAT_CASE_INSENSITIVE) != 0;

    switch (ap->a_name) {
    case _PC_LINK_MAX:
        *ap->a_retval = 32767;
        break;
    case _PC_NAME_MAX:
    case _PC_NAME_CHARS_MAX:
    case _PC_SYMLINK_MAX:
        *ap->a_retval = 255;
        break;
    case _PC_PATH_MAX:
        *ap->a_retval = PATH_MAX;
        break;
    case _PC_PIPE_BUF:
        *ap->a_retval = PIPE_BUF;
        break;
    case _PC_CHOWN_RESTRICTED:
    case _PC_NO_TRUNC:
        *ap->a_retval = 200112;
        break;
    case _PC_CASE_SENSITIVE:
        *ap->a_retval = !folds;
        break;
    case _PC_CASE_PRESERVING:
    case _PC_EXTENDED_SECURITY_NP:
    case _PC_2_SYMLINKS:
    case _PC_ALLOC_SIZE_MIN:
    case _PC_ASYNC_IO:
        *ap->a_retval = 1;
        break;
    case _PC_AUTH_OPAQUE_NP:
    case _PC_PRIO_IO:
    case _PC_SYNC_IO:
        *ap->a_retval = 0;
        break;
    case _PC_FILESIZEBITS:
    case _PC_XATTR_SIZE_BITS:
        *ap->a_retval = 56;
        break;
    case _PC_REC_MAX_XFER_SIZE:
        *ap->a_retval = 65536;
        break;
    case _PC_REC_INCR_XFER_SIZE:
    case _PC_REC_MIN_XFER_SIZE:
    case _PC_REC_XFER_ALIGN:
    case _PC_MIN_HOLE_SIZE:
        *ap->a_retval = 4096;
        break;
    default:
        return EINVAL;
    }
    return 0;
}

static int apfs_vnop_inactive(struct vnop_inactive_args *ap)
{
    apfs_node_inactive(ap->a_vp);
    return 0;
}

static int apfs_vnop_reclaim(struct vnop_reclaim_args *ap)
{
    apfs_node_reclaim(ap->a_vp);
    return 0;
}

static int apfs_vnop_nothing(void *ap)
{
    (void)ap;
    return 0;
}

static int apfs_vnop_select(struct vnop_select_args *ap)
{
    (void)ap;
    return 1;
}

static int apfsspec_close(struct vnop_close_args *ap)
{
    return spec_close(ap);
}

/* Operations that can need space and that a refusal has changed nothing for (apfs_room_make). */
#define WITH_ROOM(name, vnode)                                                                     \
    static int name##_with_room(struct vnop_##name##_args *ap)                                     \
    {                                                                                              \
        unsigned round = 0;                                                                        \
        int error;                                                                                 \
                                                                                                   \
        do                                                                                         \
            error = apfs_vnop_##name(ap);                                                          \
        while (apfs_room_make(apfs_node_of(ap->vnode)->mounted, error, &round));                   \
        return error;                                                                              \
    }
WITH_ROOM(create, a_dvp)
WITH_ROOM(mknod, a_dvp)
WITH_ROOM(mkdir, a_dvp)
WITH_ROOM(symlink, a_dvp)
WITH_ROOM(link, a_tdvp)
WITH_ROOM(rename, a_fdvp)
WITH_ROOM(renamex, a_fdvp)
WITH_ROOM(open, a_vp)
WITH_ROOM(setattr, a_vp)

/* A length that no file can have is refused whatever room there is. */
static int allocate_with_room(struct vnop_allocate_args *ap)
{
    unsigned round = 0;
    int error;

    do
        error = apfs_vnop_allocate(ap);
    while ((uint64_t)ap->a_length <= APFS_MAX_FILE &&
           apfs_room_make(apfs_node_of(ap->a_vp)->mounted, error, &round));
    return error;
}

/* A write goes on where it was when there was no more, unless the caller has all of it back. */
static int write_with_room(struct vnop_write_args *ap)
{
    unsigned round = 0;
    int error;

    do
        error = apfs_vnop_write(ap);
    while (uio_resid(ap->a_uio) > 0 &&
           apfs_room_make(apfs_node_of(ap->a_vp)->mounted, error, &round));
    return error;
}

int (**apfs_vnodeop_p)(void *);
int (**apfs_specop_p)(void *);
int (**apfs_fifoop_p)(void *);

#define OP(name, function) &vnop_##name##_desc, (vnop_t)(void *)(function)

/* What is not here is refused. */
static const struct vnodeopv_entry_desc vnodeop_entries[] = {
    {&vnop_default_desc, (vnop_t)(void *)vn_default_error},
    {OP(lookup, apfs_vnop_lookup)},
    {OP(create, create_with_room)},
    {OP(mknod, mknod_with_room)},
    {OP(open, open_with_room)},
    {OP(close, apfs_vnop_nothing)},
    {OP(getattr, apfs_vnop_getattr)},
    {OP(setattr, setattr_with_room)},
    {OP(read, apfs_vnop_read)},
    {OP(write, write_with_room)},
    {OP(ioctl, apfs_vnop_ioctl)},
    {OP(select, apfs_vnop_select)},
    {OP(revoke, nop_revoke)},
    {OP(mmap, apfs_vnop_mmap)},
    {OP(mnomap, apfs_vnop_mnomap)},
    {OP(fsync, apfs_vnop_fsync)},
    {OP(remove, apfs_vnop_remove)},
    {OP(link, link_with_room)},
    {OP(rename, rename_with_room)},
    {OP(renamex, renamex_with_room)},
    {OP(mkdir, mkdir_with_room)},
    {OP(rmdir, apfs_vnop_rmdir)},
    {OP(symlink, symlink_with_room)},
    {OP(readdir, apfs_vnop_readdir)},
    {OP(readlink, apfs_vnop_readlink)},
    {OP(inactive, apfs_vnop_inactive)},
    {OP(reclaim, apfs_vnop_reclaim)},
    {OP(strategy, apfs_vnop_strategy)},
    {OP(pathconf, apfs_vnop_pathconf)},
    {OP(allocate, allocate_with_room)},
    {OP(pagein, apfs_vnop_pagein)},
    {OP(pageout, apfs_vnop_pageout)},
    {OP(blktooff, apfs_vnop_blktooff)},
    {OP(offtoblk, apfs_vnop_offtoblk)},
    {OP(blockmap, apfs_vnop_blockmap)},
    {OP(getxattr, apfs_vnop_getxattr)},
    {OP(setxattr, apfs_vnop_setxattr)},
    {OP(removexattr, apfs_vnop_removexattr)},
    {OP(listxattr, apfs_vnop_listxattr)},
    {NULL, NULL},
};

static const struct vnodeopv_entry_desc specop_entries[] = {
    {&vnop_default_desc, (vnop_t)(void *)vn_default_error},
    {OP(lookup, spec_lookup)},
    {OP(open, spec_open)},
    {OP(close, apfsspec_close)},
    {OP(getattr, apfs_vnop_getattr)},
    {OP(setattr, setattr_with_room)},
    {OP(read, spec_read)},
    {OP(write, spec_write)},
    {OP(ioctl, spec_ioctl)},
    {OP(select, spec_select)},
    {OP(revoke, nop_revoke)},
    {OP(mmap, err_mmap)},
    {OP(fsync, spec_fsync)},
    {OP(inactive, apfs_vnop_inactive)},
    {OP(reclaim, apfs_vnop_reclaim)},
    {OP(strategy, spec_strategy)},
    {OP(pageout, err_pageout)},
    {OP(pathconf, spec_pathconf)},
    {OP(blktooff, apfs_vnop_blktooff)},
    {OP(offtoblk, apfs_vnop_offtoblk)},
    {OP(getxattr, apfs_vnop_getxattr)},
    {OP(setxattr, apfs_vnop_setxattr)},
    {OP(removexattr, apfs_vnop_removexattr)},
    {OP(listxattr, apfs_vnop_listxattr)},
    {NULL, NULL},
};

static const struct vnodeopv_entry_desc fifoop_entries[] = {
    {&vnop_default_desc, (vnop_t)(void *)vn_default_error},
    {OP(lookup, fifo_lookup)},
    {OP(open, fifo_open)},
    {OP(close, fifo_close)},
    {OP(getattr, apfs_vnop_getattr)},
    {OP(setattr, setattr_with_room)},
    {OP(read, fifo_read)},
    {OP(write, fifo_write)},
    {OP(ioctl, fifo_ioctl)},
    {OP(select, fifo_select)},
    {OP(revoke, nop_revoke)},
    {OP(mmap, err_mmap)},
    {OP(fsync, apfs_vnop_nothing)},
    {OP(inactive, apfs_vnop_inactive)},
    {OP(reclaim, apfs_vnop_reclaim)},
    {OP(pageout, err_pageout)},
    {OP(pathconf, fifo_pathconf)},
    {OP(blktooff, apfs_vnop_blktooff)},
    {OP(offtoblk, apfs_vnop_offtoblk)},
    {OP(getxattr, apfs_vnop_getxattr)},
    {OP(setxattr, apfs_vnop_setxattr)},
    {OP(removexattr, apfs_vnop_removexattr)},
    {OP(listxattr, apfs_vnop_listxattr)},
    {NULL, NULL},
};

struct vnodeopv_desc apfs_vnodeop_opv_desc = {&apfs_vnodeop_p, vnodeop_entries};
struct vnodeopv_desc apfs_specop_opv_desc = {&apfs_specop_p, specop_entries};
struct vnodeopv_desc apfs_fifoop_opv_desc = {&apfs_fifoop_p, fifoop_entries};
