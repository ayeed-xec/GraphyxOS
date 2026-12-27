/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* The nodes of a volume. A node lives as long as it has a name or a user, with a vnode or not. */

#include <sys/param.h>

#include <sys/errno.h>
#include <sys/proc.h>
#include <sys/systm.h>

#include <IOKit/IOLib.h>

#include "tmpfs_vfs.h"

static int node_order(const struct tmpfs_node *a, const struct tmpfs_node *b)
{
    return a->ino < b->ino ? -1 : a->ino > b->ino;
}

RB_PROTOTYPE_SC(static __attribute__((unused)), tmpfs_table, tmpfs_node, in_table, node_order);
RB_GENERATE(tmpfs_table, tmpfs_node, in_table, node_order)

int tmpfs_node_new(struct tmpfs_volume *v, enum vtype type, struct tmpfs_node **out)
{
    struct tmpfs_node *node;
    struct timespec now;

    if (!tmpfs_space_take_node(&v->space))
        return ENOSPC;
    if (!tmpfs_space_take(&v->space, sizeof(*node))) {
        tmpfs_space_give_node(&v->space);
        return ENOSPC;
    }
    node = IOMallocType(struct tmpfs_node);
    node->volume = v;
    node->type = type;
    atomic_store(&node->references, 1);
    node->lock = lck_rw_alloc_init(tmpfs_lock_group, LCK_ATTR_NULL);
    node->leaf = lck_mtx_alloc_init(tmpfs_lock_group, LCK_ATTR_NULL);
    LIST_INIT(&node->attributes);
    tmpfs_store_init(&node->fork, &v->space);
    tmpfs_store_init(&node->store, &v->space);
    tmpfs_directory_init(&node->directory);
    nanotime(&now);
    node->access_time = node->modify_time = node->change_time = node->create_time = now;
    if (type == VDIR)
        atomic_fetch_add(&v->directories, 1);

    lck_mtx_lock(v->nodes_lock);
    node->ino = v->next_ino++;
    RB_INSERT(tmpfs_table, &v->nodes, node);
    lck_mtx_unlock(v->nodes_lock);
    *out = node;
    return 0;
}

static void node_free(struct tmpfs_node *node)
{
    struct tmpfs_volume *v = node->volume;

    tmpfs_store_truncate(&node->store, 0);
    tmpfs_store_truncate(&node->fork, 0);
    tmpfs_attributes_free(node);
    if (node->acl != NULL)
        kauth_acl_free(node->acl);
    if (node->target != NULL) {
        tmpfs_host_data_free(node->target, (size_t)node->size + 1);
        tmpfs_space_give(&v->space, node->size + 1);
    }
    if (node->type == VDIR)
        atomic_fetch_sub(&v->directories, 1);
    lck_rw_free(node->lock, tmpfs_lock_group);
    lck_mtx_free(node->leaf, tmpfs_lock_group);
    IOFreeType(node, struct tmpfs_node);
    tmpfs_space_give(&v->space, sizeof(*node));
    tmpfs_space_give_node(&v->space);
}

void tmpfs_node_reference(struct tmpfs_node *node)
{
    atomic_fetch_add_explicit(&node->references, 1, memory_order_relaxed);
}

void tmpfs_node_release(struct tmpfs_node *node)
{
    struct tmpfs_volume *v = node->volume;

    if (atomic_fetch_sub_explicit(&node->references, 1, memory_order_acq_rel) != 1)
        return;
    lck_mtx_lock(v->nodes_lock);
    RB_REMOVE(tmpfs_table, &v->nodes, node);
    lck_mtx_unlock(v->nodes_lock);
    node_free(node);
}

struct tmpfs_node *tmpfs_node_by_number(struct tmpfs_volume *v, uint64_t ino)
{
    struct tmpfs_node *node;
    struct tmpfs_node key;

    key.ino = ino;
    lck_mtx_lock(v->nodes_lock);
    node = RB_FIND(tmpfs_table, &v->nodes, &key);
    if (node != NULL) {
        uint32_t now = atomic_load(&node->references);

        /* One without references is on its way out, and waits for the lock to leave the table. */
        while (now != 0 && !atomic_compare_exchange_weak(&node->references, &now, now + 1))
            continue;
        if (now == 0)
            node = NULL;
    }
    lck_mtx_unlock(v->nodes_lock);
    return node;
}

static int node_attach(struct tmpfs_node *node, vnode_t *vpp)
{
    struct vnode_fsparam param;
    int error;

    memset(&param, 0, sizeof(param));
    param.vnfs_mp = node->volume->mp;
    param.vnfs_vtype = node->type;
    param.vnfs_str = "tmpfs";
    param.vnfs_fsnode = node;
    param.vnfs_vops = tmpfs_vnodeop_p;
    param.vnfs_markroot = node == node->volume->root;
    /* Its name is for the caller to give, with the directory locked. */
    param.vnfs_flags = VNFS_ADDFSREF | VNFS_NOCACHE;
    if (node->type == VREG)
        param.vnfs_filesize = (off_t)node->size;
    if (node->type == VBLK || node->type == VCHR) {
        param.vnfs_vops = tmpfs_specop_p;
        param.vnfs_rdev = node->rdev;
    }
    if (node->type == VFIFO)
        param.vnfs_vops = tmpfs_fifoop_p;
    error = vnode_create(VNCREATE_FLAVOR, VCREATESIZE, &param, vpp);
    if (error == 0)
        vnode_settag(*vpp, VT_OTHER);
    return error;
}

int tmpfs_node_vnode(struct tmpfs_node *node, vnode_t *vpp)
{
    vnode_t vp = NULLVP;
    int error;

    lck_mtx_lock(node->leaf);
    for (;;) {
        if (node->attaching) {
            node->waited = true;
            msleep(&node->attaching, node->leaf, PINOD, "tmpfs_node", NULL);
            continue;
        }
        if (node->vp != NULLVP) {
            const uint32_t vid = vnode_vid(node->vp);

            vp = node->vp;
            lck_mtx_unlock(node->leaf);
            if (vnode_getwithvid(vp, vid) == 0) {
                *vpp = vp;
                return 0;
            }
            /* It was on its way out, and now it is gone. */
            lck_mtx_lock(node->leaf);
            continue;
        }
        node->attaching = true;
        break;
    }
    lck_mtx_unlock(node->leaf);

    tmpfs_node_reference(node);
    error = node_attach(node, &vp);

    lck_mtx_lock(node->leaf);
    if (error == 0)
        node->vp = vp;
    node->attaching = false;
    if (node->waited)
        wakeup(&node->attaching);
    node->waited = false;
    lck_mtx_unlock(node->leaf);
    if (error != 0) {
        tmpfs_node_release(node);
        return error;
    }
    *vpp = vp;
    return 0;
}

void tmpfs_node_reclaim(vnode_t vp)
{
    struct tmpfs_node *node = tmpfs_node_of(vp);

    if (node == NULL)
        return;
    vnode_removefsref(vp);
    lck_mtx_lock(node->leaf);
    node->vp = NULLVP;
    lck_mtx_unlock(node->leaf);
    vnode_clearfsnode(vp);
    tmpfs_node_release(node);
}

void tmpfs_node_touch_locked(struct tmpfs_node *node, uint32_t what)
{
    struct timespec now;

    nanotime(&now);
    if (what & TMPFS_ACCESSED)
        node->access_time = now;
    if (what & TMPFS_MODIFIED)
        node->modify_time = now;
    if (what & (TMPFS_CHANGED | TMPFS_MODIFIED))
        node->change_time = now;
}

void tmpfs_node_touch(struct tmpfs_node *node, uint32_t what)
{
    lck_mtx_lock(node->leaf);
    tmpfs_node_touch_locked(node, what);
    lck_mtx_unlock(node->leaf);
}
