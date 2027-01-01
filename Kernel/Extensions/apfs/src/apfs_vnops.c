/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* The operations of a file, a directory and a symbolic link, and of a device or FIFO on APFS. */

#include <sys/param.h>

#include <sys/dirent.h>
#include <sys/errno.h>
#include <sys/fcntl.h>
#include <sys/fsctl.h>
#include <sys/namei.h>
#include <sys/stat.h>
#include <sys/systm.h>
#include <sys/ubc.h>
#include <sys/uio.h>
#include <sys/unistd.h>
#include <sys/vnode_if.h>
#include <sys/xattr.h>

#include <miscfs/fifofs/fifo.h>
#include <miscfs/specfs/specdev.h>

#include <IOKit/IOLib.h>
#include <libkern/libkern.h>

#include "apfs_vfs.h"

typedef int (*vnop_t)(void *);

#define DIRECTORY_BUFFER 131072u
#define ATTRIBUTE_BUFFER 262144u
/* What a read of a compressed file unpacks at a time: four of the chunks it is stored in. */
#define UNPACK_SIZE 262144
/* A position in a directory: "." and "..", and then those of the core. */
#define DIR_DOTDOT 1ull
#define DIR_ENTRIES 2ull

/* ---- Names and attributes ---- */

static int lookup_name(vnode_t dvp, struct componentname *cnp, vnode_t *vpp)
{
    struct apfs_node *dir = apfs_node_of(dvp);
    struct apfs_mounted *m = dir->mounted;
    struct componentname as_stored;
    struct apfs_drec record;
    uint8_t *stored;
    int error;

    if (cnp->cn_namelen > (int)APFS_NAME_BYTES)
        return ENAMETOOLONG;
    stored = IOMallocZeroData(APFS_NAME_BYTES + 1);
    if (stored == NULL)
        return ENOMEM;
    lck_mtx_lock(m->core_lock);
    error = apfs_volume_lookup_name(&m->volume, dir->ino, (const uint8_t *)cnp->cn_nameptr,
                                    (size_t)cnp->cn_namelen, &record, stored, APFS_NAME_BYTES);
    lck_mtx_unlock(m->core_lock);
    if (error == APFS_ERR_OK) {
        /* The vnode takes the name on disk, whose case or composition may not be the caller's. */
        if (record.name_len != (uint32_t)cnp->cn_namelen ||
            memcmp(stored, cnp->cn_nameptr, record.name_len) != 0) {
            as_stored = *cnp;
            as_stored.cn_pnbuf = (char *)stored;
            as_stored.cn_pnlen = APFS_NAME_BYTES + 1;
            as_stored.cn_nameptr = (char *)stored;
            as_stored.cn_namelen = (int)record.name_len;
            as_stored.cn_hash = 0;
            cnp = &as_stored;
        }
        error = apfs_node_get(m, record.file_id, dvp, cnp, vpp);
    }
    else {
        error = error == APFS_ERR_INVAL ? EILSEQ : apfs_errno(error);
    }
    IOFreeData(stored, APFS_NAME_BYTES + 1);
    return error;
}

static int apfs_vnop_lookup(struct vnop_lookup_args *ap)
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
    if (cnp->cn_flags & ISDOTDOT)
        return apfs_node_by_number(
            dir->mounted, dir->ino == APFS_ROOT_INODE ? APFS_ROOT_INODE : dir->info.parent_id,
            ap->a_vpp);
    error = cache_lookup(dvp, ap->a_vpp, cnp);
    if (error == -1)
        return 0;
    if (error == 0) {
        error = lookup_name(dvp, cnp, ap->a_vpp);
        if (error == ENOENT && (cnp->cn_flags & MAKEENTRY) && cnp->cn_nameiop != CREATE)
            cache_enter(dvp, NULLVP, cnp);
    }
    /* The caller goes on to create it, and learns there that the volume is read-only. */
    if (error == ENOENT && (cnp->cn_flags & ISLASTCN) &&
        (cnp->cn_nameiop == CREATE || cnp->cn_nameiop == RENAME))
        return EJUSTRETURN;
    return error;
}

/* When the file came into its directory, which only the directory's entry tells. */
static int time_added(struct apfs_node *node, struct timespec *added)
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
        error = apfs_volume_lookup(&m->volume, node->info.parent_id, name, length, &record);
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
        strlcpy(vap->va_name, m->volume.info.name, MAXPATHLEN);
        VATTR_SET_SUPPORTED(vap, va_name);
        return 0;
    }
    /* Which of its names a file with several was reached by is for the VFS to say. */
    if (!vnode_isdir(node->vp) && node->info.links > 1)
        return 0;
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

static int apfs_vnop_getattr(struct vnop_getattr_args *ap)
{
    struct vnode_attr *vap = ap->a_vap;
    struct apfs_node *node = apfs_node_of(ap->a_vp);
    const struct apfs_file_info *info = &node->info;
    const int dir = S_ISDIR(info->mode);
    uint64_t fork = 0;
    int error = 0;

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
        VATTR_RETURN(vap, va_rsrc_alloc, roundup(fork, (uint64_t)node->mounted->volume.block_size));
        VATTR_RETURN(vap, va_total_size, info->size + fork);
        VATTR_RETURN(vap, va_total_alloc, info->allocated + vap->va_rsrc_alloc);
    }
    if (VATTR_IS_ACTIVE(vap, va_addedtime)) {
        struct timespec added;

        if (time_added(node, &added) == 0)
            VATTR_RETURN(vap, va_addedtime, added);
    }
    if (VATTR_IS_ACTIVE(vap, va_name) && vap->va_name != NULL)
        return own_name(node, vap);
    return 0;
}

/* ---- Directories and links ---- */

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

static int apfs_vnop_readdir(struct vnop_readdir_args *ap)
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
        listing_add(&l, dir->ino == APFS_ROOT_INODE ? dir->ino : dir->info.parent_id, DT_DIR,
                    (const uint8_t *)"..", 2, DIR_ENTRIES) == 0)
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
    return error;
}

static int apfs_vnop_readlink(struct vnop_readlink_args *ap)
{
    struct apfs_node *node = apfs_node_of(ap->a_vp);
    struct apfs_mounted *m = node->mounted;
    const size_t size = (size_t)node->info.size;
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

/* ---- Extended attributes ---- */

/* The attributes the file system keeps its own state in are not the caller's to see. */
static int attribute_hidden(const struct apfs_node *node, const char *name, int options)
{
    if (strcmp(name, APFS_SYMLINK_XATTR) == 0)
        return S_ISLNK(node->info.mode);
    if ((node->info.bsd_flags & UF_COMPRESSED) && !(options & XATTR_SHOWCOMPRESSION))
        return strcmp(name, APFS_DECMPFS_XATTR) == 0 || strcmp(name, XATTR_RESOURCEFORK_NAME) == 0;
    return 0;
}

static int apfs_vnop_getxattr(struct vnop_getxattr_args *ap)
{
    struct apfs_node *node = apfs_node_of(ap->a_vp);
    struct apfs_mounted *m = node->mounted;
    const int fork = strcmp(ap->a_name, XATTR_RESOURCEFORK_NAME) == 0;
    uint64_t size = 0;
    uint64_t offset;
    size_t space;
    uint8_t *buffer;
    int error;

    if (attribute_hidden(node, ap->a_name, ap->a_options))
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
        error = apfs_errno(error);
        if (error == 0 && got == 0)
            error = EIO;
        if (error == 0)
            error = uiomove((const char *)buffer, (int)got, ap->a_uio);
        offset += got;
    }
    IOFreeData(buffer, space);
    return error;
}

struct attribute_list {
    const struct apfs_node *node;
    int options;
    char *names; /* NULL while the list is measured */
    size_t size;
    size_t used;
};

static int attribute_add(const char *name, uint32_t length, void *arg)
{
    struct attribute_list *l = arg;
    char own[XATTR_MAXNAMELEN + 1];

    if (length == 0 || length > XATTR_MAXNAMELEN)
        return 0; /* no call could ask for it */
    memcpy(own, name, length);
    own[length] = 0;
    if (attribute_hidden(l->node, own, l->options) || xattr_protected(own))
        return 0;
    if (l->names != NULL) {
        if (length + 1 > l->size - l->used)
            return APFS_ERR_CORRUPT;
        memcpy(l->names + l->used, own, length + 1);
    }
    l->used += length + 1;
    return 0;
}

static int apfs_vnop_listxattr(struct vnop_listxattr_args *ap)
{
    struct apfs_node *node = apfs_node_of(ap->a_vp);
    struct apfs_mounted *m = node->mounted;
    struct attribute_list l = {.node = node, .options = ap->a_options};
    int error;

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
    error = apfs_errno(error);
    if (error == 0)
        error = uiomove(l.names, (int)l.used, ap->a_uio);
    IOFreeData(l.names, l.size);
    return error;
}

/* ---- Contents ---- */

static int is_compressed(const struct apfs_node *node)
{
    return (node->info.bsd_flags & UF_COMPRESSED) != 0;
}

/* Unpacks a part of a compressed file into memory of the kernel, and zeros what is past its end. */
static int unpack(struct apfs_node *node, uint64_t offset, uint8_t *into, size_t length)
{
    struct apfs_mounted *m = node->mounted;
    size_t want = 0;
    size_t done = 0;
    int error = APFS_ERR_OK;

    if (offset < node->info.size)
        want = (size_t)MIN((uint64_t)length, node->info.size - offset);
    while (error == APFS_ERR_OK && done < want) {
        size_t got = 0;

        lck_mtx_lock(m->core_lock);
        error =
            apfs_volume_read(&m->volume, node->ino, offset + done, into + done, want - done, &got);
        lck_mtx_unlock(m->core_lock);
        if (error == APFS_ERR_OK && got == 0)
            error = APFS_ERR_CORRUPT;
        done += got;
    }
    memset(into + done, 0, length - done);
    return apfs_errno(error);
}

/* What the kernel put into pages through a mapping of its own is not a change of the file. */
#define UNPACKED (UPL_COMMIT_CLEAR_DIRTY | UPL_COMMIT_WRITTEN_BY_KERNEL | UPL_COMMIT_FREE_ON_EMPTY)

/*
 * Brings pages of a compressed file into the cache. Those that are there stay as they are, but are
 * committed with the others: on arm64 a page counts as modified once it is mapped for writing.
 */
static int unpack_pages(vnode_t vp, off_t offset, int length)
{
    struct apfs_node *node = apfs_node_of(vp);
    upl_page_info_t *pages = NULL;
    vm_offset_t memory = 0;
    upl_t upl = NULL;
    int error = 0;

    if (ubc_create_upl(vp, offset, length, &upl, &pages, UPL_FILE_IO | UPL_SET_LITE) !=
            KERN_SUCCESS ||
        upl == NULL)
        return ENOMEM;
    if (ubc_upl_map(upl, &memory) != KERN_SUCCESS) {
        ubc_upl_abort(upl, 0);
        return ENOMEM;
    }
    for (int from = 0, to; from < length; from = to) {
        const int valid = upl_valid_page(pages, from / PAGE_SIZE);

        for (to = from + PAGE_SIZE; to < length; to += PAGE_SIZE) {
            if (upl_valid_page(pages, to / PAGE_SIZE) != valid)
                break;
        }
        if (!valid && error == 0)
            error = unpack(node, (uint64_t)(offset + from), (uint8_t *)memory + from,
                           (size_t)(to - from));
        if (!valid && error != 0)
            break;
    }
    ubc_upl_unmap(upl);
    if (error == 0) {
        ubc_upl_commit_range(upl, 0, (upl_size_t)length, UNPACKED | UPL_COMMIT_SPECULATE);
        return 0;
    }
    /* The pages that were valid keep their contents; the others are given up. */
    for (int at = 0; at < length; at += PAGE_SIZE) {
        if (upl_valid_page(pages, at / PAGE_SIZE))
            ubc_upl_commit_range(upl, (upl_offset_t)at, PAGE_SIZE, UNPACKED);
        else
            ubc_upl_abort_range(upl, (upl_offset_t)at, PAGE_SIZE,
                                UPL_ABORT_FREE_ON_EMPTY | UPL_ABORT_ERROR);
    }
    return error;
}

static int read_compressed(vnode_t vp, uio_t uio)
{
    const off_t size = (off_t)apfs_node_of(vp)->info.size;
    int error = 0;

    while (error == 0 && uio_resid(uio) > 0 && uio_offset(uio) < size) {
        const off_t offset = uio_offset(uio);
        const off_t from = trunc_page_64(offset);
        const int span = (int)MIN((off_t)UNPACK_SIZE, (off_t)round_page_64(size) - from);
        const int want = (int)MIN(MIN(uio_resid(uio), (user_ssize_t)(size - offset)),
                                  (user_ssize_t)(span - (offset - from)));
        int left = want;

        /* Copies while the pages are there, and says how much it did not. */
        error = cluster_copy_ubc_data(vp, uio, &left, 0);
        if (error == 0 && left == want) {
            /* The page may be taken back before the copy, so that is tried again, not assumed. */
            error = unpack_pages(vp, from, span);
        }
    }
    return error;
}

static int apfs_vnop_read(struct vnop_read_args *ap)
{
    struct apfs_node *node = apfs_node_of(ap->a_vp);
    const off_t size = (off_t)node->info.size;
    int error;

    if (!vnode_isreg(ap->a_vp))
        return vnode_isdir(ap->a_vp) ? EISDIR : EPERM;
    if (uio_offset(ap->a_uio) < 0)
        return EINVAL;
    if (uio_resid(ap->a_uio) == 0 || uio_offset(ap->a_uio) >= size)
        return 0;
    if (is_compressed(node))
        return read_compressed(ap->a_vp, ap->a_uio);
    error = cluster_read(ap->a_vp, ap->a_uio, size, ap->a_ioflag);
    return error;
}

static int apfs_vnop_pagein(struct vnop_pagein_args *ap)
{
    struct apfs_node *node = apfs_node_of(ap->a_vp);
    const off_t size = (off_t)node->info.size;
    const int commit = (ap->a_flags & UPL_NOCOMMIT) == 0;
    vm_offset_t memory = 0;
    size_t length;
    int error;

    if (!is_compressed(node))
        return cluster_pagein(ap->a_vp, ap->a_pl, ap->a_pl_offset, ap->a_f_offset, (int)ap->a_size,
                              size, ap->a_flags);
    if (ap->a_f_offset < 0 || ap->a_f_offset >= size || (ap->a_f_offset & PAGE_MASK_64) ||
        (ap->a_size & PAGE_MASK) || (ap->a_pl_offset & PAGE_MASK)) {
        if (commit)
            ubc_upl_abort_range(ap->a_pl, ap->a_pl_offset, (upl_size_t)ap->a_size,
                                UPL_ABORT_FREE_ON_EMPTY | UPL_ABORT_ERROR);
        return EINVAL;
    }
    length = (size_t)MIN((off_t)ap->a_size, (off_t)round_page_64(size) - ap->a_f_offset);
    error = ubc_upl_map(ap->a_pl, &memory) == KERN_SUCCESS ? 0 : ENOMEM;
    if (error == 0) {
        error = unpack(node, (uint64_t)ap->a_f_offset, (uint8_t *)memory + ap->a_pl_offset, length);
        ubc_upl_unmap(ap->a_pl);
    }
    if (commit) {
        if (length < ap->a_size)
            ubc_upl_abort_range(ap->a_pl, ap->a_pl_offset + (upl_offset_t)length,
                                (upl_size_t)(ap->a_size - length),
                                UPL_ABORT_FREE_ON_EMPTY | UPL_ABORT_ERROR);
        if (error == 0)
            ubc_upl_commit_range(ap->a_pl, ap->a_pl_offset, (upl_size_t)length, UNPACKED);
        else
            ubc_upl_abort_range(ap->a_pl, ap->a_pl_offset, (upl_size_t)length,
                                UPL_ABORT_FREE_ON_EMPTY | UPL_ABORT_ERROR);
    }
    return error;
}

static int apfs_vnop_blockmap(struct vnop_blockmap_args *ap)
{
    struct apfs_node *node = apfs_node_of(ap->a_vp);
    const struct apfs_mounted *m = node->mounted;
    struct apfs_extent extent;
    uint64_t into;
    int error;

    if (ap->a_bpn == NULL)
        return 0;
    if (!vnode_isreg(ap->a_vp) || is_compressed(node))
        return ENOTSUP;
    if (ap->a_foffset < 0)
        return EINVAL;
    error = apfs_node_extent(node, (uint64_t)ap->a_foffset, &extent);
    if (error != 0)
        return error;
    into = (uint64_t)ap->a_foffset - extent.offset;
    if (extent.paddr == 0)
        *ap->a_bpn = -1;
    else
        *ap->a_bpn = (daddr64_t)((extent.paddr * m->container.block_size + into) / m->device_block);
    if (ap->a_run != NULL)
        *ap->a_run = (size_t)MIN(extent.length - into, (uint64_t)ap->a_size);
    if (ap->a_poff != NULL)
        *(int *)ap->a_poff = 0;
    return 0;
}

static int apfs_vnop_blktooff(struct vnop_blktooff_args *ap)
{
    const uint32_t block = apfs_node_of(ap->a_vp)->mounted->container.block_size;

    *ap->a_offset = (off_t)ap->a_lblkno * block;
    return 0;
}

static int apfs_vnop_offtoblk(struct vnop_offtoblk_args *ap)
{
    const uint32_t block = apfs_node_of(ap->a_vp)->mounted->container.block_size;

    *ap->a_lblkno = (daddr64_t)(ap->a_offset / block);
    return 0;
}

static int apfs_vnop_strategy(struct vnop_strategy_args *ap)
{
    return buf_strategy(apfs_node_of(buf_vnode(ap->a_bp))->mounted->device, ap);
}

/* ---- The rest ---- */

/* The next hole, or the next data, at or after an offset. A file ends in a hole. */
static int seek_run(struct apfs_node *node, off_t *offset, int hole)
{
    const uint64_t size = node->info.size;
    uint64_t at = (uint64_t)*offset;

    if (!S_ISREG(node->info.mode))
        return ENOTTY;
    if (*offset < 0 || at >= size)
        return ENXIO;
    if (is_compressed(node)) {
        if (hole)
            *offset = (off_t)size;
        return 0;
    }
    while (at < size) {
        struct apfs_extent extent;
        const int error = apfs_node_extent(node, at, &extent);

        if (error != 0)
            return error;
        if ((extent.paddr == 0) == (hole != 0)) {
            *offset = (off_t)at;
            return 0;
        }
        at = extent.offset + extent.length;
    }
    if (!hole)
        return ENXIO;
    *offset = (off_t)size;
    return 0;
}

static int apfs_vnop_ioctl(struct vnop_ioctl_args *ap)
{
    struct apfs_node *node = apfs_node_of(ap->a_vp);

    switch (ap->a_command) {
    case FSIOC_FIOSEEKHOLE:
        return seek_run(node, (off_t *)(void *)ap->a_data, 1);
    case FSIOC_FIOSEEKDATA:
        return seek_run(node, (off_t *)(void *)ap->a_data, 0);
    case SPOTLIGHT_IOC_GET_MOUNT_TIME:
        *(uint32_t *)(void *)ap->a_data = node->mounted->mount_time;
        return 0;
    case FSIOC_KERNEL_ROOTAUTH:
        return ENOTSUP; /* no sealed volume is mounted yet */
    default:
        return ENOTTY;
    }
}

static int apfs_vnop_pathconf(struct vnop_pathconf_args *ap)
{
    const struct apfs_mounted *m = apfs_node_of(ap->a_vp)->mounted;
    const int folds = (m->volume.incompat_flags & APFS_INCOMPAT_CASE_INSENSITIVE) != 0;

    switch (ap->a_name) {
    case _PC_LINK_MAX:
        *ap->a_retval = 32767;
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
    case _PC_CASE_PRESERVING:
        *ap->a_retval = 200112;
        if (ap->a_name == _PC_CASE_PRESERVING)
            *ap->a_retval = 1;
        return 0;
    case _PC_CASE_SENSITIVE:
        *ap->a_retval = !folds;
        return 0;
    case _PC_FILESIZEBITS:
        *ap->a_retval = 64;
        return 0;
    case _PC_XATTR_SIZE_BITS:
        *ap->a_retval = 64;
        return 0;
    case _PC_MIN_HOLE_SIZE:
        *ap->a_retval = (int)m->container.block_size;
        return 0;
    default:
        return EINVAL;
    }
}

static int apfs_vnop_reclaim(struct vnop_reclaim_args *ap)
{
    apfs_node_reclaim(ap->a_vp);
    return 0;
}

static int apfs_vnop_nothing(void *ap)
{
    (void)ap;
    return 0;
}

static int apfs_vnop_select(struct vnop_select_args *ap)
{
    (void)ap;
    return 1;
}

static int apfsspec_close(struct vnop_close_args *ap)
{
    return spec_close(ap);
}

int (**apfs_vnodeop_p)(void *);
int (**apfs_specop_p)(void *);
int (**apfs_fifoop_p)(void *);

#define OP(name, function) &vnop_##name##_desc, (vnop_t)(void *)(function)

/*
 * What is not here is refused; a read-only mount turns the writers away before that. A page-out has
 * to be here all the same: xnu asks for one when a page only looks modified, as on arm64 after
 * a read around it from a ramdisk, and whoever refuses has to give the pages back.
 */
static const struct vnodeopv_entry_desc vnodeop_entries[] = {
    {&vnop_default_desc, (vnop_t)(void *)vn_default_error},
    {OP(lookup, apfs_vnop_lookup)},
    {OP(open, apfs_vnop_nothing)},
    {OP(close, apfs_vnop_nothing)},
    {OP(getattr, apfs_vnop_getattr)},
    {OP(read, apfs_vnop_read)},
    {OP(ioctl, apfs_vnop_ioctl)},
    {OP(select, apfs_vnop_select)},
    {OP(mmap, apfs_vnop_nothing)},
    {OP(mnomap, apfs_vnop_nothing)},
    {OP(fsync, apfs_vnop_nothing)},
    {OP(readdir, apfs_vnop_readdir)},
    {OP(readlink, apfs_vnop_readlink)},
    {OP(inactive, apfs_vnop_nothing)},
    {OP(reclaim, apfs_vnop_reclaim)},
    {OP(strategy, apfs_vnop_strategy)},
    {OP(pathconf, apfs_vnop_pathconf)},
    {OP(pagein, apfs_vnop_pagein)},
    {OP(pageout, err_pageout)},
    {OP(blktooff, apfs_vnop_blktooff)},
    {OP(offtoblk, apfs_vnop_offtoblk)},
    {OP(blockmap, apfs_vnop_blockmap)},
    {OP(getxattr, apfs_vnop_getxattr)},
    {OP(listxattr, apfs_vnop_listxattr)},
    {NULL, NULL},
};

static const struct vnodeopv_entry_desc specop_entries[] = {
    {&vnop_default_desc, (vnop_t)(void *)vn_default_error},
    {OP(lookup, spec_lookup)},
    {OP(open, spec_open)},
    {OP(close, apfsspec_close)},
    {OP(getattr, apfs_vnop_getattr)},
    {OP(read, spec_read)},
    {OP(write, spec_write)},
    {OP(ioctl, spec_ioctl)},
    {OP(select, spec_select)},
    {OP(revoke, nop_revoke)},
    {OP(mmap, err_mmap)},
    {OP(fsync, spec_fsync)},
    {OP(inactive, apfs_vnop_nothing)},
    {OP(reclaim, apfs_vnop_reclaim)},
    {OP(strategy, spec_strategy)},
    {OP(pageout, err_pageout)},
    {OP(pathconf, spec_pathconf)},
    {OP(blktooff, apfs_vnop_blktooff)},
    {OP(offtoblk, apfs_vnop_offtoblk)},
    {OP(getxattr, apfs_vnop_getxattr)},
    {OP(listxattr, apfs_vnop_listxattr)},
    {NULL, NULL},
};

static const struct vnodeopv_entry_desc fifoop_entries[] = {
    {&vnop_default_desc, (vnop_t)(void *)vn_default_error},
    {OP(lookup, fifo_lookup)},
    {OP(open, fifo_open)},
    {OP(close, fifo_close)},
    {OP(getattr, apfs_vnop_getattr)},
    {OP(read, fifo_read)},
    {OP(write, fifo_write)},
    {OP(ioctl, fifo_ioctl)},
    {OP(select, fifo_select)},
    {OP(revoke, nop_revoke)},
    {OP(mmap, err_mmap)},
    {OP(fsync, apfs_vnop_nothing)},
    {OP(inactive, apfs_vnop_nothing)},
    {OP(reclaim, apfs_vnop_reclaim)},
    {OP(pageout, err_pageout)},
    {OP(pathconf, fifo_pathconf)},
    {OP(blktooff, apfs_vnop_blktooff)},
    {OP(offtoblk, apfs_vnop_offtoblk)},
    {OP(getxattr, apfs_vnop_getxattr)},
    {OP(listxattr, apfs_vnop_listxattr)},
    {NULL, NULL},
};

struct vnodeopv_desc apfs_vnodeop_opv_desc = {&apfs_vnodeop_p, vnodeop_entries};
struct vnodeopv_desc apfs_specop_opv_desc = {&apfs_specop_p, specop_entries};
struct vnodeopv_desc apfs_fifoop_opv_desc = {&apfs_fifoop_p, fifoop_entries};
