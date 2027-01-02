/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* The tables of operations: of a file, a directory and a link, and of a device or a FIFO. */

#include <sys/param.h>

#include <sys/errno.h>
#include <sys/systm.h>
#include <sys/unistd.h>
#include <sys/vnode_if.h>

#include <miscfs/fifofs/fifo.h>
#include <miscfs/specfs/specdev.h>

#include "tmpfs_vfs.h"

typedef int (*vnop_t)(void *);

static int tmpfs_vnop_nothing(void *ap)
{
    (void)ap;
    return 0;
}

static int tmpfs_vnop_select(struct vnop_select_args *ap)
{
    (void)ap;
    return 1;
}

static int tmpfs_vnop_pathconf(struct vnop_pathconf_args *ap)
{
    const struct tmpfs_node *node = tmpfs_node_of(ap->a_vp);

    switch (ap->a_name) {
    case _PC_LINK_MAX:
        *ap->a_retval = node->type == VDIR ? 1 : LINK_MAX;
        return 0;
    case _PC_NAME_MAX:
    case _PC_NAME_CHARS_MAX:
        *ap->a_retval = NAME_MAX;
        return 0;
    case _PC_PATH_MAX:
        *ap->a_retval = PATH_MAX;
        return 0;
    case _PC_PIPE_BUF:
        *ap->a_retval = PIPE_BUF;
        return 0;
    case _PC_CHOWN_RESTRICTED:
    case _PC_NO_TRUNC:
        *ap->a_retval = 200112;
        return 0;
    case _PC_CASE_PRESERVING:
        *ap->a_retval = 1;
        return 0;
    case _PC_CASE_SENSITIVE:
        *ap->a_retval = node->volume->naming.case_sensitive;
        return 0;
    case _PC_FILESIZEBITS:
    case _PC_XATTR_SIZE_BITS:
        *ap->a_retval = ap->a_name == _PC_FILESIZEBITS ? 64 : 18; /* 131072 needs 18 */
        return 0;
    case _PC_MIN_HOLE_SIZE:
        *ap->a_retval = (int)PAGE_SIZE;
        return 0;
    default:
        return EINVAL;
    }
}

/* The last user of the vnode is gone. */
static int tmpfs_vnop_inactive(struct vnop_inactive_args *ap)
{
    struct tmpfs_node *node = tmpfs_node_of(ap->a_vp);
    bool unnamed;

    lck_mtx_lock(node->leaf);
    unnamed = node->links == 0;
    lck_mtx_unlock(node->leaf);
    if (node->type == VREG) {
        lck_rw_lock_exclusive(node->lock);
        if (unnamed) {
            tmpfs_file_discard(node, ap->a_vp);
        }
        else {
            /* Space that was set aside past the end is for as long as the file is open. */
            lck_mtx_lock(node->leaf);
            if (tmpfs_store_end(&node->store) > node->size)
                tmpfs_store_truncate(&node->store, node->size);
            lck_mtx_unlock(node->leaf);
        }
        lck_rw_unlock_exclusive(node->lock);
    }
    if (unnamed)
        vnode_recycle(ap->a_vp);
    return 0;
}

static int tmpfs_vnop_reclaim(struct vnop_reclaim_args *ap)
{
    tmpfs_node_reclaim(ap->a_vp);
    return 0;
}

int (**tmpfs_vnodeop_p)(void *);
int (**tmpfs_specop_p)(void *);
int (**tmpfs_fifoop_p)(void *);

#define OP(name, function) &vnop_##name##_desc, (vnop_t)(void *)(function)

/* What is not here is answered with ENOTSUP. */
static const struct vnodeopv_entry_desc vnodeop_entries[] = {
    {&vnop_default_desc, (vnop_t)(void *)vn_default_error},
    {OP(lookup, tmpfs_vnop_lookup)},
    {OP(create, tmpfs_vnop_create)},
    {OP(mknod, tmpfs_vnop_mknod)},
    {OP(open, tmpfs_vnop_nothing)},
    {OP(close, tmpfs_vnop_nothing)},
    {OP(getattr, tmpfs_vnop_getattr)},
    {OP(setattr, tmpfs_vnop_setattr)},
    {OP(read, tmpfs_vnop_read)},
    {OP(write, tmpfs_vnop_write)},
    {OP(ioctl, tmpfs_vnop_ioctl)},
    {OP(select, tmpfs_vnop_select)},
    {OP(revoke, nop_revoke)},
    {OP(mmap, tmpfs_vnop_nothing)},
    {OP(mnomap, tmpfs_vnop_mnomap)},
    {OP(fsync, tmpfs_vnop_nothing)},
    {OP(remove, tmpfs_vnop_remove)},
    {OP(link, tmpfs_vnop_link)},
    {OP(rename, tmpfs_vnop_rename)},
    {OP(renamex, tmpfs_vnop_renamex)},
    {OP(mkdir, tmpfs_vnop_mkdir)},
    {OP(rmdir, tmpfs_vnop_rmdir)},
    {OP(symlink, tmpfs_vnop_symlink)},
    {OP(readdir, tmpfs_vnop_readdir)},
    {OP(readlink, tmpfs_vnop_readlink)},
    {OP(inactive, tmpfs_vnop_inactive)},
    {OP(reclaim, tmpfs_vnop_reclaim)},
    {OP(pathconf, tmpfs_vnop_pathconf)},
    {OP(allocate, tmpfs_vnop_allocate)},
    {OP(pagein, tmpfs_vnop_pagein)},
    {OP(pageout, tmpfs_vnop_pageout)},
    {OP(blktooff, tmpfs_vnop_blktooff)},
    {OP(offtoblk, tmpfs_vnop_offtoblk)},
    {OP(getxattr, tmpfs_vnop_getxattr)},
    {OP(setxattr, tmpfs_vnop_setxattr)},
    {OP(removexattr, tmpfs_vnop_removexattr)},
    {OP(listxattr, tmpfs_vnop_listxattr)},
    {NULL, NULL},
};

static const struct vnodeopv_entry_desc specop_entries[] = {
    {&vnop_default_desc, (vnop_t)(void *)vn_default_error},
    {OP(lookup, spec_lookup)},
    {OP(open, spec_open)},
    {OP(close, spec_close)},
    {OP(getattr, tmpfs_vnop_getattr)},
    {OP(setattr, tmpfs_vnop_setattr)},
    {OP(read, spec_read)},
    {OP(write, spec_write)},
    {OP(ioctl, spec_ioctl)},
    {OP(select, spec_select)},
    {OP(revoke, nop_revoke)},
    {OP(mmap, err_mmap)},
    {OP(fsync, spec_fsync)},
    {OP(inactive, tmpfs_vnop_inactive)},
    {OP(reclaim, tmpfs_vnop_reclaim)},
    {OP(strategy, spec_strategy)},
    {OP(pathconf, spec_pathconf)},
    {OP(blktooff, tmpfs_vnop_blktooff)},
    {OP(offtoblk, tmpfs_vnop_offtoblk)},
    {OP(getxattr, tmpfs_vnop_getxattr)},
    {OP(setxattr, tmpfs_vnop_setxattr)},
    {OP(removexattr, tmpfs_vnop_removexattr)},
    {OP(listxattr, tmpfs_vnop_listxattr)},
    {NULL, NULL},
};

static const struct vnodeopv_entry_desc fifoop_entries[] = {
    {&vnop_default_desc, (vnop_t)(void *)vn_default_error},
    {OP(lookup, fifo_lookup)},
    {OP(open, fifo_open)},
    {OP(close, fifo_close)},
    {OP(getattr, tmpfs_vnop_getattr)},
    {OP(setattr, tmpfs_vnop_setattr)},
    {OP(read, fifo_read)},
    {OP(write, fifo_write)},
    {OP(ioctl, fifo_ioctl)},
    {OP(select, fifo_select)},
    {OP(revoke, nop_revoke)},
    {OP(mmap, err_mmap)},
    {OP(fsync, tmpfs_vnop_nothing)},
    {OP(inactive, tmpfs_vnop_inactive)},
    {OP(reclaim, tmpfs_vnop_reclaim)},
    {OP(pathconf, fifo_pathconf)},
    {OP(blktooff, tmpfs_vnop_blktooff)},
    {OP(offtoblk, tmpfs_vnop_offtoblk)},
    {OP(getxattr, tmpfs_vnop_getxattr)},
    {OP(setxattr, tmpfs_vnop_setxattr)},
    {OP(removexattr, tmpfs_vnop_removexattr)},
    {OP(listxattr, tmpfs_vnop_listxattr)},
    {NULL, NULL},
};

struct vnodeopv_desc tmpfs_vnodeop_opv_desc = {&tmpfs_vnodeop_p, vnodeop_entries};
struct vnodeopv_desc tmpfs_specop_opv_desc = {&tmpfs_specop_p, specop_entries};
struct vnodeopv_desc tmpfs_fifoop_opv_desc = {&tmpfs_fifoop_p, fifoop_entries};
