/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* What stat(2) and its relatives show and change, and extended attributes. */

#include <sys/param.h>

#include <sys/errno.h>
#include <sys/stat.h>
#include <sys/systm.h>
#include <sys/uio.h>
#include <sys/xattr.h>

#include <IOKit/IOLib.h>
#include <libkern/libkern.h>

#include "apfs_vfs.h"

#define ATTRIBUTE_BUFFER 262144u

/* ---- Showing ---- */

/* When the file came into its directory, which only the directory's entry tells. */
static int time_added(struct apfs_node *node, uint64_t parent, struct timespec *added)
{
    struct apfs_mounted *m = node->mounted;
    struct apfs_drec record;
    size_t length = 0;
    uint8_t *name;
    int error;

    if (node->ino == APFS_ROOT_INODE)
        return ENOENT;
    name = IOMallocZeroData(APFS_NAME_BYTES);
    if (name == NULL)
        return ENOMEM;
    lck_mtx_lock(m->core_lock);
    error = apfs_volume_name(&m->volume, node->ino, name, APFS_NAME_BYTES, &length);
    if (error == APFS_ERR_OK)
        error = apfs_volume_lookup(&m->volume, parent, name, length, &record);
    lck_mtx_unlock(m->core_lock);
    IOFreeData(name, APFS_NAME_BYTES);
    if (error == APFS_ERR_OK)
        *added = apfs_time(record.date_added);
    return apfs_errno(error);
}

static int attribute_size(struct apfs_node *node, const char *name, uint64_t *size)
{
    struct apfs_mounted *m = node->mounted;
    size_t none;
    int error;

    lck_mtx_lock(m->core_lock);
    error =
        apfs_volume_readxattr(&m->volume, node->ino, name, strlen(name), 0, NULL, 0, &none, size);
    lck_mtx_unlock(m->core_lock);
    return error == APFS_ERR_NOTFOUND ? ENOATTR : apfs_errno(error);
}

static int own_name(struct apfs_node *node, struct vnode_attr *vap)
{
    struct apfs_mounted *m = node->mounted;
    size_t length = 0;
    int error;

    if (node->ino == APFS_ROOT_INODE) {
        lck_mtx_lock(m->core_lock);
        strlcpy(vap->va_name, m->volume.info.name, MAXPATHLEN);
        lck_mtx_unlock(m->core_lock);
        VATTR_SET_SUPPORTED(vap, va_name);
        return 0;
    }
    lck_mtx_lock(m->core_lock);
    error =
        apfs_volume_name(&m->volume, node->ino, (uint8_t *)vap->va_name, MAXPATHLEN - 1, &length);
    lck_mtx_unlock(m->core_lock);
    if (error != APFS_ERR_OK)
        return apfs_errno(error);
    vap->va_name[length] = 0;
    VATTR_SET_SUPPORTED(vap, va_name);
    return 0;
}

/* Of a file with several names: the one it was reached by, where that is, and its number. */
static int link_attributes(struct apfs_node *node, struct vnode_attr *vap)
{
    const size_t size = MAXPATHLEN;
    struct apfs_link link;
    uint8_t *name = IOMallocZeroData(size);
    int rc;

    if (name == NULL)
        return ENOMEM;
    lck_mtx_lock(node->mounted->core_lock);
    rc = apfs_node_link(node, &link, name, size - 1);
    lck_mtx_unlock(node->mounted->core_lock);
    if (rc == APFS_ERR_OK) {
        VATTR_RETURN(vap, va_linkid, link.id);
        VATTR_RETURN(vap, va_parentid, link.parent_id);
        if (VATTR_IS_ACTIVE(vap, va_name) && vap->va_name != NULL) {
            memcpy(vap->va_name, name, link.name_len);
            vap->va_name[link.name_len] = 0;
            VATTR_SET_SUPPORTED(vap, va_name);
        }
    }
    IOFreeData(name, size);
    /* Only damage leaves it without the record of a link: then the inode has to do. */
    if (rc == APFS_ERR_NOTFOUND)
        return VATTR_IS_ACTIVE(vap, va_name) && vap->va_name != NULL ? own_name(node, vap) : 0;
    return apfs_errno(rc);
}

int apfs_vnop_getattr(struct vnop_getattr_args *ap)
{
    struct vnode_attr *vap = ap->a_vap;
    struct apfs_node *node = apfs_node_of(ap->a_vp);
    struct apfs_file_info own;
    const struct apfs_file_info *info = &own;
    uint64_t fork = 0;
    int error = 0;
    int dir;

    apfs_node_info(node, &own);
    dir = S_ISDIR(info->mode);
    VATTR_RETURN(vap, va_type, vnode_vtype(ap->a_vp));
    VATTR_RETURN(vap, va_mode, info->mode & ALLPERMS);
    VATTR_RETURN(vap, va_nlink, dir ? (uint64_t)info->links + 2 : info->links);
    VATTR_RETURN(vap, va_uid, info->owner);
    VATTR_RETURN(vap, va_gid, info->group);
    VATTR_RETURN(vap, va_flags, info->bsd_flags);
    VATTR_RETURN(vap, va_fsid, node->mounted->dev);
    VATTR_RETURN(vap, va_fileid, node->ino);
    VATTR_RETURN(vap, va_linkid, node->ino);
    VATTR_RETURN(vap, va_parentid, info->parent_id);
    VATTR_RETURN(vap, va_gen, info->generation);
    VATTR_RETURN(vap, va_filerev, info->generation);
    VATTR_RETURN(vap, va_write_gencount, info->generation);
    VATTR_RETURN(vap, va_encoding, 0x7e); /* UTF-8 */
    VATTR_RETURN(vap, va_rdev, S_ISBLK(info->mode) || S_ISCHR(info->mode) ? (dev_t)info->rdev : 0);
    VATTR_RETURN(vap, va_iosize, (uint32_t)vfs_statfs(node->mounted->mp)->f_iosize);
    VATTR_RETURN(vap, va_create_time, apfs_time(info->create_time));
    VATTR_RETURN(vap, va_modify_time, apfs_time(info->mod_time));
    VATTR_RETURN(vap, va_change_time, apfs_time(info->change_time));
    VATTR_RETURN(vap, va_access_time, apfs_time(info->access_time));
    VATTR_RETURN(vap, va_data_size, info->size);
    VATTR_RETURN(vap, va_data_alloc, info->allocated);
    if (dir) {
        VATTR_RETURN(vap, va_nchildren, info->links);
        VATTR_RETURN(vap, va_dirlinkcount, 1);
    }
    if (VATTR_IS_ACTIVE(vap, va_rsrc_length) || VATTR_IS_ACTIVE(vap, va_rsrc_alloc) ||
        VATTR_IS_ACTIVE(vap, va_total_size) || VATTR_IS_ACTIVE(vap, va_total_alloc)) {
        /* The fork of a compressed file is its data. */
        if (S_ISREG(info->mode) && !(info->bsd_flags & UF_COMPRESSED)) {
            error = attribute_size(node, XATTR_RESOURCEFORK_NAME, &fork);
            if (error != 0 && error != ENOATTR)
                return error;
        }
        VATTR_RETURN(vap, va_rsrc_length, fork);
        VATTR_RETURN(vap, va_rsrc_alloc, roundup(fork, (uint64_t)node->mounted->block_size));
        VATTR_RETURN(vap, va_total_size, info->size + fork);
        VATTR_RETURN(vap, va_total_alloc, info->allocated + vap->va_rsrc_alloc);
    }
    if (VATTR_IS_ACTIVE(vap, va_addedtime)) {
        struct timespec added;

        if (time_added(node, info->parent_id, &added) == 0)
            VATTR_RETURN(vap, va_addedtime, added);
    }
    if (!dir && info->links > 1 &&
        (VATTR_IS_ACTIVE(vap, va_linkid) || VATTR_IS_ACTIVE(vap, va_parentid) ||
         VATTR_IS_ACTIVE(vap, va_name)))
        return link_attributes(node, vap);
    if (VATTR_IS_ACTIVE(vap, va_name) && vap->va_name != NULL)
        return own_name(node, vap);
    return 0;
}

/* ---- Changing ---- */

static uint64_t time_in(const struct timespec *t)
{
    /* The format counts from 1970, and what is before that is shown as then. */
    if (t->tv_sec < 0)
        return 0;
    return (uint64_t)t->tv_sec * NSEC_PER_SEC + (uint64_t)t->tv_nsec;
}

int apfs_vnop_setattr(struct vnop_setattr_args *ap)
{
    struct apfs_node *node = apfs_node_of(ap->a_vp);
    struct apfs_mounted *m = node->mounted;
    struct vnode_attr *vap = ap->a_vap;
    struct apfs_file_change change;
    struct apfs_file_info info;
    bool recompressed = false;
    int error = 0;
    int rc;

    if (VATTR_IS_ACTIVE(vap, va_data_size)) {
        if (vnode_isdir(ap->a_vp))
            return EISDIR;
        if (vnode_islnk(ap->a_vp))
            return EPERM;
        if (node->data != NULL) {
            lck_rw_lock_exclusive(node->data);
            error = node->gone ? EIO : apfs_file_set_size(node, vap->va_data_size);
            lck_rw_unlock_exclusive(node->data);
        }
        if (error != 0)
            return error;
        VATTR_SET_SUPPORTED(vap, va_data_size);
    }

    apfs_node_info(node, &info);
    memset(&change, 0, sizeof(change));
    if (VATTR_IS_ACTIVE(vap, va_mode)) {
        change.set |= APFS_SET_MODE;
        change.mode = vap->va_mode & ALLPERMS;
        VATTR_SET_SUPPORTED(vap, va_mode);
    }
    if (VATTR_IS_ACTIVE(vap, va_uid)) {
        change.set |= APFS_SET_OWNER;
        change.owner = vap->va_uid;
        VATTR_SET_SUPPORTED(vap, va_uid);
    }
    if (VATTR_IS_ACTIVE(vap, va_gid)) {
        change.set |= APFS_SET_GROUP;
        change.group = vap->va_gid;
        VATTR_SET_SUPPORTED(vap, va_gid);
    }
    if (VATTR_IS_ACTIVE(vap, va_flags)) {
        change.set |= APFS_SET_FLAGS;
        change.bsd_flags = vap->va_flags;
        recompressed = ((vap->va_flags ^ info.bsd_flags) & UF_COMPRESSED) != 0;
        VATTR_SET_SUPPORTED(vap, va_flags);
    }
    if (VATTR_IS_ACTIVE(vap, va_access_time)) {
        change.set |= APFS_SET_ACCESS_TIME;
        change.access_time = time_in(&vap->va_access_time);
        VATTR_SET_SUPPORTED(vap, va_access_time);
    }
    if (VATTR_IS_ACTIVE(vap, va_modify_time)) {
        change.set |= APFS_SET_MOD_TIME;
        change.mod_time = time_in(&vap->va_modify_time);
        VATTR_SET_SUPPORTED(vap, va_modify_time);
        /* A file is not older than what is in it, and utimes(2) is how that is said. */
        if (!VATTR_IS_ACTIVE(vap, va_create_time) && change.mod_time < info.create_time) {
            change.set |= APFS_SET_CREATE_TIME;
            change.create_time = change.mod_time;
        }
    }
    if (VATTR_IS_ACTIVE(vap, va_create_time)) {
        change.set |= APFS_SET_CREATE_TIME;
        change.create_time = time_in(&vap->va_create_time);
        VATTR_SET_SUPPORTED(vap, va_create_time);
    }
    if (change.set == 0 && !VATTR_IS_ACTIVE(vap, va_change_time))
        return 0;
    change.set |= APFS_SET_CHANGE_TIME;
    change.change_time = apfs_now();
    if (VATTR_IS_ACTIVE(vap, va_change_time)) {
        change.change_time = time_in(&vap->va_change_time);
        VATTR_SET_SUPPORTED(vap, va_change_time);
    }

    /* What waits in memory is older than this. */
    error = apfs_node_settle(node);
    if (error != 0)
        return error;
    /* That flag decides where the contents are, so nobody reads them meanwhile. */
    if (recompressed && node->data != NULL) {
        lck_rw_lock_exclusive(node->data);
        error = apfs_node_compressed(node) ? 0 : apfs_file_push(node, true);
        if (error == 0)
            (void)ubc_msync(node->vp, 0, ubc_getsize(node->vp), NULL, UBC_INVALIDATE);
    }
    if (error == 0)
        error = apfs_change_begin(m);
    if (error == 0) {
        do
            rc = node->gone ? APFS_ERR_OK : apfs_volume_setattr(&m->volume, node->ino, &change);
        while (apfs_change_again(m, &rc));
        if (rc == APFS_ERR_OK && !node->gone)
            rc = apfs_node_refresh(node);
        if (rc == APFS_ERR_OK && recompressed && node->data != NULL) {
            lck_mtx_lock(node->leaf);
            node->size = node->info.size;
            node->disk_size = node->info.size;
            node->extent.length = 0;
            lck_mtx_unlock(node->leaf);
        }
        error = apfs_change_end(m, rc);
    }
    if (recompressed && node->data != NULL) {
        if (error == 0)
            ubc_setsize(node->vp, (off_t)node->size);
        lck_rw_unlock_exclusive(node->data);
    }
    return error;
}

/* ---- Extended attributes ---- */

/* The attributes the file system keeps its own state in are not the caller's to see. */
static int attribute_hidden(vnode_t vp, bool compressed, const char *name, int options)
{
    if (strcmp(name, APFS_SYMLINK_XATTR) == 0)
        return vnode_islnk(vp);
    if (compressed && !(options & XATTR_SHOWCOMPRESSION))
        return strcmp(name, APFS_DECMPFS_XATTR) == 0 || strcmp(name, XATTR_RESOURCEFORK_NAME) == 0;
    return 0;
}

int apfs_vnop_getxattr(struct vnop_getxattr_args *ap)
{
    struct apfs_node *node = apfs_node_of(ap->a_vp);
    struct apfs_mounted *m = node->mounted;
    const int fork = strcmp(ap->a_name, XATTR_RESOURCEFORK_NAME) == 0;
    uint64_t size = 0;
    uint64_t offset;
    size_t space;
    uint8_t *buffer;
    int error;

    if (attribute_hidden(ap->a_vp, apfs_node_compressed(node), ap->a_name, ap->a_options))
        return ENOATTR;
    error = attribute_size(node, ap->a_name, &size);
    if (error != 0)
        return error;
    if (ap->a_uio == NULL) {
        *ap->a_size = (size_t)size;
        return 0;
    }
    if (uio_offset(ap->a_uio) < 0 || (!fork && uio_offset(ap->a_uio) != 0))
        return EINVAL;
    if (!fork && size > (uint64_t)uio_resid(ap->a_uio))
        return ERANGE;
    offset = (uint64_t)uio_offset(ap->a_uio);
    if (offset >= size)
        return 0;
    space = (size_t)MIN(size - offset, (uint64_t)ATTRIBUTE_BUFFER);
    buffer = IOMallocZeroData(space);
    if (buffer == NULL)
        return ENOMEM;
    while (error == 0 && offset < size && uio_resid(ap->a_uio) > 0) {
        const size_t want = (size_t)MIN((uint64_t)uio_resid(ap->a_uio), (uint64_t)space);
        size_t got = 0;

        lck_mtx_lock(m->core_lock);
        error = apfs_volume_readxattr(&m->volume, node->ino, ap->a_name, strlen(ap->a_name), offset,
                                      buffer, want, &got, &size);
        lck_mtx_unlock(m->core_lock);
        if (error == APFS_ERR_NOTFOUND || (error == APFS_ERR_OK && got == 0)) {
            /* It was removed, or became shorter, since its size was asked for. */
            error = error == APFS_ERR_OK ? 0 : ENOATTR;
            break;
        }
        error = apfs_errno(error);
        if (error == 0)
            error = uiomove((const char *)buffer, (int)got, ap->a_uio);
        offset += got;
    }
    IOFreeData(buffer, space);
    return error;
}

struct attribute_list {
    vnode_t vp;
    bool compressed;
    int options;
    char *names; /* NULL while the list is measured */
    size_t size;
    size_t used;
    bool more; /* than there was when it was measured */
};

static int attribute_add(const char *name, uint32_t length, void *arg)
{
    struct attribute_list *l = arg;
    char own[XATTR_MAXNAMELEN + 1];

    if (length == 0 || length > XATTR_MAXNAMELEN)
        return 0; /* no call could ask for it */
    memcpy(own, name, length);
    own[length] = 0;
    if (attribute_hidden(l->vp, l->compressed, own, l->options) || xattr_protected(own))
        return 0;
    if (l->names != NULL) {
        if (length + 1 > l->size - l->used) {
            l->more = true;
            return 1;
        }
        memcpy(l->names + l->used, own, length + 1);
    }
    l->used += length + 1;
    return 0;
}

int apfs_vnop_listxattr(struct vnop_listxattr_args *ap)
{
    struct apfs_node *node = apfs_node_of(ap->a_vp);
    struct apfs_mounted *m = node->mounted;
    struct attribute_list l = {
        .vp = ap->a_vp,
        .compressed = apfs_node_compressed(node),
        .options = ap->a_options,
    };
    int error;

    /* The names are measured and then collected, again when there are more by then. */
    do {
        l.names = NULL;
        l.used = 0;
        l.more = false;
        lck_mtx_lock(m->core_lock);
        error = apfs_volume_listxattr(&m->volume, node->ino, attribute_add, &l);
        lck_mtx_unlock(m->core_lock);
        if (error != APFS_ERR_OK)
            return apfs_errno(error);
        if (ap->a_uio == NULL) {
            *ap->a_size = l.used;
            return 0;
        }
        if (l.used == 0)
            return 0;
        if ((user_ssize_t)l.used > uio_resid(ap->a_uio))
            return ERANGE;
        l.size = l.used;
        l.used = 0;
        l.names = IOMallocZeroData(l.size);
        if (l.names == NULL)
            return ENOMEM;
        lck_mtx_lock(m->core_lock);
        error = apfs_volume_listxattr(&m->volume, node->ino, attribute_add, &l);
        lck_mtx_unlock(m->core_lock);
        if (!l.more) {
            error = apfs_errno(error);
            if (error == 0)
                error = uiomove(l.names, (int)l.used, ap->a_uio);
        }
        IOFreeData(l.names, l.size);
    } while (l.more);
    return error;
}

/* The resource fork can be of any size, and it is written in parts, from any position. */
/* One part of the resource fork, in a change of its own. */
static int fork_part(struct apfs_node *node, uint64_t offset, const uint8_t *buffer, size_t part)
{
    struct apfs_mounted *m = node->mounted;
    unsigned round = 0;
    int error;
    int rc;

    do {
        error = apfs_change_begin(m);
        if (error != 0)
            break;
        do
            rc = apfs_volume_write_fork(&m->volume, node->ino, offset, buffer, part, apfs_now());
        while (apfs_change_again(m, &rc));
        apfs_node_stale(node);
        error = apfs_change_end(m, rc);
    } while (apfs_room_make(m, error, &round));
    return error;
}

static int fork_write(struct apfs_node *node, uio_t uio, int options)
{
    uint64_t size = 0;
    uint8_t *buffer;
    int error;

    error = attribute_size(node, XATTR_RESOURCEFORK_NAME, &size);
    if (error == 0 && (options & XATTR_CREATE))
        return EEXIST;
    if (error == ENOATTR && (options & XATTR_REPLACE))
        return ENOATTR;
    if (error != 0 && error != ENOATTR)
        return error;
    if (uio_offset(uio) < 0 || uio_resid(uio) < 0)
        return EINVAL;
    if ((uint64_t)uio_offset(uio) > APFS_XATTR_BYTES_MAX ||
        (uint64_t)uio_resid(uio) > APFS_XATTR_BYTES_MAX - (uint64_t)uio_offset(uio))
        return E2BIG;
    if (uio_resid(uio) == 0)
        return 0;
    buffer = IOMallocZeroData(ATTRIBUTE_BUFFER);
    if (buffer == NULL)
        return ENOMEM;
    /*
     * A fork has no holes. What lies between its end and the first byte is written as zeros, a
     * buffer at a time, so that no change is longer for it than any other and the others get
     * their turn in between.
     */
    for (error = 0; error == 0 && size < (uint64_t)uio_offset(uio);) {
        const size_t part =
            (size_t)MIN((uint64_t)uio_offset(uio) - size, (uint64_t)ATTRIBUTE_BUFFER);

        error = fork_part(node, size, buffer, part);
        size += part;
    }
    while (error == 0 && uio_resid(uio) > 0) {
        const uint64_t offset = (uint64_t)uio_offset(uio);
        const size_t part = (size_t)MIN((uint64_t)uio_resid(uio), (uint64_t)ATTRIBUTE_BUFFER);

        error = uiomove((char *)buffer, (int)part, uio);
        if (error == 0)
            error = fork_part(node, offset, buffer, part);
    }
    IOFreeData(buffer, ATTRIBUTE_BUFFER);
    return error;
}

int apfs_vnop_setxattr(struct vnop_setxattr_args *ap)
{
    struct apfs_node *node = apfs_node_of(ap->a_vp);
    struct apfs_mounted *m = node->mounted;
    uio_t uio = ap->a_uio;
    uint8_t *value = NULL;
    uint32_t flags = 0;
    unsigned round = 0;
    size_t size;
    int error = 0;
    int rc;

    if (uio == NULL)
        return EINVAL;
    /* That one is where a link leads. */
    if (strcmp(ap->a_name, APFS_SYMLINK_XATTR) == 0)
        return EPERM;
    /* What a compressed file is made of makes room for the caller's own, as in Apple's HFS. */
    if (node->data != NULL &&
        attribute_hidden(ap->a_vp, apfs_node_compressed(node), ap->a_name, 0)) {
        do {
            lck_rw_lock_exclusive(node->data);
            error = node->gone ? ENOENT : apfs_file_expand(node);
            lck_rw_unlock_exclusive(node->data);
        } while (apfs_room_make(m, error, &round));
        if (error != 0)
            return error;
        round = 0;
    }
    if (strcmp(ap->a_name, XATTR_RESOURCEFORK_NAME) == 0) {
        if (!vnode_isreg(ap->a_vp))
            return EPERM;
        return fork_write(node, uio, ap->a_options);
    }
    if (uio_offset(uio) != 0 || uio_resid(uio) < 0)
        return EINVAL;
    if (uio_resid(uio) > (user_ssize_t)APFS_XATTR_BYTES_MAX)
        return E2BIG;
    size = (size_t)uio_resid(uio);
    if (size != 0) {
        value = IOMallocZeroData(size);
        if (value == NULL)
            return ENOMEM;
        error = uiomove((char *)value, (int)size, uio);
    }
    if (ap->a_options & XATTR_CREATE)
        flags |= APFS_XATTR_CREATE;
    if (ap->a_options & XATTR_REPLACE)
        flags |= APFS_XATTR_REPLACE;
    while (error == 0) {
        error = apfs_change_begin(m);
        if (error != 0)
            break;
        do
            rc = apfs_volume_setxattr(&m->volume, node->ino, ap->a_name, strlen(ap->a_name), value,
                                      size, flags, apfs_now());
        while (apfs_change_again(m, &rc));
        apfs_node_stale(node);
        error = apfs_change_end(m, rc);
        if (rc == APFS_ERR_NOTFOUND)
            error = ENOATTR;
        if (!apfs_room_make(m, error, &round))
            break;
        error = 0;
    }
    if (value != NULL)
        IOFreeData(value, size);
    return error;
}

int apfs_vnop_removexattr(struct vnop_removexattr_args *ap)
{
    struct apfs_node *node = apfs_node_of(ap->a_vp);
    struct apfs_mounted *m = node->mounted;
    int error;
    int rc;

    if (attribute_hidden(ap->a_vp, apfs_node_compressed(node), ap->a_name, ap->a_options))
        return ENOATTR;
    error = apfs_change_begin(m);
    if (error != 0)
        return error;
    do
        rc = apfs_volume_removexattr(&m->volume, node->ino, ap->a_name, strlen(ap->a_name),
                                     apfs_now());
    while (apfs_change_again(m, &rc));
    apfs_node_stale(node);
    error = apfs_change_end(m, rc);
    return rc == APFS_ERR_NOTFOUND ? ENOATTR : error;
}
