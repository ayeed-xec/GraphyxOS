/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The names in a directory: finding, making, linking, removing and moving them, and listing.
 *
 * The tree is the truth about names, and core_lock is over it. The VFS has them a second time, in
 * its cache and in the vnodes; both are brought up to date under core_lock too, so that nobody
 * puts a name there that has just gone.
 */

#include <sys/param.h>

#include <sys/dirent.h>
#include <sys/errno.h>
#include <sys/kauth.h>
#include <sys/namei.h>
#include <sys/stat.h>
#include <sys/systm.h>
#include <sys/uio.h>

#include <IOKit/IOLib.h>
#include <libkern/libkern.h>

#include "apfs_vfs.h"

#define DIRECTORY_BUFFER 131072u
/* A position in a directory: "." and "..", and then those of the core. */
#define DIR_DOTDOT 1ull
#define DIR_ENTRIES 2ull
#define NAME_MOVED 1   /* beside the errors of the core: a name leads to another file by now */
#define MAKE_TRIES 16u /* for a file that somebody removes as soon as it is made */

/* ---- Finding ---- */

/* A name that no directory could have, apart from the length, is not UTF-8. */
static int name_errno(int error)
{
    return error == APFS_ERR_INVAL ? EILSEQ : apfs_errno(error);
}

/* A directory without a name takes no new ones, and has none. With core_lock held. */
static bool removed(const struct apfs_node *dir)
{
    return dir->hidden || dir->gone;
}

/* What a name stands for, as the tree has it now. With core_lock held. */
static int name_find(struct apfs_node *dir, const struct componentname *cnp,
                     struct apfs_drec *record, uint8_t *stored)
{
    struct apfs_volume *vol = &dir->mounted->volume;

    if (cnp->cn_namelen > (int)APFS_NAME_BYTES)
        return APFS_ERR_NAMETOOLONG;
    if (removed(dir))
        return APFS_ERR_NOTFOUND;
    if (stored == NULL)
        return apfs_volume_lookup(vol, dir->ino, (const uint8_t *)cnp->cn_nameptr,
                                  (size_t)cnp->cn_namelen, record);
    return apfs_volume_lookup_name(vol, dir->ino, (const uint8_t *)cnp->cn_nameptr,
                                   (size_t)cnp->cn_namelen, record, stored, APFS_NAME_BYTES);
}

/* Tells the VFS by which name a vnode was found: the one on disk, whose case or composition may
 * not be the caller's. With core_lock held. */
static void name_publish(vnode_t dvp, vnode_t vp, const struct componentname *cnp, char *name,
                         uint32_t length)
{
    struct componentname as_stored = *cnp;

    as_stored.cn_pnbuf = name;
    as_stored.cn_pnlen = (int)length + 1;
    as_stored.cn_nameptr = name;
    as_stored.cn_namelen = (int)length;
    as_stored.cn_hash = 0;
    vnode_update_identity(vp, dvp, name, (int)length, 0, VNODE_UPDATE_PARENT | VNODE_UPDATE_NAME);
    if ((cnp->cn_flags & MAKEENTRY) && !apfs_node_of(vp)->linked)
        cache_enter(dvp, vp, &as_stored);
}

static int lookup_name(vnode_t dvp, struct componentname *cnp, vnode_t *vpp)
{
    struct apfs_node *dir = apfs_node_of(dvp);
    struct apfs_mounted *m = dir->mounted;
    struct apfs_drec record;
    uint64_t version = 0;
    uint64_t ino = 0;
    vnode_t vp = NULLVP;
    uint8_t *stored;
    int error;

    stored = IOMallocZeroData(APFS_NAME_BYTES + 1);
    if (stored == NULL)
        return ENOMEM;
    for (;;) {
        lck_mtx_lock(m->core_lock);
        if (vp == NULLVP || version != dir->version) {
            error = name_find(dir, cnp, &record, stored);
            if (error == APFS_ERR_NOTFOUND && !removed(dir) && (cnp->cn_flags & MAKEENTRY) &&
                cnp->cn_nameiop != CREATE && cnp->cn_nameiop != RENAME) {
                /* Whoever makes the name forgets this. */
                dir->negatives = true;
                cache_enter(dvp, NULLVP, cnp);
            }
            if (error != APFS_ERR_OK) {
                error = name_errno(error);
                break;
            }
            stored[record.name_len] = 0;
        }
        else {
            error = 0;
        }
        if (vp != NULLVP && record.file_id == ino) {
            name_publish(dvp, vp, cnp, (char *)stored, record.name_len);
            break;
        }
        /* Making a vnode may take another file's away, and write what that has: not under a lock.
         * Until then the name may be another file's. */
        version = dir->version;
        ino = record.file_id;
        lck_mtx_unlock(m->core_lock);
        if (vp != NULLVP)
            vnode_put(vp);
        vp = NULLVP;
        error = apfs_node_get(m, ino, &vp);
        if (error == ENOENT) {
            lck_mtx_lock(m->core_lock);
            if (version == dir->version) {
                error = EIO; /* a name without an inode */
                break;
            }
            lck_mtx_unlock(m->core_lock);
            vp = NULLVP;
            continue;
        }
        if (error != 0) {
            IOFreeData(stored, APFS_NAME_BYTES + 1);
            return error;
        }
    }
    lck_mtx_unlock(m->core_lock);
    IOFreeData(stored, APFS_NAME_BYTES + 1);
    if (error != 0 && vp != NULLVP)
        vnode_put(vp);
    else if (error == 0) {
        if (record.link != 0)
            apfs_node_reached(apfs_node_of(vp), record.link);
        *vpp = vp;
    }
    return error;
}

static uint64_t parent_of(struct apfs_node *dir)
{
    struct apfs_file_info info;

    if (dir->ino == APFS_ROOT_INODE)
        return APFS_ROOT_INODE;
    apfs_node_info(dir, &info);
    return info.parent_id;
}

int apfs_vnop_lookup(struct vnop_lookup_args *ap)
{
    struct componentname *cnp = ap->a_cnp;
    vnode_t dvp = ap->a_dvp;
    struct apfs_node *dir = apfs_node_of(dvp);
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
        const uint64_t above = parent_of(dir);

        /* What a damaged volume names as the parent is a directory, and another one. */
        if (above == dir->ino && dir->ino != APFS_ROOT_INODE)
            return EIO;
        error = apfs_node_by_number(dir->mounted, above, ap->a_vpp);
        if (error == 0 && !vnode_isdir(*ap->a_vpp)) {
            vnode_put(*ap->a_vpp);
            *ap->a_vpp = NULLVP;
            error = EIO;
        }
        return error;
    }
    error = cache_lookup(dvp, ap->a_vpp, cnp);
    if (error == -1) {
        if (!apfs_node_of(*ap->a_vpp)->linked)
            return 0;
        /* By which of its names it is reached, only the directory says. */
        vnode_put(*ap->a_vpp);
        *ap->a_vpp = NULLVP;
        error = 0;
    }
    if (error == 0)
        error = lookup_name(dvp, cnp, ap->a_vpp);
    /* The caller goes on to create it. */
    if (error == ENOENT && (cnp->cn_flags & ISLASTCN) &&
        (cnp->cn_nameiop == CREATE || cnp->cn_nameiop == RENAME))
        return EJUSTRETURN;
    return error;
}

/* ---- Making ---- */

/* The names of a directory have changed. With core_lock held. */
static void directory_changed(vnode_t dvp, bool added)
{
    struct apfs_node *dir = apfs_node_of(dvp);

    dir->version++;
    apfs_node_stale(dir);
    if (added && dir->negatives) {
        dir->negatives = false;
        cache_purge_negatives(dvp);
    }
}

static int make(vnode_t dvp, struct componentname *cnp, struct vnode_attr *vap, enum vtype type,
                const char *target, vfs_context_t context, vnode_t *vpp)
{
    struct apfs_node *dir = apfs_node_of(dvp);
    struct apfs_mounted *m = dir->mounted;
    struct apfs_new_file file;
    struct apfs_drec record;
    uint64_t version;
    uint64_t ino = 0;
    unsigned tries = 0;
    int error;
    int rc;

    *vpp = NULLVP;
    if (cnp->cn_namelen > (int)APFS_NAME_BYTES)
        return ENAMETOOLONG;
    memset(&file, 0, sizeof(file));
    /* The VFS fills these in for all but itself. */
    file.owner = kauth_cred_getuid(vfs_context_ucred(context));
    file.group = kauth_cred_getgid(vfs_context_ucred(context));
    file.mode = (uint16_t)(type == VDIR ? 0777 : 0666);
    if (VATTR_IS_ACTIVE(vap, va_uid)) {
        file.owner = vap->va_uid;
        VATTR_SET_SUPPORTED(vap, va_uid);
    }
    if (VATTR_IS_ACTIVE(vap, va_gid)) {
        file.group = vap->va_gid;
        VATTR_SET_SUPPORTED(vap, va_gid);
    }
    if (VATTR_IS_ACTIVE(vap, va_mode)) {
        file.mode = vap->va_mode & ALLPERMS;
        VATTR_SET_SUPPORTED(vap, va_mode);
    }
    /* A file cannot be compressed before it has something: that flag comes on its own. */
    if (VATTR_IS_ACTIVE(vap, va_flags) && (vap->va_flags & UF_COMPRESSED) == 0) {
        file.bsd_flags = vap->va_flags;
        VATTR_SET_SUPPORTED(vap, va_flags);
    }
    file.mode |= (uint16_t)VTTOIF(type);
    file.time = apfs_now();
    if (target != NULL) {
        file.target = target;
        file.target_len = strlen(target);
    }

again:
    error = apfs_change_begin(m);
    if (error != 0)
        return error;
    do {
        rc = removed(dir) ? APFS_ERR_NOTFOUND
                          : apfs_volume_make(&m->volume, dir->ino, cnp->cn_nameptr,
                                             (size_t)cnp->cn_namelen, &file, &ino);
    } while (apfs_change_again(m, &rc));
    if (rc == APFS_ERR_OK)
        directory_changed(dvp, true);
    version = dir->version;
    error = apfs_change_end(m, rc);
    if (rc == APFS_ERR_INVAL)
        error = EILSEQ;
    if (error == 0) {
        error = apfs_node_get(m, ino, vpp);
        /* Somebody has removed it already. The caller wants one, and the name is free again. Who
         * loses that race time after time is told what he would see if he looked. */
        if (error == ENOENT && ++tries < MAKE_TRIES)
            goto again;
    }
    if (error == 0) {
        lck_mtx_lock(m->core_lock);
        if (version == dir->version ||
            (name_find(dir, cnp, &record, NULL) == APFS_ERR_OK && record.file_id == ino))
            name_publish(dvp, *vpp, cnp, cnp->cn_nameptr, (uint32_t)cnp->cn_namelen);
        lck_mtx_unlock(m->core_lock);
    }
    return error;
}

int apfs_vnop_create(struct vnop_create_args *ap)
{
    const enum vtype type = ap->a_vap->va_type;

    if (type != VREG && type != VSOCK && type != VFIFO)
        return EINVAL;
    return make(ap->a_dvp, ap->a_cnp, ap->a_vap, type, NULL, ap->a_context, ap->a_vpp);
}

int apfs_vnop_mknod(struct vnop_mknod_args *ap)
{
    const enum vtype type = ap->a_vap->va_type;

    if (type == VBLK || type == VCHR)
        return EPERM; /* as on macOS, where devices are in devfs alone */
    if (type != VREG && type != VSOCK && type != VFIFO)
        return EINVAL;
    return make(ap->a_dvp, ap->a_cnp, ap->a_vap, type, NULL, ap->a_context, ap->a_vpp);
}

int apfs_vnop_mkdir(struct vnop_mkdir_args *ap)
{
    return make(ap->a_dvp, ap->a_cnp, ap->a_vap, VDIR, NULL, ap->a_context, ap->a_vpp);
}

int apfs_vnop_symlink(struct vnop_symlink_args *ap)
{
    return make(ap->a_dvp, ap->a_cnp, ap->a_vap, VLNK, ap->a_target, ap->a_context, ap->a_vpp);
}

int apfs_vnop_link(struct vnop_link_args *ap)
{
    struct apfs_node *dir = apfs_node_of(ap->a_tdvp);
    struct apfs_node *node = apfs_node_of(ap->a_vp);
    struct componentname *cnp = ap->a_cnp;
    struct apfs_mounted *m = dir->mounted;
    int error;
    int rc;

    if (vnode_mount(ap->a_vp) != vnode_mount(ap->a_tdvp))
        return EXDEV;
    if (vnode_isdir(ap->a_vp))
        return EPERM;
    if (cnp->cn_namelen > (int)APFS_NAME_BYTES)
        return ENAMETOOLONG;
    error = apfs_change_begin(m);
    if (error != 0)
        return error;
    do {
        /* A file whose last name is gone gets no other. */
        rc = removed(dir) || node->hidden || node->gone
                 ? APFS_ERR_NOTFOUND
                 : apfs_volume_link(&m->volume, node->ino, dir->ino, cnp->cn_nameptr,
                                    (size_t)cnp->cn_namelen, apfs_now());
    } while (apfs_change_again(m, &rc));
    if (rc == APFS_ERR_OK) {
        directory_changed(ap->a_tdvp, true);
        apfs_node_stale(node);
        apfs_node_linked(node);
    }
    error = apfs_change_end(m, rc);
    return rc == APFS_ERR_INVAL ? EILSEQ : error;
}

/* ---- Removing ---- */

/*
 * A file or directory that is about to lose a name, perhaps its last. An inode that somebody still
 * uses is kept, hidden, until that ends. So is one with pages that are not written yet: its blocks
 * must not be given to another file before the pages are gone.
 */
struct victim {
    vnode_t vp;
    struct apfs_node *node;
    bool in_use;
    bool keep;
    bool last; /* it was the last name */
};

static void victim_begin(struct victim *v, vnode_t vp)
{
    struct apfs_node *node = apfs_node_of(vp);

    v->vp = vp;
    v->node = node;
    v->last = false;
    if (node->data != NULL)
        lck_rw_lock_exclusive(node->data); /* nobody opens it meanwhile */
    v->in_use = node->opened || vnode_isinuse(vp, 0);
    v->keep = v->in_use;
    if (node->data != NULL && !v->keep) {
        lck_mtx_lock(node->leaf);
        v->keep = node->dirty.count != 0 || node->reserved.count != 0 ||
                  atomic_load(&node->all_dirty) || ubc_is_mapped(vp, NULL);
        lck_mtx_unlock(node->leaf);
        if (!v->keep)
            apfs_write_wait(node);
    }
}

/* Whether the name that is about to go is its last. With core_lock held. */
static int victim_look(struct victim *v)
{
    const int rc = apfs_node_refresh(v->node);

    v->last = vnode_isdir(v->vp) || v->node->info.links <= 1;
    return rc;
}

/* The name is gone. With core_lock still held. */
static void victim_unnamed(struct victim *v, uint64_t left)
{
    struct apfs_node *node = v->node;

    lck_mtx_lock(node->leaf);
    node->stale = true;
    if (v->last) {
        node->info.links = 0;
        node->hidden = true;
        node->gone = !v->keep && left == 0;
    }
    lck_mtx_unlock(node->leaf);
    cache_purge(v->vp);
}

static void victim_end(struct victim *v)
{
    struct apfs_node *node = v->node;
    const bool last = v->last && node->hidden;

    if (last && !v->in_use) {
        if (node->data != NULL) {
            apfs_file_discard(node);
        }
        else if (!node->gone) {
            node->gone = true;
            apfs_removed_add(node->mounted, node->ino);
        }
    }
    if (node->data != NULL)
        lck_rw_unlock_exclusive(node->data);
    if (last)
        vnode_recycle(v->vp);
}

/* Whether the name still is the vnode's that the VFS found by it. With core_lock held. It does not
 * exist any more, or it is another file's by now: only the VFS can say whether the caller may do to
 * that one what it wanted. */
static int name_check(vnode_t dvp, const struct componentname *cnp, vnode_t vp)
{
    struct apfs_drec record;
    int rc = name_find(apfs_node_of(dvp), cnp, &record, NULL);

    if (rc == APFS_ERR_NOTFOUND || (rc == APFS_ERR_OK && record.file_id != apfs_node_of(vp)->ino)) {
        cache_purge(vp);
        return rc == APFS_ERR_OK ? NAME_MOVED : APFS_ERR_NOTFOUND;
    }
    return rc;
}

static int name_remove(vnode_t dvp, struct componentname *cnp, vnode_t vp)
{
    struct apfs_node *dir = apfs_node_of(dvp);
    struct apfs_mounted *m = dir->mounted;
    struct victim v;
    uint64_t left = 0;
    int error;
    int rc;

    victim_begin(&v, vp);
    error = apfs_change_begin(m);
    if (error == 0) {
        do {
            rc = name_check(dvp, cnp, vp);
            if (rc == APFS_ERR_OK)
                rc = victim_look(&v);
            if (rc == APFS_ERR_OK && vnode_isdir(vp))
                rc = apfs_volume_rmdir(&m->volume, dir->ino, cnp->cn_nameptr,
                                       (size_t)cnp->cn_namelen, v.keep, apfs_now(), &left);
            else if (rc == APFS_ERR_OK)
                rc = apfs_volume_unlink(&m->volume, dir->ino, cnp->cn_nameptr,
                                        (size_t)cnp->cn_namelen, v.keep, apfs_now(), &left);
        } while (apfs_change_again(m, &rc));
        if (rc == APFS_ERR_OK) {
            victim_unnamed(&v, left);
            directory_changed(dvp, false);
        }
        if (rc == NAME_MOVED)
            rc = APFS_ERR_NOTFOUND; /* what the caller meant is gone */
        error = apfs_change_end(m, rc);
    }
    victim_end(&v);
    return error;
}

int apfs_vnop_remove(struct vnop_remove_args *ap)
{
    if (vnode_isdir(ap->a_vp))
        return EPERM;
    if ((ap->a_flags & VNODE_REMOVE_NODELETEBUSY) && vnode_isinuse(ap->a_vp, 0))
        return EBUSY;
    return name_remove(ap->a_dvp, ap->a_cnp, ap->a_vp);
}

int apfs_vnop_rmdir(struct vnop_rmdir_args *ap)
{
    if (!vnode_isdir(ap->a_vp))
        return ENOTDIR;
    if (ap->a_vp == ap->a_dvp)
        return EINVAL;
    return name_remove(ap->a_dvp, ap->a_cnp, ap->a_vp);
}

/* ---- Moving ---- */

struct move {
    vnode_t from_dvp;
    vnode_t from_vp;
    struct componentname *from_cnp;
    vnode_t to_dvp;
    vnode_t to_vp;
    struct componentname *to_cnp;
    uint32_t flags; /* APFS_RENAME_ */
};

/* The new name has what the VFS found there, or nothing if it found nothing. */
static int target_check(const struct move *r)
{
    struct apfs_drec record;
    int rc = name_find(apfs_node_of(r->to_dvp), r->to_cnp, &record, NULL);

    if (rc != APFS_ERR_OK && rc != APFS_ERR_NOTFOUND)
        return rc;
    if (rc == APFS_ERR_NOTFOUND
            ? r->to_vp == NULLVP && !removed(apfs_node_of(r->to_dvp))
            : r->to_vp != NULLVP && record.file_id == apfs_node_of(r->to_vp)->ino)
        return APFS_ERR_OK;
    if (r->to_vp != NULLVP)
        cache_purge(r->to_vp);
    if (rc == APFS_ERR_OK && (r->flags & APFS_RENAME_EXCL))
        return APFS_ERR_EXIST;
    /* It has another file, or none, since the caller's rights to it were checked. */
    return removed(apfs_node_of(r->to_dvp)) ? APFS_ERR_NOTFOUND : NAME_MOVED;
}

static int move(const struct move *r)
{
    struct apfs_node *from_dir = apfs_node_of(r->from_dvp);
    struct apfs_node *to_dir = apfs_node_of(r->to_dvp);
    struct apfs_mounted *m = from_dir->mounted;
    /* One that is moved onto another name of itself loses none. */
    const bool replaces = r->to_vp != NULLVP && r->to_vp != r->from_vp && r->flags == 0;
    bool misnamed = false;
    uint64_t left = 0;
    struct victim v;
    int error;
    int rc;

    if (r->flags == (APFS_RENAME_SWAP | APFS_RENAME_EXCL))
        return EINVAL;
    if (apfs_node_of(r->from_vp)->ino == APFS_ROOT_INODE ||
        (r->to_vp != NULLVP && apfs_node_of(r->to_vp)->ino == APFS_ROOT_INODE))
        return EINVAL;
    if (replaces)
        victim_begin(&v, r->to_vp);
    error = apfs_change_begin(m);
    if (error == 0) {
        do {
            rc = name_check(r->from_dvp, r->from_cnp, r->from_vp);
            if (rc == APFS_ERR_OK)
                rc = target_check(r);
            misnamed = rc == APFS_ERR_INVAL;
            if (rc == APFS_ERR_OK && replaces)
                rc = victim_look(&v);
            if (rc == APFS_ERR_OK)
                rc = apfs_volume_rename(&m->volume, from_dir->ino, r->from_cnp->cn_nameptr,
                                        (size_t)r->from_cnp->cn_namelen, to_dir->ino,
                                        r->to_cnp->cn_nameptr, (size_t)r->to_cnp->cn_namelen,
                                        r->flags, replaces && v.keep, apfs_now(), &left);
        } while (apfs_change_again(m, &rc));
        if (rc == APFS_ERR_OK) {
            if (replaces)
                victim_unnamed(&v, left);
            else if (r->to_vp != NULLVP)
                cache_purge(r->to_vp);
            cache_purge(r->from_vp);
            apfs_node_stale(apfs_node_of(r->from_vp));
            if (r->to_vp != NULLVP)
                apfs_node_stale(apfs_node_of(r->to_vp));
            directory_changed(r->from_dvp, true);
            directory_changed(r->to_dvp, true);
        }
        error = apfs_change_end(m, rc == NAME_MOVED ? APFS_ERR_OK : rc);
        if (rc == NAME_MOVED)
            error = ERECYCLE; /* the VFS looks both names up again */
        if (misnamed)
            error = EILSEQ;
    }
    if (replaces)
        victim_end(&v);
    return error;
}

int apfs_vnop_rename(struct vnop_rename_args *ap)
{
    const struct move r = {
        ap->a_fdvp, ap->a_fvp, ap->a_fcnp, ap->a_tdvp, ap->a_tvp, ap->a_tcnp, 0,
    };

    return move(&r);
}

int apfs_vnop_renamex(struct vnop_renamex_args *ap)
{
    struct move r = {
        ap->a_fdvp, ap->a_fvp, ap->a_fcnp, ap->a_tdvp, ap->a_tvp, ap->a_tcnp, 0,
    };

    if (ap->a_flags & ~(vfs_rename_flags_t)(VFS_RENAME_SWAP | VFS_RENAME_EXCL))
        return ENOTSUP;
    if (ap->a_flags & VFS_RENAME_SWAP)
        r.flags |= APFS_RENAME_SWAP;
    if (ap->a_flags & VFS_RENAME_EXCL)
        r.flags |= APFS_RENAME_EXCL;
    return move(&r);
}

/* ---- Listing ---- */

struct listing {
    uint8_t *buffer;
    size_t size;
    size_t used;
    int count;
    int flags;
    int full;
};

static uint64_t position_out(uint64_t core)
{
    return core >= (uint64_t)INT64_MAX - DIR_ENTRIES ? (uint64_t)INT64_MAX : core + DIR_ENTRIES;
}

/* Adds an entry in the form that was asked for. */
static int listing_add(struct listing *l, uint64_t ino, uint8_t type, const uint8_t *name,
                       uint32_t length, uint64_t next)
{
    uint8_t *at = l->buffer + l->used;
    size_t size;

    if (l->flags & VNODE_READDIR_EXTENDED) {
        struct direntry *e = (struct direntry *)(void *)at;

        if (l->flags & VNODE_READDIR_NAMEMAX)
            length = MIN(length, (uint32_t)NAME_MAX);
        size = roundup(offsetof(struct direntry, d_name) + length + 1, 8);
        if (length >= sizeof(e->d_name))
            return APFS_ERR_CORRUPT;
        if (size > l->size - l->used) {
            l->full = 1;
            return 1;
        }
        e->d_ino = ino;
        e->d_seekoff = next;
        e->d_reclen = (uint16_t)size;
        e->d_namlen = (uint16_t)length;
        e->d_type = type;
        memcpy(e->d_name, name, length);
    }
    else {
        struct dirent *e = (struct dirent *)(void *)at;

        /* This form has no room for a longer name. */
        length = MIN(length, (uint32_t)NAME_MAX);
        size = roundup(offsetof(struct dirent, d_name) + length + 1, 4);
        if (size > l->size - l->used) {
            l->full = 1;
            return 1;
        }
        e->d_ino = (__typeof__(e->d_ino))ino;
        e->d_reclen = (uint16_t)size;
        e->d_type = type;
        e->d_namlen = (uint8_t)length;
        memcpy(e->d_name, name, length);
    }
    l->used += size;
    l->count++;
    return 0;
}

static int listing_entry(const uint8_t *name, uint32_t length, const struct apfs_drec *record,
                         void *arg)
{
    /* The record's type is that of dirent(5). */
    return listing_add(arg, record->file_id, (uint8_t)(record->flags & 0xf), name, length,
                       position_out(record->next));
}

int apfs_vnop_readdir(struct vnop_readdir_args *ap)
{
    struct apfs_node *dir = apfs_node_of(ap->a_vp);
    struct apfs_mounted *m = dir->mounted;
    const off_t start = uio_offset(ap->a_uio);
    const user_ssize_t space = uio_resid(ap->a_uio);
    struct listing l;
    uint64_t at;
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
    l.size = (size_t)MIN(space, (user_ssize_t)DIRECTORY_BUFFER);
    l.flags = ap->a_flags;
    l.buffer = IOMallocZeroData(l.size);
    if (l.buffer == NULL)
        return ENOMEM;

    at = (uint64_t)start;
    if (at == 0 && listing_add(&l, dir->ino, DT_DIR, (const uint8_t *)".", 1, DIR_DOTDOT) == 0)
        at = DIR_DOTDOT;
    if (at == DIR_DOTDOT && !l.full &&
        listing_add(&l, parent_of(dir), DT_DIR, (const uint8_t *)"..", 2, DIR_ENTRIES) == 0)
        at = DIR_ENTRIES;
    if (at >= DIR_ENTRIES && !l.full) {
        uint64_t core = at == (uint64_t)INT64_MAX ? APFS_READDIR_END : at - DIR_ENTRIES;

        lck_mtx_lock(m->core_lock);
        error = apfs_volume_readdir(&m->volume, dir->ino, &core, listing_entry, &l);
        lck_mtx_unlock(m->core_lock);
        /* A full buffer ends the walk with a number that is no error. */
        error = error < 0 ? apfs_errno(error) : 0;
        at = position_out(core);
    }
    if (error == 0 && l.full && l.count == 0)
        error = EINVAL;
    if (error == 0 && l.used != 0)
        error = uiomove((const char *)l.buffer, (int)l.used, ap->a_uio);
    if (error == 0) {
        uio_setoffset(ap->a_uio, (off_t)at);
        if (ap->a_eofflag != NULL)
            *ap->a_eofflag = at == (uint64_t)INT64_MAX;
        if (ap->a_numdirent != NULL)
            *ap->a_numdirent = l.count;
    }
    IOFreeData(l.buffer, l.size);
    if (error == 0 && !vfs_ctx_skipatime(ap->a_context))
        apfs_node_accessed(dir);
    return error;
}

int apfs_vnop_readlink(struct vnop_readlink_args *ap)
{
    struct apfs_node *node = apfs_node_of(ap->a_vp);
    struct apfs_mounted *m = node->mounted;
    const size_t size = (size_t)node->size; /* a link never changes where it leads */
    uint64_t whole;
    size_t got = 0;
    char *target;
    int error;

    if (!vnode_islnk(ap->a_vp))
        return EINVAL;
    target = IOMallocZeroData(size);
    if (target == NULL)
        return ENOMEM;
    lck_mtx_lock(m->core_lock);
    error = apfs_volume_readxattr(&m->volume, node->ino, APFS_SYMLINK_XATTR,
                                  strlen(APFS_SYMLINK_XATTR), 0, target, size, &got, &whole);
    lck_mtx_unlock(m->core_lock);
    error = apfs_errno(error);
    if (error == 0 && got != size)
        error = EIO;
    if (error == 0)
        error = uiomove(target, (int)size, ap->a_uio);
    IOFreeData(target, size);
    return error;
}
