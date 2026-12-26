/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* The files in use: one node and one vnode for an inode, found by number. */

#include <sys/param.h>

#include <sys/errno.h>
#include <sys/malloc.h>
#include <sys/proc.h>
#include <sys/stat.h>
#include <sys/systm.h>
#include <sys/xattr.h>

#include <IOKit/IOLib.h>
#include <libkern/libkern.h>

#include "apfs_vfs.h"

static struct apfs_node_list *node_bucket(struct apfs_mounted *m, uint64_t ino)
{
    return &m->nodes[(ino ^ (ino >> 32)) & m->node_mask];
}

int apfs_nodes_init(struct apfs_mounted *m)
{
    m->nodes = hashinit(desiredvnodes / 4, M_TEMP, &m->node_mask);
    return m->nodes == NULL ? ENOMEM : 0;
}

void apfs_nodes_free(struct apfs_mounted *m)
{
    if (m->nodes != NULL)
        hashdestroy(m->nodes, M_TEMP, m->node_mask);
    m->nodes = NULL;
}

static enum vtype type_of(uint16_t mode)
{
    switch (mode & S_IFMT) {
    case S_IFREG:
        return VREG;
    case S_IFDIR:
        return VDIR;
    case S_IFLNK:
        return VLNK;
    case S_IFBLK:
        return VBLK;
    case S_IFCHR:
        return VCHR;
    case S_IFIFO:
        return VFIFO;
    case S_IFSOCK:
        return VSOCK;
    default:
        return VBAD;
    }
}

static int xattr_size(struct apfs_mounted *m, uint64_t ino, const char *name, uint64_t *size)
{
    size_t none;

    return apfs_volume_readxattr(&m->volume, ino, name, strlen(name), 0, NULL, 0, &none, size);
}

/* Reads the inode, and finishes what stat(2) shows and the record does not hold. */
static int node_load(struct apfs_node *node)
{
    struct apfs_mounted *m = node->mounted;
    struct apfs_file_info *info = &node->info;
    uint64_t size;
    int error;

    lck_mtx_lock(m->core_lock);
    error = apfs_volume_stat(&m->volume, node->ino, info);
    if (error == APFS_ERR_OK) {
        if (S_ISDIR(info->mode)) {
            info->size = ((uint64_t)info->links + 2) * 32;
        }
        else if (S_ISLNK(info->mode)) {
            error = xattr_size(m, node->ino, APFS_SYMLINK_XATTR, &size);
            /* The attribute holds the target and its NUL. */
            if (error == APFS_ERR_OK && (size < 2 || size > MAXPATHLEN))
                error = APFS_ERR_CORRUPT;
            if (error == APFS_ERR_OK)
                info->size = size - 1;
        }
        else if (info->bsd_flags & UF_COMPRESSED) {
            error = xattr_size(m, node->ino, XATTR_RESOURCEFORK_NAME, &size);
            if (error == APFS_ERR_NOTFOUND)
                size = 0, error = APFS_ERR_OK;
            if (error == APFS_ERR_OK)
                info->allocated = roundup(size, (uint64_t)m->container.block_size);
        }
    }
    lck_mtx_unlock(m->core_lock);
    if (error == APFS_ERR_NOTFOUND)
        return ENOENT;
    if (error == APFS_ERR_OK && (type_of(info->mode) == VBAD || info->size > (uint64_t)INT64_MAX))
        error = APFS_ERR_CORRUPT;
    return apfs_errno(error);
}

static void node_free(struct apfs_node *node)
{
    if (node->extent_lock != NULL)
        lck_mtx_free(node->extent_lock, apfs_lock_group);
    IOFreeType(node, struct apfs_node);
}

static int node_attach(struct apfs_node *node, vnode_t dvp, struct componentname *cnp, vnode_t *vpp)
{
    struct apfs_mounted *m = node->mounted;
    const enum vtype type = type_of(node->info.mode);
    struct vnode_fsparam param;
    int error;

    if (type == VREG) {
        node->extent_lock = lck_mtx_alloc_init(apfs_lock_group, LCK_ATTR_NULL);
        if (node->extent_lock == NULL)
            return ENOMEM;
    }
    memset(&param, 0, sizeof(param));
    param.vnfs_mp = m->mp;
    param.vnfs_vtype = type;
    param.vnfs_str = "apfs";
    param.vnfs_dvp = dvp;
    param.vnfs_fsnode = node;
    param.vnfs_vops = apfs_vnodeop_p;
    param.vnfs_markroot = node->ino == APFS_ROOT_INODE;
    param.vnfs_cnp = cnp;
    param.vnfs_flags = VNFS_ADDFSREF;
    if (type == VREG)
        param.vnfs_filesize = (off_t)node->info.size;
    if (type == VBLK || type == VCHR) {
        param.vnfs_vops = apfs_specop_p;
        param.vnfs_rdev = (dev_t)node->info.rdev;
    }
    if (type == VFIFO)
        param.vnfs_vops = apfs_fifoop_p;
    if (cnp == NULL || dvp == NULLVP)
        param.vnfs_flags |= VNFS_NOCACHE;
    error = vnode_create(VNCREATE_FLAVOR, VCREATESIZE, &param, vpp);
    if (error == 0)
        vnode_settag(*vpp, VT_APFS);
    return error;
}

/* Ends the wait of whoever found the node while its vnode was being made. */
static void node_settled(struct apfs_node *node)
{
    const int waited = (node->state & APFS_NODE_WAITED) != 0;

    node->state = 0;
    if (waited)
        wakeup(node);
}

int apfs_node_get(struct apfs_mounted *m, uint64_t ino, vnode_t dvp, struct componentname *cnp,
                  vnode_t *vpp)
{
    struct apfs_node *fresh = NULL;
    struct apfs_node *node;
    vnode_t vp = NULLVP;
    int error;

    for (;;) {
        lck_mtx_lock(m->node_lock);
        LIST_FOREACH(node, node_bucket(m, ino), link)
        {
            if (node->ino == ino)
                break;
        }
        if (node == NULL) {
            if (fresh == NULL) {
                lck_mtx_unlock(m->node_lock);
                fresh = IOMallocType(struct apfs_node);
                fresh->mounted = m;
                fresh->ino = ino;
                fresh->state = APFS_NODE_ATTACHING;
                continue;
            }
            LIST_INSERT_HEAD(node_bucket(m, ino), fresh, link);
            lck_mtx_unlock(m->node_lock);
            break;
        }
        if (node->state & APFS_NODE_ATTACHING) {
            node->state |= APFS_NODE_WAITED;
            /* The node may be gone on waking, so look for it again. */
            msleep(node, m->node_lock, PDROP | PINOD, "apfs_node", NULL);
            continue;
        }
        vp = node->vp;
        {
            const uint32_t vid = vnode_vid(vp);

            lck_mtx_unlock(m->node_lock);
            /* Fails when the vnode is on its way out, and the node with it. */
            if (vnode_getwithvid(vp, vid) != 0)
                continue;
        }
        if (fresh != NULL)
            node_free(fresh);
        /* A file with several links is known by the one it was last reached by. */
        if (cnp != NULL && dvp != NULLVP) {
            vnode_update_identity(vp, dvp, cnp->cn_nameptr, cnp->cn_namelen, 0,
                                  VNODE_UPDATE_PARENT | VNODE_UPDATE_NAME);
            if (cnp->cn_flags & MAKEENTRY)
                cache_enter(dvp, vp, cnp);
        }
        *vpp = vp;
        return 0;
    }

    error = node_load(fresh);
    if (error == 0)
        error = node_attach(fresh, dvp, cnp, &vp);
    lck_mtx_lock(m->node_lock);
    if (error != 0)
        LIST_REMOVE(fresh, link);
    else
        fresh->vp = vp;
    node_settled(fresh);
    lck_mtx_unlock(m->node_lock);
    if (error != 0) {
        node_free(fresh);
        return error;
    }
    *vpp = vp;
    return 0;
}

int apfs_node_by_number(struct apfs_mounted *m, uint64_t ino, vnode_t *vpp)
{
    struct componentname named;
    uint8_t *name;
    size_t length = 0;
    int error;

    if (ino < APFS_ROOT_INODE)
        return ENOENT;
    if (ino == APFS_ROOT_INODE)
        return apfs_node_get(m, ino, NULLVP, NULL, vpp);
    /* A path is built from the names of vnodes, so this one needs its own. */
    name = IOMallocZeroData(APFS_NAME_BYTES + 1);
    if (name == NULL)
        return ENOMEM;
    lck_mtx_lock(m->core_lock);
    error = apfs_volume_name(&m->volume, ino, name, APFS_NAME_BYTES, &length);
    lck_mtx_unlock(m->core_lock);
    if (error == APFS_ERR_OK) {
        memset(&named, 0, sizeof(named));
        named.cn_nameiop = LOOKUP;
        named.cn_flags = ISLASTCN;
        named.cn_pnbuf = (char *)name;
        named.cn_pnlen = APFS_NAME_BYTES + 1;
        named.cn_nameptr = (char *)name;
        named.cn_namelen = (int)length;
        error = apfs_node_get(m, ino, NULLVP, &named, vpp);
    }
    else {
        error = apfs_errno(error);
    }
    IOFreeData(name, APFS_NAME_BYTES + 1);
    return error;
}

void apfs_node_reclaim(vnode_t vp)
{
    struct apfs_node *node = apfs_node_of(vp);
    struct apfs_mounted *m;

    if (node == NULL)
        return;
    m = node->mounted;
    vnode_removefsref(vp);
    lck_mtx_lock(m->node_lock);
    LIST_REMOVE(node, link);
    lck_mtx_unlock(m->node_lock);
    vnode_clearfsnode(vp);
    node_free(node);
}

int apfs_node_extent(struct apfs_node *node, uint64_t offset, struct apfs_extent *out)
{
    struct apfs_mounted *m = node->mounted;
    int error = APFS_ERR_OK;

    lck_mtx_lock(node->extent_lock);
    if (offset < node->extent.offset || offset - node->extent.offset >= node->extent.length) {
        struct apfs_extent found;

        lck_mtx_lock(m->core_lock);
        error = apfs_volume_extent(&m->volume, node->info.private_id, offset, &found);
        lck_mtx_unlock(m->core_lock);
        if (error == APFS_ERR_OK &&
            (offset < found.offset || offset - found.offset >= found.length))
            error = APFS_ERR_CORRUPT;
        if (error == APFS_ERR_OK)
            node->extent = found;
    }
    if (error == APFS_ERR_OK)
        *out = node->extent;
    lck_mtx_unlock(node->extent_lock);
    return apfs_errno(error);
}
