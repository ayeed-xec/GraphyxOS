/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * A file system in memory: what the VFS half keeps for a volume and for a file.
 *
 * The page cache holds the contents of a file while it is in use, and it is the only copy of a
 * page that was written there. When the system wants the page back, or the vnode, the contents go
 * to the node's store: pageable memory in no address space, which the system compresses or swaps
 * like that of any program. So there is no device under the volume, and no copy of a page that is
 * not needed twice.
 *
 * The limit of a volume is a limit of what it takes from the kernel (ADR-860). A page of a file is
 * charged before the page cache has it: by write(2) before it copies, and by the pager before it
 * gives out a page of a hole, which a mapping may write to without anybody asking again. The
 * pager stores no page that is not charged.
 *
 * Locks, outermost first:
 *   volume.rename_lock   the shape of the tree: a rename between two directories
 *   node.lock            of a directory: its entries. A directory comes before those under it.
 *   node.lock            of a file: its size, contents and attributes
 *   node.leaf            the rest of a node, below; and its store
 *   volume.nodes_lock    the table of nodes
 *
 * The pager takes no lock but the leaf, because it runs with pages of the file busy, for a thread
 * that may hold anything. The other half of that rule: nobody waits for a page of a file, or
 * touches user memory, with a leaf held. User memory may be touched under node.lock, but not with
 * pages of the file busy if the file is mapped, for it may be a mapping of those pages.
 */

#ifndef TMPFS_VFS_H
#define TMPFS_VFS_H

#include <stdatomic.h>

#include <sys/param.h>

#include <sys/kauth.h>
#include <sys/kernel_types.h>
#include <sys/mount.h>
#include <sys/queue.h>
#include <sys/ubc.h>
#include <sys/vnode.h>
#include <sys/vnode_if.h>

#include <kern/locks.h>

#include "tmpfs_core.h"
#include "tmpfs_module.h"

#define TMPFS_ROOT_INODE 2ull
#define TMPFS_NAME_CHARACTERS 255u
#define TMPFS_NAME_BYTES 1020u /* four for each */
/* The last page of a file has to end at an offset that off_t can hold. */
#define TMPFS_MAX_FILE ((uint64_t)INT64_MAX & ~PAGE_MASK_64)
#define TMPFS_MAX_ATTRIBUTE 131072u
#define TMPFS_IO_SIZE 262144u

struct tmpfs_attribute {
    LIST_ENTRY(tmpfs_attribute) link;
    char *name;
    uint8_t *value;
    uint32_t name_size; /* with the NUL */
    uint32_t size;
};

RB_HEAD(tmpfs_table, tmpfs_node);
LIST_HEAD(tmpfs_attributes, tmpfs_attribute);

struct tmpfs_volume {
    mount_t mp;
    dev_t dev;
    struct tmpfs_space space;
    struct tmpfs_naming naming;
    struct tmpfs_node *root;
    lck_mtx_t *rename_lock;
    lck_mtx_t *nodes_lock;
    struct tmpfs_table nodes;
    uint64_t next_ino;
    _Atomic uint64_t directories;
    struct timespec created;
};

struct tmpfs_node {
    RB_ENTRY(tmpfs_node) in_table; /* nodes_lock */
    struct tmpfs_volume *volume;
    uint64_t ino;
    enum vtype type;
    dev_t rdev;
    /* One while the node has a name, one while it has a vnode, and one for each who looks at it. */
    _Atomic uint32_t references;

    lck_rw_t *lock;
    uint32_t mode;
    uint32_t flags;
    uid_t owner;
    gid_t group;
    kauth_acl_t acl;
    guid_t owner_id; /* the owner and the group by their UUIDs, if they were given so */
    guid_t group_id;
    struct tmpfs_attributes attributes;
    struct tmpfs_store fork; /* the resource fork */
    uint64_t fork_size;
    char *target; /* of a symbolic link, whose length is the size */
    struct tmpfs_directory directory;
    uint64_t version;             /* of the directory: every change of its entries counts */
    _Atomic bool names_not_found; /* the name cache may remember names that are not in it */

    lck_mtx_t *leaf;
    vnode_t vp;
    bool attaching; /* the vnode is being made */
    bool waited;    /* and somebody sleeps on it */
    uint32_t links;
    uint64_t size; /* changed with both locks held, so either is enough to read it */
    struct tmpfs_store store;
    struct tmpfs_entry *entry; /* the first of its names */
    struct timespec access_time;
    struct timespec modify_time;
    struct timespec change_time;
    struct timespec create_time;
    struct timespec backup_time;
};

extern lck_grp_t *tmpfs_lock_group;
extern int (**tmpfs_vnodeop_p)(void *);
extern int (**tmpfs_specop_p)(void *);
extern int (**tmpfs_fifoop_p)(void *);
extern struct vnodeopv_desc tmpfs_vnodeop_opv_desc;
extern struct vnodeopv_desc tmpfs_specop_opv_desc;
extern struct vnodeopv_desc tmpfs_fifoop_opv_desc;

static inline struct tmpfs_volume *tmpfs_volume_of(mount_t mp)
{
    return (struct tmpfs_volume *)vfs_fsprivate(mp);
}

static inline struct tmpfs_node *tmpfs_node_of(vnode_t vp)
{
    return (struct tmpfs_node *)vnode_fsnode(vp);
}

/* ---- Nodes ---- */

/* A node with one reference, that of its first name. ENOSPC when the volume is full. */
int tmpfs_node_new(struct tmpfs_volume *v, enum vtype type, struct tmpfs_node **out);
void tmpfs_node_reference(struct tmpfs_node *node);
void tmpfs_node_release(struct tmpfs_node *node);
/* The node of a number, with a reference, or NULL. */
struct tmpfs_node *tmpfs_node_by_number(struct tmpfs_volume *v, uint64_t ino);
/* The vnode of a node, with an iocount. The caller has a reference to the node. */
int tmpfs_node_vnode(struct tmpfs_node *node, vnode_t *vpp);
void tmpfs_node_reclaim(vnode_t vp);

/* What the times of a node are told to become. */
#define TMPFS_ACCESSED 0x1u
#define TMPFS_CHANGED 0x2u
#define TMPFS_MODIFIED 0x4u

void tmpfs_node_touch(struct tmpfs_node *node, uint32_t what);
void tmpfs_node_touch_locked(struct tmpfs_node *node, uint32_t what); /* the leaf is held */

/* ---- Contents, in tmpfs_file.c ---- */

/* Both with the node's lock held exclusive. */
/*
 * Copies a page of a backing onto a page of memory, if the page of the backing is in memory now;
 * false when it is not, and then it is read through a mapping, which brings it in.
 */
bool tmpfs_backing_page_out(void *backing, size_t offset, ppnum_t onto);
int tmpfs_file_set_size(struct tmpfs_node *node, vnode_t vp, uint64_t size);
void tmpfs_file_discard(struct tmpfs_node *node, vnode_t vp);

int tmpfs_vnop_read(struct vnop_read_args *ap);
int tmpfs_vnop_write(struct vnop_write_args *ap);
int tmpfs_vnop_pagein(struct vnop_pagein_args *ap);
int tmpfs_vnop_pageout(struct vnop_pageout_args *ap);
int tmpfs_vnop_mnomap(struct vnop_mnomap_args *ap);
int tmpfs_vnop_allocate(struct vnop_allocate_args *ap);
int tmpfs_vnop_ioctl(struct vnop_ioctl_args *ap);
int tmpfs_vnop_blktooff(struct vnop_blktooff_args *ap);
int tmpfs_vnop_offtoblk(struct vnop_offtoblk_args *ap);

/* ---- Names, in tmpfs_name.c ---- */

int tmpfs_vnop_lookup(struct vnop_lookup_args *ap);
int tmpfs_vnop_create(struct vnop_create_args *ap);
int tmpfs_vnop_mknod(struct vnop_mknod_args *ap);
int tmpfs_vnop_mkdir(struct vnop_mkdir_args *ap);
int tmpfs_vnop_symlink(struct vnop_symlink_args *ap);
int tmpfs_vnop_link(struct vnop_link_args *ap);
int tmpfs_vnop_remove(struct vnop_remove_args *ap);
int tmpfs_vnop_rmdir(struct vnop_rmdir_args *ap);
int tmpfs_vnop_rename(struct vnop_rename_args *ap);
int tmpfs_vnop_renamex(struct vnop_renamex_args *ap);
int tmpfs_vnop_readdir(struct vnop_readdir_args *ap);
int tmpfs_vnop_readlink(struct vnop_readlink_args *ap);

/* ---- Attributes, in tmpfs_attribute.c ---- */

/* What a new node takes from its maker. Nobody else knows the node yet. */
int tmpfs_node_describe(struct tmpfs_node *node, struct vnode_attr *vap, vfs_context_t context);
void tmpfs_attributes_free(struct tmpfs_node *node);
int tmpfs_vnop_getattr(struct vnop_getattr_args *ap);
int tmpfs_vnop_setattr(struct vnop_setattr_args *ap);
int tmpfs_vnop_getxattr(struct vnop_getxattr_args *ap);
int tmpfs_vnop_setxattr(struct vnop_setxattr_args *ap);
int tmpfs_vnop_listxattr(struct vnop_listxattr_args *ap);
int tmpfs_vnop_removexattr(struct vnop_removexattr_args *ap);

#endif
