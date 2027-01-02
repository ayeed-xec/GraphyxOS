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

#include "tmpfs_vfs.h"

/* ---- Attributes ---- */

static int acl_copy(const struct kauth_acl *from, kauth_acl_t *to)
{
    *to = NULL;
    if (from == NULL)
        return 0;
    *to = kauth_acl_alloc((int)from->acl_entrycount);
    if (*to == NULL)
        return ENOMEM;
    memcpy(*to, from, KAUTH_ACL_COPYSIZE(from));
    return 0;
}

/* Sets all but the size, with the node's lock held exclusive or the node known to nobody else. */
static int attributes_set(struct tmpfs_node *node, struct vnode_attr *vap)
{
    int error;

    if (VATTR_IS_ACTIVE(vap, va_acl)) {
        kauth_acl_t acl;

        error = acl_copy(vap->va_acl, &acl);
        if (error != 0)
            return error;
        if (node->acl != NULL)
            kauth_acl_free(node->acl);
        node->acl = acl;
        VATTR_SET_SUPPORTED(vap, va_acl);
    }
    if (VATTR_IS_ACTIVE(vap, va_uid)) {
        node->owner = vap->va_uid;
        node->owner_id = kauth_null_guid;
        VATTR_SET_SUPPORTED(vap, va_uid);
    }
    if (VATTR_IS_ACTIVE(vap, va_gid)) {
        node->group = vap->va_gid;
        node->group_id = kauth_null_guid;
        VATTR_SET_SUPPORTED(vap, va_gid);
    }
    if (VATTR_IS_ACTIVE(vap, va_uuuid)) {
        node->owner_id = vap->va_uuuid;
        VATTR_SET_SUPPORTED(vap, va_uuuid);
    }
    if (VATTR_IS_ACTIVE(vap, va_guuid)) {
        node->group_id = vap->va_guuid;
        VATTR_SET_SUPPORTED(vap, va_guuid);
    }
    if (VATTR_IS_ACTIVE(vap, va_mode)) {
        node->mode = vap->va_mode & ALLPERMS;
        VATTR_SET_SUPPORTED(vap, va_mode);
    }
    if (VATTR_IS_ACTIVE(vap, va_flags)) {
        node->flags = vap->va_flags;
        VATTR_SET_SUPPORTED(vap, va_flags);
    }
    lck_mtx_lock(node->leaf);
    if (VATTR_IS_ACTIVE(vap, va_access_time)) {
        node->access_time = vap->va_access_time;
        VATTR_SET_SUPPORTED(vap, va_access_time);
    }
    if (VATTR_IS_ACTIVE(vap, va_modify_time)) {
        node->modify_time = vap->va_modify_time;
        VATTR_SET_SUPPORTED(vap, va_modify_time);
        /* A file is not older than what is in it, and utimes(2) is how that is said. */
        if (!VATTR_IS_ACTIVE(vap, va_create_time) &&
            (node->modify_time.tv_sec < node->create_time.tv_sec ||
             (node->modify_time.tv_sec == node->create_time.tv_sec &&
              node->modify_time.tv_nsec < node->create_time.tv_nsec)))
            node->create_time = node->modify_time;
    }
    if (VATTR_IS_ACTIVE(vap, va_create_time)) {
        node->create_time = vap->va_create_time;
        VATTR_SET_SUPPORTED(vap, va_create_time);
    }
    if (VATTR_IS_ACTIVE(vap, va_backup_time)) {
        node->backup_time = vap->va_backup_time;
        VATTR_SET_SUPPORTED(vap, va_backup_time);
    }
    tmpfs_node_touch_locked(node, TMPFS_CHANGED);
    if (VATTR_IS_ACTIVE(vap, va_change_time)) {
        node->change_time = vap->va_change_time;
        VATTR_SET_SUPPORTED(vap, va_change_time);
    }
    lck_mtx_unlock(node->leaf);
    return 0;
}

int tmpfs_node_describe(struct tmpfs_node *node, struct vnode_attr *vap, vfs_context_t context)
{
    /* The VFS fills these in for all but itself. */
    node->owner = kauth_cred_getuid(vfs_context_ucred(context));
    node->group = kauth_cred_getgid(vfs_context_ucred(context));
    node->mode = node->type == VDIR ? 0777 : 0666;
    if (node->type == VBLK || node->type == VCHR) {
        if (!VATTR_IS_ACTIVE(vap, va_rdev))
            return EINVAL;
        node->rdev = vap->va_rdev;
        VATTR_SET_SUPPORTED(vap, va_rdev);
    }
    return attributes_set(node, vap);
}

int tmpfs_vnop_setattr(struct vnop_setattr_args *ap)
{
    struct tmpfs_node *node = tmpfs_node_of(ap->a_vp);
    struct vnode_attr *vap = ap->a_vap;
    int error = 0;

    lck_rw_lock_exclusive(node->lock);
    if (VATTR_IS_ACTIVE(vap, va_data_size)) {
        if (node->type == VDIR)
            error = EISDIR;
        else if (node->type == VLNK)
            error = EPERM;
        else if (node->type == VREG) {
            error = tmpfs_file_set_size(node, ap->a_vp, vap->va_data_size);
            if (error == 0)
                tmpfs_node_touch(node, TMPFS_MODIFIED);
        }
        if (error == 0)
            VATTR_SET_SUPPORTED(vap, va_data_size);
    }
    if (error == 0)
        error = attributes_set(node, vap);
    lck_rw_unlock_exclusive(node->lock);
    return error;
}

int tmpfs_vnop_getattr(struct vnop_getattr_args *ap)
{
    struct tmpfs_node *node = tmpfs_node_of(ap->a_vp);
    struct vnode_attr *vap = ap->a_vap;
    const bool dir = node->type == VDIR;
    uint64_t parent = TMPFS_ROOT_INODE;
    uint64_t size;
    uint64_t allocated;
    uint64_t fork;
    int error = 0;

    lck_rw_lock_shared(node->lock);
    VATTR_RETURN(vap, va_type, node->type);
    VATTR_RETURN(vap, va_mode, (mode_t)node->mode);
    VATTR_RETURN(vap, va_uid, node->owner);
    VATTR_RETURN(vap, va_gid, node->group);
    VATTR_RETURN(vap, va_flags, node->flags);
    VATTR_RETURN(vap, va_fsid, (uint32_t)node->volume->dev);
    VATTR_RETURN(vap, va_fileid, node->ino);
    VATTR_RETURN(vap, va_linkid, node->ino);
    VATTR_RETURN(vap, va_gen, 0);
    VATTR_RETURN(vap, va_encoding, 0x7e); /* UTF-8 */
    VATTR_RETURN(vap, va_rdev, node->type == VBLK || node->type == VCHR ? node->rdev : 0);
    VATTR_RETURN(vap, va_iosize, TMPFS_IO_SIZE);
    /* Without all three of these the kernel looks for them in an attribute, and drops the list. */
    VATTR_RETURN(vap, va_uuuid, node->owner_id);
    VATTR_RETURN(vap, va_guuid, node->group_id);
    if (VATTR_IS_ACTIVE(vap, va_acl)) {
        error = acl_copy(node->acl, &vap->va_acl);
        if (error == 0)
            VATTR_SET_SUPPORTED(vap, va_acl);
    }
    fork = node->fork_size;

    lck_mtx_lock(node->leaf);
    size = dir ? (node->directory.count + 2) * 32 : node->size;
    allocated = node->store.pages * PAGE_SIZE;
    if (dir) {
        VATTR_RETURN(vap, va_nlink, node->directory.count + 2);
        VATTR_RETURN(vap, va_nchildren, node->directory.count);
        VATTR_RETURN(vap, va_dirlinkcount, 1);
    }
    else {
        VATTR_RETURN(vap, va_nlink, node->links);
    }
    VATTR_RETURN(vap, va_create_time, node->create_time);
    VATTR_RETURN(vap, va_modify_time, node->modify_time);
    VATTR_RETURN(vap, va_change_time, node->change_time);
    VATTR_RETURN(vap, va_access_time, node->access_time);
    VATTR_RETURN(vap, va_backup_time, node->backup_time);
    VATTR_RETURN(vap, va_data_size, size);
    VATTR_RETURN(vap, va_data_alloc, allocated);
    VATTR_RETURN(vap, va_rsrc_length, fork);
    VATTR_RETURN(vap, va_rsrc_alloc, node->fork.pages * PAGE_SIZE);
    VATTR_RETURN(vap, va_total_size, size + fork);
    VATTR_RETURN(vap, va_total_alloc, allocated + node->fork.pages * PAGE_SIZE);
    if (node->entry != NULL) {
        parent = node->entry->parent->ino;
        VATTR_RETURN(vap, va_addedtime, node->entry->added);
        /* Which of its names a file with several was reached by is for the VFS to say. */
        if (VATTR_IS_ACTIVE(vap, va_name) && vap->va_name != NULL && node->links == 1) {
            strlcpy(vap->va_name, node->entry->name, MAXPATHLEN);
            VATTR_SET_SUPPORTED(vap, va_name);
        }
    }
    else if (node == node->volume->root) {
        parent = 1; /* what is above the root of any volume */
        if (VATTR_IS_ACTIVE(vap, va_name) && vap->va_name != NULL) {
            strlcpy(vap->va_name, "tmpfs", MAXPATHLEN);
            VATTR_SET_SUPPORTED(vap, va_name);
        }
    }
    VATTR_RETURN(vap, va_parentid, parent);
    lck_mtx_unlock(node->leaf);
    lck_rw_unlock_shared(node->lock);
    return error;
}

/* ---- Extended attributes ---- */

static struct tmpfs_attribute *attribute_find(struct tmpfs_node *node, const char *name)
{
    struct tmpfs_attribute *a;

    LIST_FOREACH(a, &node->attributes, link)
    {
        if (strcmp(a->name, name) == 0)
            return a;
    }
    return NULL;
}

static uint64_t attribute_charge(const struct tmpfs_attribute *a)
{
    return sizeof(*a) + a->name_size + a->size;
}

static void attribute_free(struct tmpfs_node *node, struct tmpfs_attribute *a)
{
    tmpfs_space_give(&node->volume->space, attribute_charge(a));
    if (a->value != NULL)
        tmpfs_host_data_free(a->value, a->size);
    if (a->name != NULL)
        tmpfs_host_data_free(a->name, a->name_size);
    IOFreeType(a, struct tmpfs_attribute);
}

void tmpfs_attributes_free(struct tmpfs_node *node)
{
    struct tmpfs_attribute *a;

    while ((a = LIST_FIRST(&node->attributes)) != NULL) {
        LIST_REMOVE(a, link);
        attribute_free(node, a);
    }
}

static bool is_fork(const char *name)
{
    return strcmp(name, XATTR_RESOURCEFORK_NAME) == 0;
}

/* A resource fork can be of any size, and it is read and written in parts. */
static int fork_read(struct tmpfs_node *node, uio_t uio)
{
    uint8_t *buffer;
    int error = 0;

    if (uio_offset(uio) < 0)
        return EINVAL;
    buffer = IOMallocZeroData(TMPFS_IO_SIZE);
    if (buffer == NULL)
        return ENOMEM;
    while (error == 0 && uio_resid(uio) > 0 && (uint64_t)uio_offset(uio) < node->fork_size) {
        const uint64_t offset = (uint64_t)uio_offset(uio);
        const uint64_t n = MIN((uint64_t)uio_resid(uio), node->fork_size - offset);
        const uint32_t part = (uint32_t)MIN(n, TMPFS_IO_SIZE);

        lck_mtx_lock(node->leaf);
        error = tmpfs_store_read(&node->fork, offset, buffer, part);
        lck_mtx_unlock(node->leaf);
        if (error == 0)
            error = uiomove((const char *)buffer, (int)part, uio);
    }
    IOFreeData(buffer, TMPFS_IO_SIZE);
    return error;
}

static int fork_write(struct tmpfs_node *node, uio_t uio)
{
    const uint64_t start = (uint64_t)uio_offset(uio);
    const uint64_t length = (uint64_t)uio_resid(uio);
    uint8_t *buffer;
    int error = 0;

    if (uio_offset(uio) < 0 || uio_resid(uio) < 0)
        return EINVAL;
    if (start > TMPFS_MAX_FILE || length > TMPFS_MAX_FILE - start)
        return E2BIG;
    buffer = IOMallocZeroData(TMPFS_IO_SIZE);
    if (buffer == NULL)
        return ENOMEM;
    lck_mtx_lock(node->leaf);
    if (!tmpfs_store_reserve(&node->fork, start, length))
        error = ENOSPC;
    else if (start > node->fork_size)
        /* What the last page has behind the end is no part of what comes after it. */
        error = tmpfs_store_zero(&node->fork, node->fork_size,
                                 round_page_64(node->fork_size) - node->fork_size);
    lck_mtx_unlock(node->leaf);
    while (error == 0 && uio_resid(uio) > 0) {
        const uint64_t offset = (uint64_t)uio_offset(uio);
        const uint32_t part = (uint32_t)MIN((uint64_t)uio_resid(uio), TMPFS_IO_SIZE);

        error = uiomove((char *)buffer, (int)part, uio);
        if (error != 0)
            break;
        lck_mtx_lock(node->leaf);
        error = tmpfs_store_write(&node->fork, offset, buffer, part);
        lck_mtx_unlock(node->leaf);
        if (error == 0)
            node->fork_size = MAX(node->fork_size, offset + part);
    }
    if (error != 0) {
        lck_mtx_lock(node->leaf);
        tmpfs_store_truncate(&node->fork, node->fork_size);
        lck_mtx_unlock(node->leaf);
    }
    IOFreeData(buffer, TMPFS_IO_SIZE);
    return error;
}

int tmpfs_vnop_getxattr(struct vnop_getxattr_args *ap)
{
    struct tmpfs_node *node = tmpfs_node_of(ap->a_vp);
    struct tmpfs_attribute *a;
    int error = 0;

    lck_rw_lock_shared(node->lock);
    if (is_fork(ap->a_name)) {
        if (node->fork_size == 0)
            error = ENOATTR;
        else if (ap->a_uio == NULL)
            *ap->a_size = (size_t)node->fork_size;
        else
            error = fork_read(node, ap->a_uio);
    }
    else if ((a = attribute_find(node, ap->a_name)) == NULL) {
        error = ENOATTR;
    }
    else if (ap->a_uio == NULL) {
        *ap->a_size = a->size;
    }
    else if (uio_offset(ap->a_uio) != 0) {
        error = EINVAL; /* the resource fork alone has positions */
    }
    else if ((user_size_t)uio_resid(ap->a_uio) < a->size) {
        error = ERANGE;
    }
    else if (a->size != 0) {
        error = uiomove((const char *)a->value, (int)a->size, ap->a_uio);
    }
    lck_rw_unlock_shared(node->lock);
    return error;
}

/* Reads the value from the caller, who may name memory that is not there. */
static int attribute_new(struct tmpfs_node *node, const char *name, uio_t uio,
                         struct tmpfs_attribute **out)
{
    struct tmpfs_space *space = &node->volume->space;
    struct tmpfs_attribute *a;
    int error = 0;

    if (uio_offset(uio) != 0)
        return EINVAL;
    if (uio_resid(uio) > (user_ssize_t)TMPFS_MAX_ATTRIBUTE)
        return E2BIG;
    a = IOMallocType(struct tmpfs_attribute);
    a->name_size = (uint32_t)strlen(name) + 1;
    a->size = (uint32_t)uio_resid(uio);
    if (!tmpfs_space_take(space, attribute_charge(a))) {
        IOFreeType(a, struct tmpfs_attribute);
        return ENOSPC;
    }
    a->name = tmpfs_host_data_new(a->name_size);
    if (a->size != 0)
        a->value = tmpfs_host_data_new(a->size);
    if (a->name == NULL || (a->size != 0 && a->value == NULL))
        error = ENOMEM;
    if (error == 0)
        memcpy(a->name, name, a->name_size);
    if (error == 0 && a->size != 0)
        error = uiomove((char *)a->value, (int)a->size, uio);
    if (error != 0) {
        attribute_free(node, a);
        return error;
    }
    *out = a;
    return 0;
}

int tmpfs_vnop_setxattr(struct vnop_setxattr_args *ap)
{
    struct tmpfs_node *node = tmpfs_node_of(ap->a_vp);
    const bool fork = is_fork(ap->a_name);
    struct tmpfs_attribute *fresh = NULL;
    struct tmpfs_attribute *old = NULL;
    bool exists;
    int error = 0;

    if (ap->a_uio == NULL)
        return EINVAL;
    if (fork && node->type != VREG)
        return EPERM;
    if (!fork)
        error = attribute_new(node, ap->a_name, ap->a_uio, &fresh);
    if (error != 0)
        return error;
    lck_rw_lock_exclusive(node->lock);
    if (!fork)
        old = attribute_find(node, ap->a_name);
    exists = fork ? node->fork_size != 0 : old != NULL;
    if (exists && (ap->a_options & XATTR_CREATE)) {
        error = EEXIST;
    }
    else if (!exists && (ap->a_options & XATTR_REPLACE)) {
        error = ENOATTR;
    }
    else if (fork) {
        error = fork_write(node, ap->a_uio);
    }
    else {
        if (old != NULL)
            LIST_REMOVE(old, link);
        LIST_INSERT_HEAD(&node->attributes, fresh, link);
        fresh = NULL;
    }
    if (error == 0)
        tmpfs_node_touch(node, TMPFS_CHANGED);
    lck_rw_unlock_exclusive(node->lock);
    if (fresh != NULL)
        attribute_free(node, fresh);
    if (error == 0 && old != NULL)
        attribute_free(node, old);
    return error;
}

int tmpfs_vnop_removexattr(struct vnop_removexattr_args *ap)
{
    struct tmpfs_node *node = tmpfs_node_of(ap->a_vp);
    struct tmpfs_attribute *old = NULL;
    int error = 0;

    lck_rw_lock_exclusive(node->lock);
    if (is_fork(ap->a_name)) {
        if (node->fork_size == 0)
            error = ENOATTR;
        lck_mtx_lock(node->leaf);
        tmpfs_store_truncate(&node->fork, 0);
        lck_mtx_unlock(node->leaf);
        node->fork_size = 0;
    }
    else {
        old = attribute_find(node, ap->a_name);
        if (old == NULL)
            error = ENOATTR;
        else
            LIST_REMOVE(old, link);
    }
    if (error == 0)
        tmpfs_node_touch(node, TMPFS_CHANGED);
    lck_rw_unlock_exclusive(node->lock);
    if (old != NULL)
        attribute_free(node, old);
    return error;
}

static int list_name(struct vnop_listxattr_args *ap, const char *name, size_t size)
{
    if (ap->a_uio == NULL) {
        *ap->a_size += size;
        return 0;
    }
    if (uio_resid(ap->a_uio) < (user_ssize_t)size)
        return ERANGE;
    return uiomove(name, (int)size, ap->a_uio);
}

int tmpfs_vnop_listxattr(struct vnop_listxattr_args *ap)
{
    struct tmpfs_node *node = tmpfs_node_of(ap->a_vp);
    struct tmpfs_attribute *a;
    int error = 0;

    *ap->a_size = 0;
    lck_rw_lock_shared(node->lock);
    LIST_FOREACH(a, &node->attributes, link)
    {
        error = list_name(ap, a->name, a->name_size);
        if (error != 0)
            break;
    }
    if (error == 0 && node->fork_size != 0)
        error = list_name(ap, XATTR_RESOURCEFORK_NAME, sizeof(XATTR_RESOURCEFORK_NAME));
    lck_rw_unlock_shared(node->lock);
    return error;
}
