/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * APFS in the kernel: what the VFS half (this folder) keeps for a mounted volume and for a file in
 * use. The on-disk format is the business of Kernel/libapfs alone.
 *
 * Locks, outermost first:
 *   node.extent_lock   the last extent found, of one file
 *   volume.core_lock   every call into the core that takes the volume: its caches are not locked
 * and volume.node_lock, over the table of files in use, which is never held with either.
 *
 * No user memory is touched under a lock. It may be a mapping of a file on this volume, and the
 * page-in would come back for the same lock.
 */

#ifndef APFS_VFS_H
#define APFS_VFS_H

#include <sys/param.h>

#include <sys/kernel_types.h>
#include <sys/mount.h>
#include <sys/queue.h>
#include <sys/vnode.h>

#include <kern/locks.h>

#include <apfs/apfs.h>

#include "apfs_module.h"

#define APFS_ROOT_INODE 2ull
#define APFS_DECMPFS_XATTR "com.apple.decmpfs"
#define APFS_SYMLINK_XATTR "com.apple.fs.symlink"

LIST_HEAD(apfs_node_list, apfs_node);

struct apfs_mounted {
    mount_t mp;
    vnode_t device;
    dev_t dev;
    uint32_t device_block; /* the size the device counts in */
    struct apfs_host host;
    struct apfs_nx container;
    struct apfs_volume volume;
    uint64_t free_blocks;
    lck_mtx_t *core_lock;
    lck_mtx_t *node_lock;
    struct apfs_node_list *nodes;
    u_long node_mask;
    uint32_t mount_time;
};

struct apfs_node {
    LIST_ENTRY(apfs_node) link;
    struct apfs_mounted *mounted;
    vnode_t vp;
    uint64_t ino;
    uint32_t state;
    struct apfs_file_info info; /* a mounted volume does not change, so this is the file */
    lck_mtx_t *extent_lock;
    struct apfs_extent extent;
};

/* apfs_node.state */
#define APFS_NODE_ATTACHING 0x1u /* its vnode is being made */
#define APFS_NODE_WAITED 0x2u    /* and somebody sleeps on it */

extern lck_grp_t *apfs_lock_group;
extern int (**apfs_vnodeop_p)(void *);
extern int (**apfs_specop_p)(void *);
extern int (**apfs_fifoop_p)(void *);
extern struct vnodeopv_desc apfs_vnodeop_opv_desc;
extern struct vnodeopv_desc apfs_specop_opv_desc;
extern struct vnodeopv_desc apfs_fifoop_opv_desc;

int apfs_errno(int error);
void apfs_host_init(struct apfs_mounted *m);

static inline struct apfs_mounted *apfs_mounted_of(mount_t mp)
{
    return (struct apfs_mounted *)vfs_fsprivate(mp);
}

static inline struct apfs_node *apfs_node_of(vnode_t vp)
{
    return (struct apfs_node *)vnode_fsnode(vp);
}

static inline struct timespec apfs_time(uint64_t ns)
{
    struct timespec t;

    t.tv_sec = (__typeof__(t.tv_sec))(ns / 1000000000ull);
    t.tv_nsec = (__typeof__(t.tv_nsec))(ns % 1000000000ull);
    return t;
}

int apfs_nodes_init(struct apfs_mounted *m);
void apfs_nodes_free(struct apfs_mounted *m);
/*
 * The vnode of an inode, with an iocount. The name and the directory are those it was found by, or
 * NULL when it was found by number.
 */
int apfs_node_get(struct apfs_mounted *m, uint64_t ino, vnode_t dvp, struct componentname *cnp,
                  vnode_t *vpp);
/* The vnode of an inode that was found by its number: it takes the name the inode carries. */
int apfs_node_by_number(struct apfs_mounted *m, uint64_t ino, vnode_t *vpp);
void apfs_node_reclaim(vnode_t vp);
/* The run of the file at an offset, without the core when it is the run of the last call. */
int apfs_node_extent(struct apfs_node *node, uint64_t offset, struct apfs_extent *out);

#endif
