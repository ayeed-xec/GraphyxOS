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

/* It waits rather than fail. */
struct apfs_range *apfs_range_new(void)
{
    return IOMallocType(struct apfs_range);
}

void apfs_range_free(struct apfs_range *range)
{
    IOFreeType(range, struct apfs_range);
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

/* Reads the inode, and finishes what stat(2) shows and the record does not hold. With core_lock. */
static int info_read(struct apfs_node *node, struct apfs_file_info *info)
{
    struct apfs_mounted *m = node->mounted;
    uint64_t size;
    int error = apfs_volume_stat(&m->volume, node->ino, info);

    if (error != APFS_ERR_OK)
        return error;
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
            info->allocated = roundup(size, (uint64_t)m->block_size);
    }
    if (error == APFS_ERR_OK && (type_of(info->mode) == VBAD || info->size > (uint64_t)INT64_MAX))
        error = APFS_ERR_CORRUPT;
    return error;
}

/* Whether its Finder information says that nobody is to see it: macOS shows such a file with
 * UF_HIDDEN, which the inode does not have (probes H.4). With core_lock. */
static bool is_invisible(const struct apfs_node *node, const struct apfs_file_info *info)
{
    uint8_t finder[32];
    size_t n = 0;

    return (info->internal_flags & APFS_INODE_HAS_FINDER_INFO) != 0 &&
           apfs_volume_getxattr(&node->mounted->volume, node->ino, XATTR_FINDERINFO_NAME,
                                sizeof(XATTR_FINDERINFO_NAME) - 1, finder, sizeof(finder),
                                &n) == APFS_ERR_OK &&
           n == sizeof(finder) && (finder[8] & 0x40) != 0;
}

static int node_load(struct apfs_node *node)
{
    struct apfs_mounted *m = node->mounted;
    int error;

    lck_mtx_lock(m->core_lock);
    error = info_read(node, &node->info);
    if (error == APFS_ERR_OK)
        node->invisible = is_invisible(node, &node->info);
    lck_mtx_unlock(m->core_lock);
    node->size = node->info.size;
    node->disk_size = node->info.size;
    return error == APFS_ERR_NOTFOUND ? ENOENT : apfs_errno(error);
}

static void node_free(struct apfs_node *node)
{
    apfs_ranges_remove(&node->reserved, 0, UINT64_MAX);
    apfs_ranges_remove(&node->dirty, 0, UINT64_MAX);
    if (node->data != NULL)
        lck_rw_free(node->data, apfs_lock_group);
    if (node->origins != NULL)
        IOFreeType(node->origins, struct apfs_origins);
    lck_mtx_free(node->leaf, apfs_lock_group);
    IOFreeType(node, struct apfs_node);
}

static struct apfs_node *node_new(struct apfs_mounted *m, uint64_t ino)
{
    struct apfs_node *node = IOMallocType(struct apfs_node);

    node->mounted = m;
    node->ino = ino;
    node->state = APFS_NODE_ATTACHING;
    node->leaf = lck_mtx_alloc_init(apfs_lock_group, LCK_ATTR_NULL);
    apfs_ranges_init(&node->reserved);
    apfs_ranges_init(&node->dirty);
    return node;
}

/*
 * Makes the vnode of a node. The kernel gets the address of node->vp, for it sets that before it
 * puts the vnode where others find it: whoever comes by a vnode finds its node complete.
 */
static int node_attach(struct apfs_node *node)
{
    struct apfs_mounted *m = node->mounted;
    const enum vtype type = type_of(node->info.mode);
    struct vnode_fsparam param;
    int error;

    if (type == VREG)
        node->data = lck_rw_alloc_init(apfs_lock_group, LCK_ATTR_NULL);
    memset(&param, 0, sizeof(param));
    param.vnfs_mp = m->mp;
    param.vnfs_vtype = type;
    param.vnfs_str = "apfs";
    param.vnfs_fsnode = node;
    param.vnfs_vops = apfs_vnodeop_p;
    param.vnfs_markroot = node->ino == APFS_ROOT_INODE;
    param.vnfs_flags = VNFS_ADDFSREF | VNFS_NOCACHE;
    if (type == VREG)
        param.vnfs_filesize = (off_t)node->info.size;
    if (type == VBLK || type == VCHR) {
        param.vnfs_vops = apfs_specop_p;
        param.vnfs_rdev = (dev_t)node->info.rdev;
    }
    if (type == VFIFO)
        param.vnfs_vops = apfs_fifoop_p;
    error = vnode_create(VNCREATE_FLAVOR, VCREATESIZE, &param, &node->vp);
    if (error == 0) {
        vnode_settag(node->vp, VT_APFS);
        if (type != VDIR && node->info.links > 1)
            apfs_node_linked(node);
    }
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

static struct apfs_node *node_find(struct apfs_mounted *m, uint64_t ino)
{
    struct apfs_node *node;

    LIST_FOREACH(node, node_bucket(m, ino), link)
    {
        if (node->ino == ino)
            break;
    }
    return node;
}

bool apfs_node_in_use(struct apfs_mounted *m, uint64_t ino)
{
    bool found;

    lck_mtx_lock(m->node_lock);
    found = node_find(m, ino) != NULL;
    lck_mtx_unlock(m->node_lock);
    return found;
}

int apfs_node_get(struct apfs_mounted *m, uint64_t ino, vnode_t *vpp)
{
    struct apfs_node *fresh = NULL;
    struct apfs_node *node;
    vnode_t leaving = NULLVP;
    uint32_t leaving_vid = 0;
    vnode_t vp = NULLVP;
    int error;

    for (;;) {
        uint32_t vid;

        lck_mtx_lock(m->node_lock);
        node = node_find(m, ino);
        if (node == NULL) {
            if (fresh == NULL) {
                lck_mtx_unlock(m->node_lock);
                fresh = node_new(m, ino);
                continue;
            }
            LIST_INSERT_HEAD(node_bucket(m, ino), fresh, link);
            lck_mtx_unlock(m->node_lock);
            break;
        }
        /* Its vnode is for others to look at once whoever makes it is done. */
        vp = (node->state & APFS_NODE_ATTACHING) ? NULLVP : node->vp;
        vid = vp != NULLVP ? vnode_vid(vp) : 0;
        if (vp == NULLVP || (vp == leaving && vid == leaving_vid)) {
            node->state |= APFS_NODE_WAITED;
            /* The node may be gone on waking, so look for it again. */
            msleep(node, m->node_lock, PDROP | PINOD, "apfs_node", NULL);
            continue;
        }
        lck_mtx_unlock(m->node_lock);
        if (vnode_getwithvid(vp, vid) != 0) {
            /* The vnode is on its way out, and wakes who waits for the node to go with it. */
            leaving = vp;
            leaving_vid = vid;
            continue;
        }
        if (fresh != NULL)
            node_free(fresh);
        *vpp = vp;
        return 0;
    }

    error = node_load(fresh);
    if (error == 0)
        error = node_attach(fresh);
    lck_mtx_lock(m->node_lock);
    if (error != 0)
        LIST_REMOVE(fresh, link);
    node_settled(fresh);
    lck_mtx_unlock(m->node_lock);
    if (error != 0) {
        node_free(fresh);
        return error;
    }
    *vpp = fresh->vp;
    return 0;
}

/* ---- The names of a file that has several ---- */

void apfs_node_linked(struct apfs_node *node)
{
    node->linked = true;
    vnode_setmultipath(node->vp);
}

void apfs_node_reached(struct apfs_node *node, uint64_t link)
{
    const thread_t thread = current_thread();
    struct apfs_origins *fresh = NULL;
    struct apfs_origins *o;
    int i = 0;

    lck_mtx_lock(node->leaf);
    if (node->origins == NULL) {
        lck_mtx_unlock(node->leaf);
        fresh = IOMallocType(struct apfs_origins);
        lck_mtx_lock(node->leaf);
        if (node->origins == NULL) {
            node->origins = fresh;
            fresh = NULL;
        }
    }
    o = node->origins;
    while (i < APFS_ORIGINS - 1 && o->last[i].thread != thread && o->last[i].link != 0)
        i++;
    for (; i > 0; i--)
        o->last[i] = o->last[i - 1];
    o->last[0].thread = thread;
    o->last[0].link = link;
    lck_mtx_unlock(node->leaf);
    if (fresh != NULL)
        IOFreeType(fresh, struct apfs_origins);
}

/* The link this thread came by, or else the one somebody came by last; 0 if nobody did. */
static uint64_t node_origin(struct apfs_node *node)
{
    const thread_t thread = current_thread();
    uint64_t link = 0;
    int i;

    lck_mtx_lock(node->leaf);
    if (node->origins != NULL) {
        link = node->origins->last[0].link;
        for (i = 0; i < APFS_ORIGINS; i++) {
            if (node->origins->last[i].thread == thread) {
                link = node->origins->last[i].link;
                break;
            }
        }
    }
    lck_mtx_unlock(node->leaf);
    return link;
}

int apfs_node_link(struct apfs_node *node, struct apfs_link *link, uint8_t *name, size_t cap)
{
    const struct apfs_volume *vol = &node->mounted->volume;
    const uint64_t origin = node_origin(node);
    int rc = APFS_ERR_NOTFOUND;

    if (origin != 0)
        rc = apfs_volume_link_from(vol, node->ino, origin, link, name, cap);
    /* Without that name any more it has the one that its inode gets then: the first. */
    if (rc == APFS_ERR_NOTFOUND || (rc == APFS_ERR_OK && link->id != origin))
        rc = apfs_volume_link_from(vol, node->ino, 0, link, name, cap);
    return rc;
}

int apfs_next_link(struct apfs_mounted *m, uint64_t *id)
{
    struct apfs_file_info info;
    struct apfs_link link;
    uint64_t from = *id + 1;
    uint64_t ino;
    uint8_t *name;
    int rc;

    if (*id == 0 || *id == UINT64_MAX)
        return ENOENT;
    name = IOMallocZeroData(APFS_NAME_BYTES);
    if (name == NULL)
        return ENOMEM;
    lck_mtx_lock(m->core_lock);
    rc = apfs_volume_link_file(&m->volume, *id, &ino);
    if (rc == APFS_ERR_NOTFOUND) {
        /* It is the file's own number, and the first link comes next. With one name left the file
         * has no links to go through, though the record of that one is there (probes Q.6). */
        ino = *id;
        from = 0;
        rc = apfs_volume_stat(&m->volume, ino, &info);
        if (rc == APFS_ERR_OK && (S_ISDIR(info.mode) || info.links <= 1))
            from = UINT64_MAX;
    }
    if (rc == APFS_ERR_OK) {
        rc = apfs_volume_link_from(&m->volume, ino, from, &link, name, APFS_NAME_BYTES);
        if (rc == APFS_ERR_NOTFOUND) {
            link.id = 0;
            rc = APFS_ERR_OK;
        }
    }
    lck_mtx_unlock(m->core_lock);
    IOFreeData(name, APFS_NAME_BYTES);
    if (rc == APFS_ERR_OK)
        *id = link.id;
    return apfs_errno(rc);
}

/* The file that a link's number belongs to, as if it had been looked up by that name. */
static int node_by_link(struct apfs_mounted *m, uint64_t link, vnode_t *vpp)
{
    uint64_t ino = 0;
    int error;

    lck_mtx_lock(m->core_lock);
    error = apfs_errno(apfs_volume_link_file(&m->volume, link, &ino));
    lck_mtx_unlock(m->core_lock);
    if (error == 0 && (ino <= APFS_ROOT_INODE || ino == APFS_PRIVATE_INODE))
        error = EIO;
    if (error == 0)
        error = apfs_node_get(m, ino, vpp);
    if (error == 0)
        apfs_node_reached(apfs_node_of(*vpp), link);
    return error;
}

int apfs_node_by_number(struct apfs_mounted *m, uint64_t ino, vnode_t *vpp)
{
    struct apfs_node *node;
    size_t length = 0;
    uint8_t *name;
    int error;

    /* What waits in the private directory for its last user has no name to be found by. */
    if (ino < APFS_ROOT_INODE || ino == APFS_PRIVATE_INODE)
        return ENOENT;
    error = apfs_node_get(m, ino, vpp);
    if (error == ENOENT)
        error = node_by_link(m, ino, vpp);
    if (error != 0 || ino == APFS_ROOT_INODE)
        return error;
    node = apfs_node_of(*vpp);
    /* A path is built from the names of vnodes, so this one needs its own. */
    name = IOMallocZeroData(APFS_NAME_BYTES + 1);
    if (name == NULL) {
        error = ENOMEM;
    }
    else {
        struct apfs_file_info info;

        apfs_node_info(node, &info);
        lck_mtx_lock(m->core_lock);
        if (node->hidden || node->gone || info.parent_id == APFS_PRIVATE_INODE)
            error = APFS_ERR_NOTFOUND;
        else if (S_ISDIR(info.mode) || info.links <= 1)
            error = apfs_volume_name(&m->volume, node->ino, name, APFS_NAME_BYTES, &length);
        else
            error = APFS_ERR_OK; /* the VFS asks for its name, by which it was reached */
        if (length != 0)
            vnode_update_identity(*vpp, NULLVP, (const char *)name, (int)length, 0,
                                  VNODE_UPDATE_NAME);
        lck_mtx_unlock(m->core_lock);
        error = apfs_errno(error);
        IOFreeData(name, APFS_NAME_BYTES + 1);
    }
    if (error != 0) {
        vnode_put(*vpp);
        *vpp = NULLVP;
    }
    return error;
}

/* ---- What a node keeps of its inode ---- */

static void overlay(struct apfs_file_info *info, const struct apfs_file_change *c)
{
    if (c->set & APFS_SET_MODE)
        info->mode = (uint16_t)((info->mode & S_IFMT) | (c->mode & ALLPERMS));
    if (c->set & APFS_SET_OWNER)
        info->owner = c->owner;
    if (c->set & APFS_SET_GROUP)
        info->group = c->group;
    if (c->set & APFS_SET_FLAGS)
        info->bsd_flags = c->bsd_flags;
    if (c->set & APFS_SET_CREATE_TIME)
        info->create_time = c->create_time;
    if (c->set & APFS_SET_MOD_TIME)
        info->mod_time = c->mod_time;
    if (c->set & APFS_SET_CHANGE_TIME)
        info->change_time = c->change_time;
    if (c->set & APFS_SET_ACCESS_TIME)
        info->access_time = c->access_time;
    if (c->set & APFS_SET_WRITTEN)
        info->generation++;
}

static void merge(struct apfs_file_change *into, const struct apfs_file_change *c)
{
    if (c->set & APFS_SET_MODE)
        into->mode = c->mode;
    if (c->set & APFS_SET_OWNER)
        into->owner = c->owner;
    if (c->set & APFS_SET_GROUP)
        into->group = c->group;
    if (c->set & APFS_SET_FLAGS)
        into->bsd_flags = c->bsd_flags;
    if (c->set & APFS_SET_CREATE_TIME)
        into->create_time = c->create_time;
    if (c->set & APFS_SET_MOD_TIME)
        into->mod_time = c->mod_time;
    if (c->set & APFS_SET_CHANGE_TIME)
        into->change_time = c->change_time;
    if (c->set & APFS_SET_ACCESS_TIME)
        into->access_time = c->access_time;
    into->set |= c->set;
}

int apfs_node_refresh(struct apfs_node *node)
{
    struct apfs_file_info info;
    bool invisible;
    int error = info_read(node, &info);

    if (error != APFS_ERR_OK)
        return error;
    invisible = is_invisible(node, &info);
    lck_mtx_lock(node->leaf);
    node->info = info;
    node->invisible = invisible;
    overlay(&node->info, &node->pending);
    node->stale = false;
    lck_mtx_unlock(node->leaf);
    return APFS_ERR_OK;
}

void apfs_node_stale(struct apfs_node *node)
{
    lck_mtx_lock(node->leaf);
    node->stale = true;
    lck_mtx_unlock(node->leaf);
}

void apfs_node_info(struct apfs_node *node, struct apfs_file_info *info)
{
    bool stale;

    lck_mtx_lock(node->leaf);
    stale = node->stale && !node->gone;
    lck_mtx_unlock(node->leaf);
    if (stale) {
        /* If that fails it shows what it last was. */
        lck_mtx_lock(node->mounted->core_lock);
        (void)apfs_node_refresh(node);
        lck_mtx_unlock(node->mounted->core_lock);
    }
    lck_mtx_lock(node->leaf);
    *info = node->info;
    if (node->invisible)
        info->bsd_flags |= UF_HIDDEN;
    if (node->data != NULL) {
        info->size = node->size;
        info->allocated += node->reserved.bytes;
    }
    lck_mtx_unlock(node->leaf);
}

bool apfs_node_compressed(struct apfs_node *node)
{
    bool is;

    lck_mtx_lock(node->leaf);
    is = (node->info.bsd_flags & UF_COMPRESSED) != 0;
    lck_mtx_unlock(node->leaf);
    return is;
}

void apfs_node_queue(struct apfs_node *node)
{
    struct apfs_mounted *m = node->mounted;

    if (atomic_load(&node->queued))
        return;
    lck_mtx_lock(m->node_lock);
    if (!atomic_load(&node->queued)) {
        LIST_INSERT_HEAD(&m->changed, node, changed_link);
        atomic_store(&node->queued, true);
    }
    lck_mtx_unlock(m->node_lock);
}

void apfs_node_pend(struct apfs_node *node, const struct apfs_file_change *change)
{
    if (node->mounted->writer == NULL)
        return;
    lck_mtx_lock(node->leaf);
    if (!node->gone) {
        merge(&node->pending, change);
        overlay(&node->info, change);
    }
    lck_mtx_unlock(node->leaf);
    apfs_node_queue(node);
    apfs_work(node->mounted, APFS_WORK_CHANGED);
}

void apfs_node_modified(struct apfs_node *node)
{
    const uint64_t now = apfs_now();
    const struct apfs_file_change change = {
        .set = APFS_SET_MOD_TIME | APFS_SET_CHANGE_TIME | APFS_SET_WRITTEN,
        .mod_time = now,
        .change_time = now,
    };

    apfs_node_pend(node, &change);
}

/*
 * The access time moves when it is older than the last write, unless the mount wants every access
 * in it. How old it is says nothing, nor does a change of anything but the contents (probes Q.5).
 */
void apfs_node_accessed(struct apfs_node *node)
{
    struct apfs_mounted *m = node->mounted;
    struct apfs_file_change change = {.set = APFS_SET_ACCESS_TIME, .access_time = apfs_now()};
    const uint64_t flags = vfs_flags(m->mp);
    bool wanted;
    int rc;

    if (m->writer == NULL || atomic_load(&m->stopped) || (flags & (MNT_NOATIME | MNT_RDONLY)) != 0)
        return;
    lck_mtx_lock(node->leaf);
    wanted = (flags & MNT_STRICTATIME) != 0 || node->info.access_time < node->info.mod_time;
    lck_mtx_unlock(node->leaf);
    if (!wanted)
        return;
    if (!vnode_isdir(node->vp)) {
        apfs_node_pend(node, &change);
        return;
    }
    /* A directory may go out of use under core_lock, so nothing of it waits. */
    if (apfs_change_begin(m) != 0)
        return;
    do
        rc = node->gone || node->hidden ? APFS_ERR_OK
                                        : apfs_volume_setattr(&m->volume, node->ino, &change);
    while (apfs_change_again(m, &rc));
    lck_mtx_lock(node->leaf);
    node->info.access_time = change.access_time;
    lck_mtx_unlock(node->leaf);
    (void)apfs_change_end(m, rc);
}

int apfs_node_settle(struct apfs_node *node)
{
    struct apfs_mounted *m = node->mounted;
    struct apfs_file_change change;
    int rc = APFS_ERR_OK;
    int error;

    lck_mtx_lock(node->leaf);
    change.set = node->pending.set;
    lck_mtx_unlock(node->leaf);
    if (change.set == 0 || node->gone)
        return 0;
    error = apfs_change_begin(m);
    if (error != 0)
        return error;
    do {
        lck_mtx_lock(node->leaf);
        change = node->pending;
        memset(&node->pending, 0, sizeof(node->pending));
        lck_mtx_unlock(node->leaf);
        if (change.set == 0)
            break;
        rc = apfs_volume_setattr(&m->volume, node->ino, &change);
        lck_mtx_lock(node->leaf);
        if (rc != APFS_ERR_OK) {
            /* It waits for the next try, below what others have changed since. */
            merge(&change, &node->pending);
            node->pending = change;
        }
        node->stale = true;
        lck_mtx_unlock(node->leaf);
    } while (apfs_change_again(m, &rc));
    return apfs_change_end(m, rc);
}

/* ---- The end of a node ---- */

/*
 * The last user is gone. This may come while core_lock is held, when a file moves and its old
 * directory goes out of use with that, so a directory leaves everything to the worker.
 */
void apfs_node_inactive(vnode_t vp)
{
    struct apfs_node *node = apfs_node_of(vp);
    bool delete;

    if (node == NULL)
        return;
    if (node->data != NULL) {
        lck_rw_lock_exclusive(node->data);
        node->opened = vnode_isinuse(vp, 0);
        lck_rw_unlock_exclusive(node->data);
        if (node->opened)
            return;
    }
    lck_mtx_lock(node->leaf);
    delete = node->hidden && !node->gone;
    if (delete &&node->data == NULL)
        node->gone = true;
    lck_mtx_unlock(node->leaf);
    if (!delete)
        return;
    if (node->data != NULL) {
        lck_rw_lock_exclusive(node->data);
        if (!node->gone)
            apfs_file_discard(node);
        lck_rw_unlock_exclusive(node->data);
    }
    else {
        apfs_removed_add(node->mounted, node->ino);
    }
}

void apfs_node_reclaim(vnode_t vp)
{
    struct apfs_node *node = apfs_node_of(vp);
    struct apfs_mounted *m;

    if (node == NULL)
        return;
    m = node->mounted;
    apfs_node_inactive(vp);
    if (node->data != NULL)
        apfs_write_wait(node);
    /* Whoever looks for the inode next reads it from the tree. Nobody can ask the file any more
     * for what it could not write, so whoever asks the volume next hears of it. */
    if (!vnode_isdir(vp) && !node->gone) {
        int error = apfs_node_settle(node);

        if (error == 0)
            error = atomic_load(&node->write_error);
        if (error != 0)
            apfs_write_lost(m, error);
    }
    if (node->data != NULL)
        apfs_file_unreserve(node, 0, UINT64_MAX);
    vnode_removefsref(vp);
    lck_mtx_lock(m->node_lock);
    LIST_REMOVE(node, link);
    if (atomic_load(&node->queued))
        LIST_REMOVE(node, changed_link);
    if (node->state & APFS_NODE_WAITED)
        wakeup(node);
    lck_mtx_unlock(m->node_lock);
    vnode_clearfsnode(vp);
    node_free(node);
}

/* ---- Blocks ---- */

int apfs_node_extent_locked(struct apfs_node *node, uint64_t offset, struct apfs_extent *out)
{
    struct apfs_mounted *m = node->mounted;
    uint64_t stream;
    int error;

    lck_mtx_lock(node->leaf);
    if (offset >= node->extent.offset && offset - node->extent.offset < node->extent.length) {
        *out = node->extent;
        lck_mtx_unlock(node->leaf);
        return APFS_ERR_OK;
    }
    stream = node->info.private_id;
    lck_mtx_unlock(node->leaf);
    error = apfs_volume_extent(&m->volume, stream, offset, out);
    if (error == APFS_ERR_OK && (offset < out->offset || offset - out->offset >= out->length))
        error = APFS_ERR_CORRUPT;
    if (error == APFS_ERR_OK) {
        lck_mtx_lock(node->leaf);
        node->extent = *out;
        lck_mtx_unlock(node->leaf);
    }
    return error;
}

int apfs_node_extent(struct apfs_node *node, uint64_t offset, struct apfs_extent *out)
{
    int error;

    lck_mtx_lock(node->leaf);
    if (offset >= node->extent.offset && offset - node->extent.offset < node->extent.length) {
        *out = node->extent;
        lck_mtx_unlock(node->leaf);
        return 0;
    }
    lck_mtx_unlock(node->leaf);
    lck_mtx_lock(node->mounted->core_lock);
    error = apfs_node_extent_locked(node, offset, out);
    lck_mtx_unlock(node->mounted->core_lock);
    return apfs_errno(error);
}
