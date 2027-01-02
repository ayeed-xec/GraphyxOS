/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * APFS in the kernel: what the VFS half (this folder) keeps for a mounted volume and for a file in
 * use. The on-disk format is the business of Kernel/libapfs alone. The design is
 * Docs/design/apfs/read-write.md.
 *
 * Locks, outermost first:
 * - mounted.flush_lock: one pass over all the changed files at a time.
 * - node.data: the size of a file and which of its bytes have blocks. Shared to read, and to write
 *   over what is there; exclusive for everything else. The pager never takes it, so it can be held
 *   while user memory is touched.
 * - the gate: no commit while contents are on their way to new blocks.
 * - mounted.core_lock: every call into the core.
 * - node.leaf: what a node keeps in memory.
 * By themselves are mounted.node_lock, over the tables of nodes, mounted.gate_lock, over what the
 * gate counts, and mounted.work_lock, over what the worker has to do.
 *
 * No user memory is touched under the gate or anything after it: it may be a mapping of a file on
 * this volume, and the page-in would come back for the same locks. No vnode is made, let go of or
 * recycled there either, and no pages are waited for.
 */

#ifndef APFS_VFS_H
#define APFS_VFS_H

#include <stdatomic.h>

#include <sys/param.h>

#include <sys/kernel_types.h>
#include <sys/mount.h>
#include <sys/queue.h>
#include <sys/ubc.h>
#include <sys/vnode.h>
#include <sys/vnode_if.h>

#include <kern/locks.h>

#include <apfs/apfs.h>
#include <apfs/cache.h>
#include <apfs/edit.h>

#include "apfs_module.h"
#include "apfs_ranges.h"

#define APFS_ROOT_INODE 2ull
#define APFS_PRIVATE_INODE 3ull
#define APFS_DECMPFS_XATTR "com.apple.decmpfs"
#define APFS_SYMLINK_XATTR "com.apple.fs.symlink"
/* The ms before pages that `mount -u` turned away are sent again. */
#define APFS_PUSH_SLEEP 10u
#define APFS_SPAN 1048576u /* the most contents that one call to the pages covers */
/* The last block of a file ends where an extent can still reach. */
#define APFS_MAX_FILE 0x00ffffffffff0000ull

LIST_HEAD(apfs_node_list, apfs_node);

struct apfs_mounted {
    mount_t mp;
    vnode_t device;
    dev_t dev;
    uint32_t device_block; /* the size the device counts in */
    uint64_t device_bytes;
    uint32_t block_size;
    uint64_t block_count;
    uint64_t fs_oid;
    struct apfs_host host;
    struct apfs_container *writer; /* NULL while the volume is mounted read-only, */
    struct apfs_cache *cache;      /* and then this one is in front of the device */
    struct apfs_volume volume;
    uint64_t free_blocks; /* of a volume that is mounted read-only */
    bool open;            /* `volume` can be read */
    uint32_t mount_time;

    lck_mtx_t *core_lock;
    lck_mtx_t *flush_lock;

    lck_mtx_t *gate_lock;
    uint32_t gate_holders;
    bool gate_closed;        /* a commit is waiting for the holders, or being written */
    bool commit_barrier;     /* the next commit writes the device's cache in any case */
    uint64_t commits_begun;  /* so that all who wait share the one that begins after their call */
    uint64_t commit_failed;  /* the last of them that did not get everything to the disk */
    uint64_t write_failures; /* of contents and attributes of files, since the mount */
    int write_failure;       /* the last of them */
    int write_lost;          /* of a file that left memory with it, until somebody hears of it */
    atomic_uint turned_away; /* counts what apfs_node.turned_away does, for all files */

    lck_mtx_t *node_lock;
    struct apfs_node_list *nodes;
    u_long node_mask;
    struct apfs_node_list changed; /* what the next sync has to look at */
    struct apfs_removed *removed;  /* directories that went out of use after their names */

    lck_mtx_t *work_lock;
    atomic_uint work; /* APFS_WORK_ */
    bool worker;      /* the thread is there, */
    bool working;     /* and busy */
    bool paused;
    bool leaving;
    /* When the changes are written that nobody has asked for, in ns of uptime. */
    uint64_t changed_due;
    uint64_t mapped_due;

    atomic_bool closing; /* it becomes read-only: nobody opens a file to write any more, */
    bool frozen;         /* and then no contents get blocks; under core_lock */

    atomic_bool stopped; /* an error came between a change and the disk (ADR-218) */
};

#define APFS_WORK_CHANGED 0x1u /* there is something to write within some seconds */
#define APFS_WORK_COMMIT 0x2u  /* the open transaction is large */
#define APFS_WORK_REMOVED 0x4u /* apfs_mounted.removed has something */
#define APFS_WORK_MAPPED 0x8u  /* a mapping that can write to a file, which nobody tells of */

/* By which of its names each of the threads that came last has reached a file: newest first. A
 * thread is only compared, and a link that is gone by now is passed over. */
#define APFS_ORIGINS 8
struct apfs_origins {
    struct {
        thread_t thread;
        uint64_t link;
    } last[APFS_ORIGINS];
};

/* What the events of xnu ask the root of a volume for (bsd/vfs/vfs_fsevents.c): the number of a
 * file's next link after that of a file or a link. */
#define APFSIOC_NEXT_LINK _IOWR('J', 10, uint64_t)

struct apfs_node {
    LIST_ENTRY(apfs_node) link;
    LIST_ENTRY(apfs_node) changed_link;
    struct apfs_mounted *mounted;
    vnode_t vp;
    uint64_t ino;
    uint32_t state;     /* APFS_NODE_, under node_lock */
    atomic_bool queued; /* it is in the list of the changed ones; changes under node_lock */
    lck_mtx_t *leaf;

    /* Under the leaf. What the tree holds, with the changes on top that are not there yet. */
    struct apfs_file_info info;
    struct apfs_file_change pending;
    bool invisible;               /* says the Finder information */
    bool stale;                   /* the tree has something newer */
    bool hidden;                  /* the last name is gone, and the inode waits for the last user */
    bool gone;                    /* so is the inode */
    struct apfs_origins *origins; /* NULL until a file with several names was looked up */

    atomic_bool linked; /* it has several names, or had: every lookup has to come here */

    /* Of a directory, under core_lock. */
    uint64_t version; /* of its names */
    bool negatives;   /* the name cache has names that are not there */

    /* Of a regular file: under the leaf, and the size changes only with `data` exclusive too. Of a
     * symbolic link the size alone, which stays. */
    lck_rw_t *data;     /* NULL for what is not a regular file */
    atomic_bool opened; /* since it last was without a user; under `data` */
    uint64_t size;
    uint64_t disk_size; /* in the tree; what comes after it is only in memory, or a hole */
    struct apfs_extent extent;
    struct apfs_ranges reserved; /* blocks that were promised and not chosen yet */
    struct apfs_ranges dirty;    /* pages that may have to be written */
    uint64_t hole_start;         /* where a hole is being made */
    uint64_t hole_end;

    atomic_bool all_dirty; /* any page may have to be written */
    atomic_int write_error;
    atomic_uint turned_away; /* counts pages that the pager gave back to be tried again */
    uint32_t writing;        /* pages on their way to the disk, under gate_lock */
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

static inline struct apfs_mounted *apfs_mounted_of(mount_t mp)
{
    return (struct apfs_mounted *)vfs_fsprivate(mp);
}

static inline struct apfs_node *apfs_node_of(vnode_t vp)
{
    return (struct apfs_node *)vnode_fsnode(vp);
}

static inline uint64_t apfs_block_up(const struct apfs_mounted *m, uint64_t bytes)
{
    return (bytes + m->block_size - 1u) / m->block_size * m->block_size;
}

static inline struct timespec apfs_time(uint64_t ns)
{
    struct timespec t;

    t.tv_sec = (__typeof__(t.tv_sec))(ns / 1000000000ull);
    t.tv_nsec = (__typeof__(t.tv_nsec))(ns % 1000000000ull);
    return t;
}

/* ---- apfs_host.c ---- */

int apfs_errno(int error);
/* With `writing` unset the host only reads. */
void apfs_host_init(struct apfs_mounted *m, bool writing);
uint64_t apfs_now(void);

/* ---- apfs_sync.c ---- */

/*
 * A change to the volume:
 *
 *     error = apfs_change_begin(m);
 *     if (error != 0)
 *         return error;
 *     do
 *         rc = apfs_volume_...;
 *     while (apfs_change_again(m, &rc));
 *     return apfs_change_end(m, rc);
 *
 * core_lock is held between the first and the last, but not while apfs_change_again commits.
 */
int apfs_change_begin(struct apfs_mounted *m);
bool apfs_change_again(struct apfs_mounted *m, int *rc);
int apfs_change_end(struct apfs_mounted *m, int rc);

/* No commit between the two. Entering waits for one that is about to be. */
void apfs_gate_enter(struct apfs_mounted *m);
void apfs_gate_leave(struct apfs_mounted *m);
/* Pages of a file on their way, whether they hold the gate at this moment or not. */
void apfs_write_begin(struct apfs_node *node);
void apfs_write_end(struct apfs_node *node, int error);
/* Before all of a file is sent once more: its error is that of the newest try alone, for a page
 * that did not get there is dirty still. */
void apfs_write_again(struct apfs_node *node);
/* One transfer of them, begun by somebody inside the gate, which it keeps open until its end. */
void apfs_transfer_begin(struct apfs_node *node);
void apfs_transfer_end(struct apfs_node *node, int error);
/* Until nothing of the file is on its way. */
void apfs_write_wait(struct apfs_node *node);

/* Writes a checkpoint. With `barrier` the device's own cache is written even when there is nothing
 * new, for contents that went to blocks which the file had already. */
int apfs_commit(struct apfs_mounted *m, bool barrier);
/* Everything that is in memory only, of all files. An error if any of it did not get there. */
int apfs_sync_all(struct apfs_mounted *m);
/* The same for a caller who hears the answer. Files that left memory with an error have nobody
 * else to tell of it, so this does, once. */
int apfs_sync_volume(struct apfs_mounted *m);
/* What an unmount leaves on the disk, while the volume can still stay if that fails. */
int apfs_commit_last(struct apfs_mounted *m);
/* What a file had in memory did not get to the disk: it is tried again, or the file is leaving. */
void apfs_write_failed(struct apfs_mounted *m, int error);
void apfs_write_lost(struct apfs_mounted *m, int error);
/*
 * Whether an operation that ended with this error is worth another try. What is promised to files
 * is held against more than it will take, so ENOSPC is not said before the promises are kept.
 * With no lock held.
 */
bool apfs_room_make(struct apfs_mounted *m, int error, unsigned *round);

void apfs_work(struct apfs_mounted *m, unsigned what);
int apfs_worker_start(struct apfs_mounted *m);
void apfs_worker_stop(struct apfs_mounted *m);
/* Between the two the worker has no vnode in use and changes nothing. */
void apfs_worker_pause(struct apfs_mounted *m);
void apfs_worker_resume(struct apfs_mounted *m);
/* An inode without a name that nobody uses any more is deleted by the worker. */
void apfs_removed_add(struct apfs_mounted *m, uint64_t ino);
/* All that wait for it, now. */
void apfs_removed_reap(struct apfs_mounted *m);
int apfs_reap(struct apfs_mounted *m, uint64_t ino);

/* ---- apfs_node.c ---- */

int apfs_nodes_init(struct apfs_mounted *m);
void apfs_nodes_free(struct apfs_mounted *m);
/* The vnode of an inode, with an iocount. Its name is for the caller to give. */
int apfs_node_get(struct apfs_mounted *m, uint64_t ino, vnode_t *vpp);
/* The vnode of an inode that was found by its number: it takes the name the inode carries. */
int apfs_node_by_number(struct apfs_mounted *m, uint64_t ino, vnode_t *vpp);
/* This thread has reached the file by that one of its names. */
void apfs_node_reached(struct apfs_node *node, uint64_t link);
/* The name that it was reached by, of a file that has several; cap is for the name. With core_lock
 * held, and an error of the core. */
int apfs_node_link(struct apfs_node *node, struct apfs_link *link, uint8_t *name, size_t cap);
/* It has several names from now on. */
void apfs_node_linked(struct apfs_node *node);
int apfs_next_link(struct apfs_mounted *m, uint64_t *id);
bool apfs_node_in_use(struct apfs_mounted *m, uint64_t ino);
void apfs_node_inactive(vnode_t vp);
void apfs_node_reclaim(vnode_t vp);
/* The run of the file at an offset, without the core when it is the run of the last call. */
int apfs_node_extent(struct apfs_node *node, uint64_t offset, struct apfs_extent *out);
/* The same with core_lock held. This one's error is of the core. */
int apfs_node_extent_locked(struct apfs_node *node, uint64_t offset, struct apfs_extent *out);
void apfs_node_info(struct apfs_node *node, struct apfs_file_info *info);
/* The inode has changed in the tree. The second form has core_lock already, and reads it now. */
void apfs_node_stale(struct apfs_node *node);
int apfs_node_refresh(struct apfs_node *node);
bool apfs_node_compressed(struct apfs_node *node);
/* A change to the attributes that goes to the tree later: with the next sync, or before. */
void apfs_node_pend(struct apfs_node *node, const struct apfs_file_change *change);
void apfs_node_modified(struct apfs_node *node);
/* The access time, when the mount keeps it and it is not newer than the last change. */
void apfs_node_accessed(struct apfs_node *node);
/* That is now. */
int apfs_node_settle(struct apfs_node *node);
/* The next sync has to look at it. */
void apfs_node_queue(struct apfs_node *node);

/* ---- apfs_file.c ---- */

/* Sends the dirty pages of a file on their way; `wait` for them, and tell of errors. */
int apfs_file_push(struct apfs_node *node, bool wait);
int apfs_file_set_size(struct apfs_node *node, uint64_t size);
/* Makes a plain file of a compressed one. These three with `data` held exclusive. */
int apfs_file_expand(struct apfs_node *node);
/* The contents of an unlinked file go, without being written, and its inode as well. */
void apfs_file_discard(struct apfs_node *node);
/* Gives back what was promised for a range that nobody will write any more. */
void apfs_file_unreserve(struct apfs_node *node, uint64_t start, uint64_t end);

int apfs_vnop_open(struct vnop_open_args *ap);
int apfs_vnop_read(struct vnop_read_args *ap);
int apfs_vnop_write(struct vnop_write_args *ap);
int apfs_vnop_fsync(struct vnop_fsync_args *ap);
int apfs_vnop_allocate(struct vnop_allocate_args *ap);
int apfs_vnop_mmap(struct vnop_mmap_args *ap);
int apfs_vnop_mnomap(struct vnop_mnomap_args *ap);
int apfs_vnop_pagein(struct vnop_pagein_args *ap);
int apfs_vnop_pageout(struct vnop_pageout_args *ap);
int apfs_vnop_blockmap(struct vnop_blockmap_args *ap);
int apfs_vnop_blktooff(struct vnop_blktooff_args *ap);
int apfs_vnop_offtoblk(struct vnop_offtoblk_args *ap);
int apfs_vnop_strategy(struct vnop_strategy_args *ap);
int apfs_vnop_ioctl(struct vnop_ioctl_args *ap);

/* ---- apfs_name.c ---- */

int apfs_vnop_lookup(struct vnop_lookup_args *ap);
int apfs_vnop_create(struct vnop_create_args *ap);
int apfs_vnop_mknod(struct vnop_mknod_args *ap);
int apfs_vnop_mkdir(struct vnop_mkdir_args *ap);
int apfs_vnop_symlink(struct vnop_symlink_args *ap);
int apfs_vnop_link(struct vnop_link_args *ap);
int apfs_vnop_remove(struct vnop_remove_args *ap);
int apfs_vnop_rmdir(struct vnop_rmdir_args *ap);
int apfs_vnop_rename(struct vnop_rename_args *ap);
int apfs_vnop_renamex(struct vnop_renamex_args *ap);
int apfs_vnop_readdir(struct vnop_readdir_args *ap);
int apfs_vnop_readlink(struct vnop_readlink_args *ap);

/* ---- apfs_attribute.c ---- */

int apfs_vnop_getattr(struct vnop_getattr_args *ap);
int apfs_vnop_setattr(struct vnop_setattr_args *ap);
int apfs_vnop_getxattr(struct vnop_getxattr_args *ap);
int apfs_vnop_setxattr(struct vnop_setxattr_args *ap);
int apfs_vnop_removexattr(struct vnop_removexattr_args *ap);
int apfs_vnop_listxattr(struct vnop_listxattr_args *ap);

#endif
