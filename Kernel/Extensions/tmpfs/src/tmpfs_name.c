/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* The names in a directory: finding, making, linking, removing and moving them, and listing. */

#include <sys/param.h>

#include <sys/dirent.h>
#include <sys/errno.h>
#include <sys/namei.h>
#include <sys/stat.h>
#include <sys/systm.h>
#include <sys/uio.h>

#include <IOKit/IOLib.h>

#include "tmpfs_vfs.h"

#define LISTING_BUFFER 131072u
/* The position after "." */
#define COOKIE_DOTDOT 1ull

/* ---- Finding ---- */

/* The hash of a name that a directory could have. */
static int name_check(struct tmpfs_volume *v, const struct componentname *cnp, uint64_t *hash)
{
    uint32_t characters = 0;

    if (cnp->cn_namelen > (int)TMPFS_NAME_BYTES)
        return ENAMETOOLONG;
    for (int i = 0; i < cnp->cn_namelen; i++)
        characters += ((uint8_t)cnp->cn_nameptr[i] & 0xc0) != 0x80;
    if (characters > TMPFS_NAME_CHARACTERS)
        return ENAMETOOLONG;
    return tmpfs_name_hash(&v->naming, cnp->cn_nameptr, (size_t)cnp->cn_namelen, hash);
}

static struct tmpfs_entry *entry_find(struct tmpfs_node *dir, const struct componentname *cnp,
                                      uint64_t hash)
{
    return tmpfs_directory_find(&dir->directory, &dir->volume->naming, hash, cnp->cn_nameptr,
                                (size_t)cnp->cn_namelen);
}

/* The directory a node is in, with a reference: its first, if it is a file with more. */
static struct tmpfs_node *parent_of(struct tmpfs_node *node)
{
    struct tmpfs_node *parent = NULL;

    lck_mtx_lock(node->leaf);
    if (node->entry != NULL) {
        parent = node->entry->parent;
        tmpfs_node_reference(parent);
    }
    lck_mtx_unlock(node->leaf);
    return parent;
}

/* Tells the VFS by which name a vnode was found, while that is still its name. */
static void name_publish(vnode_t dvp, struct tmpfs_entry *entry, vnode_t vp,
                         const struct componentname *cnp)
{
    struct componentname stored = *cnp;

    /* The name is the one it was given, whatever case the caller used. */
    stored.cn_pnbuf = entry->name;
    stored.cn_pnlen = (int)entry->length + 1;
    stored.cn_nameptr = entry->name;
    stored.cn_namelen = (int)entry->length;
    stored.cn_hash = 0;
    vnode_update_identity(vp, dvp, stored.cn_nameptr, stored.cn_namelen, 0,
                          VNODE_UPDATE_PARENT | VNODE_UPDATE_NAME);
    if (cnp->cn_flags & MAKEENTRY)
        cache_enter(dvp, vp, &stored);
}

static int lookup_name(vnode_t dvp, struct componentname *cnp, vnode_t *vpp)
{
    struct tmpfs_node *dir = tmpfs_node_of(dvp);
    struct tmpfs_entry *entry;
    struct tmpfs_node *node;
    uint64_t version;
    uint64_t hash;
    vnode_t vp = NULLVP;
    int error;

    error = name_check(dir->volume, cnp, &hash);
    if (error != 0)
        return error;

    lck_rw_lock_shared(dir->lock);
    entry = entry_find(dir, cnp, hash);
    if (entry == NULL) {
        if ((cnp->cn_flags & MAKEENTRY) && cnp->cn_nameiop != CREATE && cnp->cn_nameiop != RENAME) {
            /* Whoever makes the name has the lock exclusive, and forgets this. */
            atomic_store(&dir->names_not_found, true);
            cache_enter(dvp, NULLVP, cnp);
        }
        lck_rw_unlock_shared(dir->lock);
        return ENOENT;
    }
    node = entry->node;
    tmpfs_node_reference(node);
    version = dir->version;
    lck_rw_unlock_shared(dir->lock);

    /* Making a vnode may take another file's away, and wait for it: not under a lock. */
    error = tmpfs_node_vnode(node, &vp);
    if (error == 0) {
        lck_rw_lock_shared(dir->lock);
        if (version != dir->version) {
            entry = entry_find(dir, cnp, hash);
            if (entry != NULL && entry->node != node)
                entry = NULL;
        }
        if (entry != NULL)
            name_publish(dvp, entry, vp, cnp);
        lck_rw_unlock_shared(dir->lock);
        *vpp = vp;
    }
    tmpfs_node_release(node);
    return error;
}

int tmpfs_vnop_lookup(struct vnop_lookup_args *ap)
{
    struct componentname *cnp = ap->a_cnp;
    vnode_t dvp = ap->a_dvp;
    struct tmpfs_node *dir = tmpfs_node_of(dvp);
    int error;

    *ap->a_vpp = NULLVP;
    if (!vnode_isdir(dvp))
        return ENOTDIR;
    if (cnp->cn_namelen == 1 && cnp->cn_nameptr[0] == '.') {
        error = vnode_get(dvp);
        if (error == 0)
            *ap->a_vpp = dvp;
        return error;
    }
    if (cnp->cn_flags & ISDOTDOT) {
        struct tmpfs_node *parent = parent_of(dir);

        if (parent == NULL && dir == dir->volume->root) {
            parent = dir;
            tmpfs_node_reference(parent);
        }
        if (parent == NULL)
            return ENOENT; /* it was removed, and is still somebody's working directory */
        error = tmpfs_node_vnode(parent, ap->a_vpp);
        tmpfs_node_release(parent);
        return error;
    }
    error = cache_lookup(dvp, ap->a_vpp, cnp);
    if (error == -1)
        return 0;
    if (error == 0)
        error = lookup_name(dvp, cnp, ap->a_vpp);
    if (error == ENOENT && (cnp->cn_flags & ISLASTCN) &&
        (cnp->cn_nameiop == CREATE || cnp->cn_nameiop == RENAME))
        return EJUSTRETURN;
    return error;
}

/* ---- Making ---- */

/* The directory's lock is held exclusive in all of these. */

static void directory_changed(struct tmpfs_node *dir, vnode_t dvp, bool added)
{
    dir->version++;
    if (added && dir->names_not_found) {
        cache_purge_negatives(dvp);
        dir->names_not_found = false;
    }
    tmpfs_node_touch(dir, TMPFS_MODIFIED);
}

/* A name comes with a reference to its node, and another to its directory. */
static void entry_add(struct tmpfs_node *dir, struct tmpfs_entry *entry, struct tmpfs_node *node)
{
    entry->node = node;
    entry->parent = dir;
    nanotime(&entry->added);
    tmpfs_node_reference(dir);
    tmpfs_directory_insert(&dir->directory, entry);
    lck_mtx_lock(node->leaf);
    entry->next = node->entry;
    node->entry = entry;
    node->links++;
    tmpfs_node_touch_locked(node, TMPFS_CHANGED);
    lck_mtx_unlock(node->leaf);
}

/* The references of the name stay with the caller, who has the vnodes as well. */
static void entry_take(struct tmpfs_node *dir, struct tmpfs_entry *entry)
{
    struct tmpfs_node *node = entry->node;
    struct tmpfs_entry **at;

    tmpfs_directory_remove(&dir->directory, entry);
    lck_mtx_lock(node->leaf);
    for (at = &node->entry; *at != entry; at = &(*at)->next)
        continue;
    *at = entry->next;
    node->links--;
    tmpfs_node_touch_locked(node, TMPFS_CHANGED);
    lck_mtx_unlock(node->leaf);
}

static void entry_drop(struct tmpfs_entry *entry)
{
    struct tmpfs_node *node = entry->node;
    struct tmpfs_node *dir = entry->parent;

    tmpfs_entry_free(&dir->volume->space, entry);
    tmpfs_node_release(node);
    tmpfs_node_release(dir);
}

static bool removed(const struct tmpfs_node *dir)
{
    return dir->links == 0;
}

/* The names of a directory count its links, as on APFS: not its own two. */
static int make(vnode_t dvp, struct componentname *cnp, struct vnode_attr *vap, enum vtype type,
                const char *target, vfs_context_t context, vnode_t *vpp)
{
    struct tmpfs_node *dir = tmpfs_node_of(dvp);
    struct tmpfs_volume *v = dir->volume;
    struct tmpfs_entry *entry;
    struct tmpfs_node *node = NULL;
    uint64_t hash;
    int error;

    *vpp = NULLVP;
    error = name_check(v, cnp, &hash);
    if (error != 0)
        return error;
    error = tmpfs_node_new(v, type, &node);
    if (error != 0)
        return error;
    entry = tmpfs_entry_new(&v->space, cnp->cn_nameptr, (size_t)cnp->cn_namelen, hash);
    if (entry == NULL)
        error = ENOSPC;
    if (error == 0 && target != NULL) {
        const size_t length = strlen(target);

        if (!tmpfs_space_take(&v->space, length + 1)) {
            error = ENOSPC;
        }
        else {
            node->target = tmpfs_host_data_new(length + 1);
            if (node->target == NULL) {
                tmpfs_space_give(&v->space, length + 1);
                error = ENOMEM;
            }
            else {
                memcpy(node->target, target, length);
                node->size = length;
            }
        }
    }
    if (error == 0)
        error = tmpfs_node_describe(node, vap, context);
    if (error != 0) {
        if (entry != NULL)
            tmpfs_entry_free(&v->space, entry);
        tmpfs_node_release(node);
        return error;
    }

    /* The reference it was made with goes with its name, and this one is for its vnode. */
    tmpfs_node_reference(node);
    lck_rw_lock_exclusive(dir->lock);
    if (removed(dir))
        error = ENOENT;
    else if (entry_find(dir, cnp, hash) != NULL)
        error = EEXIST;
    else {
        entry_add(dir, entry, node);
        directory_changed(dir, dvp, true);
    }
    lck_rw_unlock_exclusive(dir->lock);
    if (error != 0) {
        tmpfs_entry_free(&v->space, entry);
        tmpfs_node_release(node);
        tmpfs_node_release(node);
        return error;
    }

    error = tmpfs_node_vnode(node, vpp);
    if (error == 0) {
        lck_rw_lock_shared(dir->lock);
        entry = entry_find(dir, cnp, hash);
        if (entry != NULL && entry->node == node)
            name_publish(dvp, entry, *vpp, cnp);
        lck_rw_unlock_shared(dir->lock);
    }
    tmpfs_node_release(node);
    return error;
}

int tmpfs_vnop_create(struct vnop_create_args *ap)
{
    const enum vtype type = ap->a_vap->va_type;

    if (type != VREG && type != VSOCK && type != VFIFO)
        return EINVAL;
    return make(ap->a_dvp, ap->a_cnp, ap->a_vap, type, NULL, ap->a_context, ap->a_vpp);
}

int tmpfs_vnop_mknod(struct vnop_mknod_args *ap)
{
    const enum vtype type = ap->a_vap->va_type;

    if (type != VREG && type != VSOCK && type != VFIFO && type != VBLK && type != VCHR)
        return EINVAL;
    return make(ap->a_dvp, ap->a_cnp, ap->a_vap, type, NULL, ap->a_context, ap->a_vpp);
}

int tmpfs_vnop_mkdir(struct vnop_mkdir_args *ap)
{
    return make(ap->a_dvp, ap->a_cnp, ap->a_vap, VDIR, NULL, ap->a_context, ap->a_vpp);
}

int tmpfs_vnop_symlink(struct vnop_symlink_args *ap)
{
    return make(ap->a_dvp, ap->a_cnp, ap->a_vap, VLNK, ap->a_target, ap->a_context, ap->a_vpp);
}

int tmpfs_vnop_link(struct vnop_link_args *ap)
{
    struct tmpfs_node *dir = tmpfs_node_of(ap->a_tdvp);
    struct tmpfs_node *node = tmpfs_node_of(ap->a_vp);
    struct tmpfs_volume *v = dir->volume;
    struct tmpfs_entry *entry;
    uint64_t hash;
    uint32_t links;
    int error;

    if (vnode_mount(ap->a_vp) != vnode_mount(ap->a_tdvp))
        return EXDEV;
    if (node->type == VDIR)
        return EPERM;
    error = name_check(v, ap->a_cnp, &hash);
    if (error != 0)
        return error;
    entry = tmpfs_entry_new(&v->space, ap->a_cnp->cn_nameptr, (size_t)ap->a_cnp->cn_namelen, hash);
    if (entry == NULL)
        return ENOSPC;
    tmpfs_node_reference(node);
    lck_rw_lock_exclusive(dir->lock);
    lck_mtx_lock(node->leaf);
    links = node->links;
    lck_mtx_unlock(node->leaf);
    if (removed(dir) || links == 0)
        error = ENOENT; /* a file whose last name is gone gets no other */
    else if (links >= LINK_MAX)
        error = EMLINK;
    else if (entry_find(dir, ap->a_cnp, hash) != NULL)
        error = EEXIST;
    else {
        entry_add(dir, entry, node);
        directory_changed(dir, ap->a_tdvp, true);
    }
    lck_rw_unlock_exclusive(dir->lock);
    if (error != 0) {
        tmpfs_entry_free(&v->space, entry);
        tmpfs_node_release(node);
    }
    return error;
}

/* ---- Removing ---- */

/* The entry that the VFS found a vnode by, or NULL if the name has gone or changed hands. */
static struct tmpfs_entry *entry_of(struct tmpfs_node *dir, const struct componentname *cnp,
                                    vnode_t vp, int *error)
{
    struct tmpfs_entry *entry;
    uint64_t hash;

    *error = name_check(dir->volume, cnp, &hash);
    if (*error != 0)
        return NULL;
    entry = entry_find(dir, cnp, hash);
    if (entry == NULL || entry->node != tmpfs_node_of(vp)) {
        cache_purge(vp);
        *error = ENOENT;
        return NULL;
    }
    return entry;
}

int tmpfs_vnop_remove(struct vnop_remove_args *ap)
{
    struct tmpfs_node *dir = tmpfs_node_of(ap->a_dvp);
    struct tmpfs_node *node = tmpfs_node_of(ap->a_vp);
    struct tmpfs_entry *entry;
    int error;

    if (node->type == VDIR)
        return EPERM;
    if ((ap->a_flags & VNODE_REMOVE_NODELETEBUSY) && vnode_isinuse(ap->a_vp, 0))
        return EBUSY;
    lck_rw_lock_exclusive(dir->lock);
    entry = entry_of(dir, ap->a_cnp, ap->a_vp, &error);
    if (entry != NULL) {
        entry_take(dir, entry);
        cache_purge(ap->a_vp);
        directory_changed(dir, ap->a_dvp, false);
    }
    lck_rw_unlock_exclusive(dir->lock);
    if (entry != NULL) {
        /* With its last user the vnode goes, and the contents with it. */
        if (node->links == 0)
            vnode_recycle(ap->a_vp);
        entry_drop(entry);
    }
    return error;
}

int tmpfs_vnop_rmdir(struct vnop_rmdir_args *ap)
{
    struct tmpfs_node *dir = tmpfs_node_of(ap->a_dvp);
    struct tmpfs_node *node = tmpfs_node_of(ap->a_vp);
    struct tmpfs_entry *entry;
    int error;

    if (node->type != VDIR)
        return ENOTDIR;
    if (node == dir)
        return EINVAL;
    lck_rw_lock_exclusive(dir->lock);
    entry = entry_of(dir, ap->a_cnp, ap->a_vp, &error);
    if (entry != NULL) {
        lck_rw_lock_exclusive(node->lock);
        if (node->directory.count != 0) {
            entry = NULL;
            error = ENOTEMPTY;
        }
        else {
            entry_take(dir, entry);
            cache_purge(ap->a_vp);
            directory_changed(dir, ap->a_dvp, false);
        }
        lck_rw_unlock_exclusive(node->lock);
    }
    lck_rw_unlock_exclusive(dir->lock);
    if (entry != NULL) {
        vnode_recycle(ap->a_vp);
        entry_drop(entry);
    }
    return error;
}

/* ---- Moving ---- */

/* Whether a directory is another, or above it. The rename lock is held, so no path changes. */
static bool above(struct tmpfs_node *upper, struct tmpfs_node *lower)
{
    struct tmpfs_node *at = lower;
    bool found;

    tmpfs_node_reference(at);
    while (at != upper) {
        struct tmpfs_node *parent = parent_of(at);

        tmpfs_node_release(at);
        if (parent == NULL)
            return false;
        at = parent;
    }
    found = at == upper;
    tmpfs_node_release(at);
    return found;
}

static void lock_both(struct tmpfs_node *a, struct tmpfs_node *b)
{
    if (a == b) {
        lck_rw_lock_exclusive(a->lock);
        return;
    }
    if (above(b, a) || (!above(a, b) && b < a)) {
        struct tmpfs_node *t = a;

        a = b;
        b = t;
    }
    lck_rw_lock_exclusive(a->lock);
    lck_rw_lock_exclusive(b->lock);
}

struct move {
    vnode_t from_dvp;
    vnode_t from_vp;
    struct componentname *from_cnp;
    vnode_t to_dvp;
    vnode_t to_vp;
    struct componentname *to_cnp;
    vfs_rename_flags_t flags;
};

/* Exchanges what two names stand for. */
static void swap_entries(struct tmpfs_entry *a, struct tmpfs_entry *b)
{
    struct tmpfs_node *node = a->node;
    struct tmpfs_entry **at;

    lck_mtx_lock(node->leaf);
    for (at = &node->entry; *at != a; at = &(*at)->next)
        continue;
    *at = a->next;
    lck_mtx_unlock(node->leaf);

    lck_mtx_lock(b->node->leaf);
    for (at = &b->node->entry; *at != b; at = &(*at)->next)
        continue;
    *at = b->next;
    a->node = b->node;
    a->next = a->node->entry;
    a->node->entry = a;
    tmpfs_node_touch_locked(a->node, TMPFS_CHANGED);
    lck_mtx_unlock(a->node->leaf);

    lck_mtx_lock(node->leaf);
    b->node = node;
    b->next = node->entry;
    node->entry = b;
    tmpfs_node_touch_locked(node, TMPFS_CHANGED);
    lck_mtx_unlock(node->leaf);
}

/*
 * Both directories are locked, and the shape of the tree if they are two. The new entry is given
 * up to the caller again if it is not used, and so are those that are left over.
 */
static int move_locked(const struct move *m, struct tmpfs_entry **fresh, uint64_t to_hash,
                       struct tmpfs_entry **gone, struct tmpfs_entry **replaced)
{
    struct tmpfs_node *from_dir = tmpfs_node_of(m->from_dvp);
    struct tmpfs_node *to_dir = tmpfs_node_of(m->to_dvp);
    struct tmpfs_node *node = tmpfs_node_of(m->from_vp);
    struct tmpfs_node *target = m->to_vp != NULLVP ? tmpfs_node_of(m->to_vp) : NULL;
    struct tmpfs_entry *from;
    struct tmpfs_entry *to;
    int error;

    if (removed(from_dir) || removed(to_dir))
        return ENOENT;
    from = entry_of(from_dir, m->from_cnp, m->from_vp, &error);
    if (from == NULL)
        return error;
    to = entry_find(to_dir, m->to_cnp, to_hash);
    if ((to != NULL ? to->node : NULL) != target) {
        /* The name has another file, or none, since the caller's rights to it were checked. */
        if (m->to_vp != NULLVP)
            cache_purge(m->to_vp);
        return to != NULL && (m->flags & VFS_RENAME_EXCL) ? EEXIST : ENOENT;
    }
    if ((m->flags & VFS_RENAME_EXCL) && to != NULL && to != from)
        return EEXIST;
    if (from_dir != to_dir) {
        /* Not into itself, nor into anything under it. */
        if (node->type == VDIR && above(node, to_dir))
            return EINVAL;
        if (target != NULL && target->type == VDIR && above(target, from_dir))
            return (m->flags & VFS_RENAME_SWAP) ? EINVAL : ENOTEMPTY;
    }

    if (m->flags & VFS_RENAME_SWAP) {
        if (to == NULL)
            return ENOENT;
        if (node != target)
            swap_entries(from, to);
        cache_purge(m->to_vp);
    }
    else {
        if (to != NULL && to != from) {
            if (node == target)
                return 0; /* two names of one file: there is nothing to do */
            if (node->type == VDIR && target->type != VDIR)
                return ENOTDIR;
            if (node->type != VDIR && target->type == VDIR)
                return EISDIR;
            if (target->type == VDIR) {
                bool empty;

                lck_rw_lock_exclusive(target->lock);
                empty = target->directory.count == 0;
                if (empty)
                    entry_take(to_dir, to);
                lck_rw_unlock_exclusive(target->lock);
                if (!empty)
                    return ENOTEMPTY;
            }
            else {
                entry_take(to_dir, to);
            }
            cache_purge(m->to_vp);
            *replaced = to;
        }
        /* The file never is without a name, or its last one would look like its removal. */
        tmpfs_node_reference(node);
        entry_add(to_dir, *fresh, node);
        *fresh = NULL;
        entry_take(from_dir, from);
        *gone = from;
    }
    cache_purge(m->from_vp);
    directory_changed(from_dir, m->from_dvp, from_dir == to_dir);
    if (from_dir != to_dir)
        directory_changed(to_dir, m->to_dvp, true);
    return 0;
}

static int move(const struct move *m)
{
    struct tmpfs_node *from_dir = tmpfs_node_of(m->from_dvp);
    struct tmpfs_node *to_dir = tmpfs_node_of(m->to_dvp);
    struct tmpfs_volume *v = from_dir->volume;
    struct tmpfs_entry *replaced = NULL;
    struct tmpfs_entry *fresh = NULL;
    struct tmpfs_entry *gone = NULL;
    uint64_t hash;
    int error;

    if (m->flags & ~(vfs_rename_flags_t)(VFS_RENAME_SWAP | VFS_RENAME_EXCL))
        return ENOTSUP;
    if ((m->flags & VFS_RENAME_SWAP) && (m->flags & VFS_RENAME_EXCL))
        return EINVAL;
    if (tmpfs_node_of(m->from_vp) == v->root ||
        (m->to_vp != NULLVP && tmpfs_node_of(m->to_vp) == v->root))
        return EINVAL;
    error = name_check(v, m->to_cnp, &hash);
    if (error != 0)
        return error;
    /* What can fail for want of space comes before what cannot be undone. */
    if ((m->flags & VFS_RENAME_SWAP) == 0) {
        fresh =
            tmpfs_entry_new(&v->space, m->to_cnp->cn_nameptr, (size_t)m->to_cnp->cn_namelen, hash);
        if (fresh == NULL)
            return ENOSPC;
    }

    if (from_dir != to_dir)
        lck_mtx_lock(v->rename_lock);
    lock_both(from_dir, to_dir);
    error = move_locked(m, &fresh, hash, &gone, &replaced);
    lck_rw_unlock_exclusive(from_dir->lock);
    if (from_dir != to_dir) {
        lck_rw_unlock_exclusive(to_dir->lock);
        lck_mtx_unlock(v->rename_lock);
    }

    if (replaced != NULL) {
        if (replaced->node->links == 0)
            vnode_recycle(m->to_vp);
        entry_drop(replaced);
    }
    if (gone != NULL)
        entry_drop(gone);
    if (fresh != NULL)
        tmpfs_entry_free(&v->space, fresh);
    return error;
}

int tmpfs_vnop_rename(struct vnop_rename_args *ap)
{
    const struct move m = {
        ap->a_fdvp, ap->a_fvp, ap->a_fcnp, ap->a_tdvp, ap->a_tvp, ap->a_tcnp, 0,
    };

    return move(&m);
}

int tmpfs_vnop_renamex(struct vnop_renamex_args *ap)
{
    const struct move m = {
        ap->a_fdvp, ap->a_fvp, ap->a_fcnp, ap->a_tdvp, ap->a_tvp, ap->a_tcnp, ap->a_flags,
    };

    return move(&m);
}

/* ---- Listing ---- */

struct listing {
    uint8_t *buffer;
    size_t size;
    size_t used;
    int count;
    int flags;
};

/* Adds an entry in the form that was asked for, or answers false when it does not fit. */
static bool listing_add(struct listing *l, uint64_t ino, enum vtype type, const char *name,
                        uint32_t length, uint64_t next)
{
    uint8_t *at = l->buffer + l->used;
    size_t size;

    if (l->flags & VNODE_READDIR_EXTENDED) {
        struct direntry *e = (struct direntry *)(void *)at;

        if (l->flags & VNODE_READDIR_NAMEMAX)
            length = MIN(length, (uint32_t)NAME_MAX);
        size = roundup(offsetof(struct direntry, d_name) + length + 1, 8);
        if (size > l->size - l->used)
            return false;
        e->d_ino = ino;
        e->d_seekoff = next;
        e->d_reclen = (uint16_t)size;
        e->d_namlen = (uint16_t)length;
        e->d_type = (uint8_t)IFTODT(VTTOIF(type));
        memcpy(e->d_name, name, length);
    }
    else {
        struct dirent *e = (struct dirent *)(void *)at;

        /* This form has no room for a longer name. */
        length = MIN(length, (uint32_t)NAME_MAX);
        size = roundup(offsetof(struct dirent, d_name) + length + 1, 4);
        if (size > l->size - l->used)
            return false;
        e->d_ino = (__typeof__(e->d_ino))ino;
        e->d_reclen = (uint16_t)size;
        e->d_type = (uint8_t)IFTODT(VTTOIF(type));
        e->d_namlen = (uint8_t)length;
        memcpy(e->d_name, name, length);
    }
    l->used += size;
    l->count++;
    return true;
}

int tmpfs_vnop_readdir(struct vnop_readdir_args *ap)
{
    struct tmpfs_node *dir = tmpfs_node_of(ap->a_vp);
    const off_t start = uio_offset(ap->a_uio);
    const user_ssize_t space = uio_resid(ap->a_uio);
    struct listing l;
    uint64_t at = (uint64_t)start;
    bool end = false;
    int error = 0;

    if (ap->a_eofflag != NULL)
        *ap->a_eofflag = 0;
    if (ap->a_numdirent != NULL)
        *ap->a_numdirent = 0;
    if (!vnode_isdir(ap->a_vp))
        return ENOTDIR;
    if (start < 0 || space <= 0)
        return EINVAL;
    memset(&l, 0, sizeof(l));
    l.size = (size_t)MIN(space, (user_ssize_t)LISTING_BUFFER);
    l.flags = ap->a_flags;
    l.buffer = IOMallocZeroData(l.size);
    if (l.buffer == NULL)
        return ENOMEM;

    lck_rw_lock_shared(dir->lock);
    if (at == 0 && listing_add(&l, dir->ino, VDIR, ".", 1, COOKIE_DOTDOT))
        at = COOKIE_DOTDOT;
    if (at == COOKIE_DOTDOT) {
        struct tmpfs_node *parent = parent_of(dir);

        if (listing_add(&l, parent != NULL ? parent->ino : dir->ino, VDIR, "..", 2,
                        TMPFS_FIRST_COOKIE))
            at = TMPFS_FIRST_COOKIE;
        if (parent != NULL)
            tmpfs_node_release(parent);
    }
    if (at >= TMPFS_FIRST_COOKIE) {
        struct tmpfs_entry *entry = tmpfs_directory_at(&dir->directory, at);

        for (; entry != NULL; entry = tmpfs_directory_next(entry)) {
            if (!listing_add(&l, entry->node->ino, entry->node->type, entry->name, entry->length,
                             entry->cookie + 1))
                break;
            at = entry->cookie + 1;
        }
        end = entry == NULL;
    }
    lck_rw_unlock_shared(dir->lock);
    if (!end && l.count == 0)
        error = EINVAL; /* there is an entry, and no room for it */
    if (error == 0 && l.used != 0)
        error = uiomove((const char *)l.buffer, (int)l.used, ap->a_uio);
    if (error == 0) {
        uio_setoffset(ap->a_uio, (off_t)at);
        if (ap->a_eofflag != NULL)
            *ap->a_eofflag = end;
        if (ap->a_numdirent != NULL)
            *ap->a_numdirent = l.count;
    }
    IOFreeData(l.buffer, l.size);
    return error;
}

int tmpfs_vnop_readlink(struct vnop_readlink_args *ap)
{
    const struct tmpfs_node *node = tmpfs_node_of(ap->a_vp);

    if (!vnode_islnk(ap->a_vp))
        return EINVAL;
    /* A link never changes where it leads. */
    return uiomove(node->target, (int)node->size, ap->a_uio);
}
