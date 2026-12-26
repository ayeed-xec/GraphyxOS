/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* Mounting a volume read-only, and what statfs(2) and getattrlist(2) say about it. */

#include <sys/param.h>

#include <sys/attr.h>
#include <sys/disk.h>
#include <sys/errno.h>
#include <sys/stat.h>
#include <sys/systm.h>
#include <sys/time.h>
#include <sys/vnode_if.h>

#include <IOKit/IOLib.h>
#include <libkern/libkern.h>

#include "apfs_vfs.h"

#define APFS_ROLE_SYSTEM 0x1u
/* df -i on macOS shows this many inodes to spare for a free block. */
#define APFS_INODES_PER_FREE_BLOCK 40ull
#define APFS_IO_SIZE 1048576u

/*
 * The volume to mount. The container's device stands for all of its volumes until they have
 * devices of their own, so this is the only one, or the only one for a system.
 */
static int volume_choose(struct apfs_mounted *m, uint64_t *fs_oid)
{
    uint64_t only = 0;
    uint64_t system = 0;
    uint32_t volumes = 0;
    uint32_t systems = 0;

    for (uint32_t i = 0; i < m->container.max_fs; i++) {
        const uint64_t oid = m->container.fs_oid[i];
        int error;

        if (oid == 0)
            continue;
        volumes++;
        only = oid;
        error = apfs_volume_open(&m->host, &m->container, oid, &m->volume);
        if (error == APFS_ERR_UNSUPPORTED)
            continue;
        if (error != APFS_ERR_OK)
            return error;
        if (m->volume.info.role == APFS_ROLE_SYSTEM) {
            systems++;
            system = oid;
        }
        apfs_volume_close(&m->volume);
    }
    if (volumes == 0)
        return APFS_ERR_NOTFOUND;
    if (volumes != 1 && systems != 1) {
        printf("apfs: %u volumes, and %u of them for a system: none is the one to mount\n", volumes,
               systems);
        return APFS_ERR_INVAL;
    }
    *fs_oid = volumes == 1 ? only : system;
    return APFS_ERR_OK;
}

static int device_measure(struct apfs_mounted *m, uint64_t *bytes, vfs_context_t context)
{
    uint32_t size = 0;
    uint64_t count = 0;
    int error;

    error = VNOP_IOCTL(m->device, DKIOCGETBLOCKSIZE, (caddr_t)&size, 0, context);
    if (error == 0)
        error = VNOP_IOCTL(m->device, DKIOCGETBLOCKCOUNT, (caddr_t)&count, 0, context);
    if (error != 0)
        return error;
    if (size < DEV_BSIZE || size > 4096 || !powerof2(size) || count > UINT64_MAX / size)
        return ENXIO;
    m->device_block = size;
    *bytes = count * size;
    return 0;
}

static void mounted_free(struct apfs_mounted *m)
{
    apfs_nodes_free(m);
    if (m->core_lock != NULL)
        lck_mtx_free(m->core_lock, apfs_lock_group);
    if (m->node_lock != NULL)
        lck_mtx_free(m->node_lock, apfs_lock_group);
    IOFreeType(m, struct apfs_mounted);
}

static int apfs_vfs_mount(mount_t mp, vnode_t device, user_addr_t data, vfs_context_t context)
{
    struct vfsstatfs *st = vfs_statfs(mp);
    struct apfs_file_info root;
    struct apfs_mounted *m;
    struct timeval now;
    uint64_t bytes = 0;
    uint64_t fs_oid = 0;
    int error;

    (void)data;
    if (vfs_isupdate(mp))
        return vfs_iswriteupgrade(mp) ? EROFS : 0;
    if (device == NULLVP)
        return EINVAL;

    m = IOMallocType(struct apfs_mounted);
    m->mp = mp;
    m->device = device;
    m->dev = vnode_specrdev(device);
    m->core_lock = lck_mtx_alloc_init(apfs_lock_group, LCK_ATTR_NULL);
    m->node_lock = lck_mtx_alloc_init(apfs_lock_group, LCK_ATTR_NULL);
    error = m->core_lock == NULL || m->node_lock == NULL ? ENOMEM : apfs_nodes_init(m);
    if (error != 0)
        goto fail;
    error = device_measure(m, &bytes, context);
    if (error != 0)
        goto fail;

    apfs_host_init(m);
    error = apfs_nx_open(&m->host, &m->container);
    if (error != APFS_ERR_OK) {
        error = apfs_errno(error);
        goto fail;
    }
    /* It is ours from here on, so a refusal is worth a line. */
    if (!vfs_isrdonly(mp)) {
        printf("apfs: only a read-only mount is implemented\n");
        error = EROFS;
        goto fail;
    }
    if (m->container.block_count > bytes / m->container.block_size) {
        printf("apfs: the container has %llu blocks and its device ends before them\n",
               m->container.block_count);
        error = EIO;
        goto fail;
    }
    error = volume_choose(m, &fs_oid);
    if (error == APFS_ERR_OK)
        error = apfs_volume_open(&m->host, &m->container, fs_oid, &m->volume);
    if (error != APFS_ERR_OK) {
        printf("apfs: the volume does not open (%d)\n", error);
        error = apfs_errno(error);
        goto fail;
    }
    error = apfs_nx_free_blocks(&m->container, &m->free_blocks);
    if (error == APFS_ERR_OK)
        error = apfs_volume_stat(&m->volume, APFS_ROOT_INODE, &root);
    if (error == APFS_ERR_OK && !S_ISDIR(root.mode))
        error = APFS_ERR_CORRUPT;
    if (error != APFS_ERR_OK) {
        printf("apfs: %s: damaged volume (%d)\n", m->volume.info.name, error);
        apfs_volume_close(&m->volume);
        error = apfs_errno(error);
        goto fail;
    }

    microtime(&now);
    m->mount_time = (uint32_t)now.tv_sec;
    vfs_setfsprivate(mp, m);
    vfs_setflags(mp, MNT_DOVOLFS | MNT_JOURNALED);
    vfs_setlocklocal(mp);
    vfs_setextendedsecurity(mp);
    st->f_fsid.val[0] = (int32_t)m->dev;
    st->f_fsid.val[1] = vfs_typenum(mp);
    st->f_bsize = m->container.block_size;
    st->f_iosize = APFS_IO_SIZE;
    return 0;

fail:
    mounted_free(m);
    return error;
}

static int apfs_vfs_start(mount_t mp, int flags, vfs_context_t context)
{
    (void)mp;
    (void)flags;
    (void)context;
    return 0;
}

static int apfs_vfs_unmount(mount_t mp, int flags, vfs_context_t context)
{
    struct apfs_mounted *m = apfs_mounted_of(mp);
    int error;

    (void)context;
    error = vflush(mp, NULLVP, (flags & MNT_FORCE) != 0 ? FORCECLOSE : 0);
    if (error != 0)
        return error;
    vfs_setfsprivate(mp, NULL);
    apfs_volume_close(&m->volume);
    mounted_free(m);
    return 0;
}

static int apfs_vfs_root(mount_t mp, vnode_t *vpp, vfs_context_t context)
{
    (void)context;
    return apfs_node_get(apfs_mounted_of(mp), APFS_ROOT_INODE, NULLVP, NULL, vpp);
}

static int apfs_vfs_vget(mount_t mp, ino64_t ino, vnode_t *vpp, vfs_context_t context)
{
    (void)context;
    return apfs_node_by_number(apfs_mounted_of(mp), ino, vpp);
}

static void capabilities(const struct apfs_mounted *m, vol_capabilities_attr_t *c)
{
    const uint32_t format =
        VOL_CAP_FMT_PERSISTENTOBJECTIDS | VOL_CAP_FMT_SYMBOLICLINKS | VOL_CAP_FMT_HARDLINKS |
        VOL_CAP_FMT_JOURNAL | VOL_CAP_FMT_JOURNAL_ACTIVE | VOL_CAP_FMT_SPARSE_FILES |
        VOL_CAP_FMT_CASE_PRESERVING | VOL_CAP_FMT_FAST_STATFS | VOL_CAP_FMT_2TB_FILESIZE |
        VOL_CAP_FMT_HIDDEN_FILES | VOL_CAP_FMT_PATH_FROM_ID | VOL_CAP_FMT_DECMPFS_COMPRESSION |
        VOL_CAP_FMT_64BIT_OBJECT_IDS | VOL_CAP_FMT_SHARED_SPACE;
    const uint32_t interfaces = VOL_CAP_INT_ATTRLIST | VOL_CAP_INT_ADVLOCK | VOL_CAP_INT_FLOCK |
                                VOL_CAP_INT_EXTENDED_SECURITY | VOL_CAP_INT_EXTENDED_ATTR;

    memset(c, 0, sizeof(*c));
    c->capabilities[VOL_CAPABILITIES_FORMAT] =
        format | ((m->volume.incompat_flags & APFS_INCOMPAT_CASE_INSENSITIVE) != 0
                      ? 0
                      : VOL_CAP_FMT_CASE_SENSITIVE);
    c->capabilities[VOL_CAPABILITIES_INTERFACES] = interfaces;
    /* Every bit the kernel defines is answered, set or not. */
    c->valid[VOL_CAPABILITIES_FORMAT] = 0x07ffffffu;
    c->valid[VOL_CAPABILITIES_INTERFACES] = 0x01ff7fffu;
}

static int apfs_vfs_getattr(mount_t mp, struct vfs_attr *a, vfs_context_t context)
{
    const struct apfs_mounted *m = apfs_mounted_of(mp);
    const struct apfs_volume_info *v = &m->volume.info;
    const uint64_t files = v->files + v->symlinks + v->others;
    const uint64_t spare = m->free_blocks * APFS_INODES_PER_FREE_BLOCK;

    (void)context;
    VFSATTR_RETURN(a, f_objcount, files + v->directories);
    VFSATTR_RETURN(a, f_filecount, files);
    VFSATTR_RETURN(a, f_dircount, v->directories);
    VFSATTR_RETURN(a, f_maxobjcount, files + v->directories + spare);
    VFSATTR_RETURN(a, f_bsize, m->container.block_size);
    VFSATTR_RETURN(a, f_iosize, APFS_IO_SIZE);
    /* The volumes of a container share its space, so its size is that of each of them. */
    VFSATTR_RETURN(a, f_blocks, m->container.block_count);
    VFSATTR_RETURN(a, f_bfree, m->free_blocks);
    VFSATTR_RETURN(a, f_bavail, m->free_blocks);
    VFSATTR_RETURN(a, f_bused, v->alloc_count);
    VFSATTR_RETURN(a, f_files, files + v->directories + spare);
    VFSATTR_RETURN(a, f_ffree, spare);
    VFSATTR_RETURN(a, f_quota, v->quota_count);
    VFSATTR_RETURN(a, f_reserved, v->reserve_count);
    a->f_fsid = vfs_statfs(mp)->f_fsid;
    VFSATTR_SET_SUPPORTED(a, f_fsid);
    if (VFSATTR_IS_ACTIVE(a, f_capabilities)) {
        capabilities(m, &a->f_capabilities);
        VFSATTR_SET_SUPPORTED(a, f_capabilities);
    }
    if (VFSATTR_IS_ACTIVE(a, f_attributes)) {
        attribute_set_t set;

        memset(&set, 0, sizeof(set));
        set.commonattr = ATTR_CMN_VALIDMASK;
        set.volattr = ATTR_VOL_VALIDMASK;
        set.dirattr = ATTR_DIR_VALIDMASK;
        set.fileattr = ATTR_FILE_VALIDMASK;
        a->f_attributes.validattr = set;
        a->f_attributes.nativeattr = set;
        VFSATTR_SET_SUPPORTED(a, f_attributes);
    }
    VFSATTR_RETURN(a, f_create_time, apfs_time(v->formatted_time));
    VFSATTR_RETURN(a, f_modify_time, apfs_time(v->modified_time));
    if (VFSATTR_IS_ACTIVE(a, f_vol_name)) {
        strlcpy(a->f_vol_name, v->name, MAXPATHLEN);
        VFSATTR_SET_SUPPORTED(a, f_vol_name);
    }
    if (VFSATTR_IS_ACTIVE(a, f_uuid)) {
        memcpy(a->f_uuid, v->uuid, sizeof(a->f_uuid));
        VFSATTR_SET_SUPPORTED(a, f_uuid);
    }
    return 0;
}

/* Nothing is ever waiting to be written. */
static int apfs_vfs_sync(mount_t mp, int wait, vfs_context_t context)
{
    (void)mp;
    (void)wait;
    (void)context;
    return 0;
}

static int apfs_vfs_init(struct vfsconf *conf)
{
    (void)conf;
    return 0;
}

static struct vfsops apfs_vfsops = {
    .vfs_mount = apfs_vfs_mount,
    .vfs_start = apfs_vfs_start,
    .vfs_unmount = apfs_vfs_unmount,
    .vfs_root = apfs_vfs_root,
    .vfs_getattr = apfs_vfs_getattr,
    .vfs_sync = apfs_vfs_sync,
    .vfs_vget = apfs_vfs_vget,
    .vfs_init = apfs_vfs_init,
};

static struct vnodeopv_desc *apfs_vnodeop_descs[] = {
    &apfs_vnodeop_opv_desc,
    &apfs_specop_opv_desc,
    &apfs_fifoop_opv_desc,
    NULL,
};

struct vfs_fsentry apfs_fsentry = {
    .vfe_vfsops = &apfs_vfsops,
    .vfe_vopcnt = 3,
    .vfe_opvdescs = apfs_vnodeop_descs,
    .vfe_fsname = "apfs",
    .vfe_flags = VFS_TBLTHREADSAFE | VFS_TBLNOTYPENUM | VFS_TBLLOCALVOL | VFS_TBL64BITREADY |
                 VFS_TBLREADDIR_EXTENDED | VFS_TBLNATIVEXATTR | VFS_TBLCANMOUNTROOT,
};
