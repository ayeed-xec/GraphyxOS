/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* Mounting a volume, and what statfs(2) and getattrlist(2) say about it. */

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
#define APFS_IO_SIZE 2097152u
#define APFS_NAME "apfs.kext (GRAPHYX)" /* in the volume's list of who changed it */
/* The metadata of a container in memory: a 64th of the machine's, between these. */
#define CACHE_BYTES_LEAST (2ull << 20)
#define CACHE_BYTES_MOST (128ull << 20)

/* ---- The volume ---- */

/*
 * The volume to mount. The container's device stands for all of its volumes until they have
 * devices of their own, so this is the only one, or the only one for a system.
 */
static int volume_choose(struct apfs_mounted *m, const struct apfs_nx *nx, uint64_t *fs_oid)
{
    uint64_t only = 0;
    uint64_t system = 0;
    uint32_t volumes = 0;
    uint32_t systems = 0;

    for (uint32_t i = 0; i < nx->max_fs; i++) {
        const uint64_t oid = nx->fs_oid[i];
        int error;

        if (oid == 0)
            continue;
        volumes++;
        only = oid;
        error = apfs_volume_open(&m->host, nx, oid, &m->volume);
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

static uint32_t cache_blocks(const struct apfs_mounted *m)
{
    const uint64_t bytes = MIN(MAX(sane_size / 64, CACHE_BYTES_LEAST), CACHE_BYTES_MOST);

    return (uint32_t)(bytes / m->block_size);
}

static int open_reading(struct apfs_mounted *m, struct apfs_nx *nx, uint64_t before)
{
    struct apfs_volume_survey survey;
    struct apfs_host *host;
    int rc = apfs_cache_create(&m->host, cache_blocks(m), &m->cache);

    if (rc != APFS_ERR_OK)
        return rc;
    host = apfs_cache_host(m->cache);
    rc = apfs_nx_open_before(host, before, nx);
    if (rc == APFS_ERR_OK)
        rc = apfs_volume_open(host, nx, m->fs_oid, &m->volume);
    if (rc == APFS_ERR_OK) {
        rc = apfs_volume_survey(&m->volume, &survey);
        if (rc == APFS_ERR_OK)
            rc = apfs_nx_free_blocks(nx, &m->free_blocks);
        if (rc != APFS_ERR_OK)
            apfs_volume_close(&m->volume);
    }
    if (rc != APFS_ERR_OK) {
        apfs_cache_destroy(m->cache);
        m->cache = NULL;
    }
    return rc;
}

static int open_writing(struct apfs_mounted *m, uint64_t before)
{
    const struct apfs_open_options options = {
        .cache_blocks = cache_blocks(m),
        .before = before,
        .name = APFS_NAME,
        .clears_tails = 1,
    };
    int rc = apfs_container_open(&m->host, &options, &m->writer);

    if (rc != APFS_ERR_OK) {
        m->writer = NULL;
        return rc;
    }
    rc = apfs_volume_attach(m->writer, m->fs_oid, &m->volume);
    if (rc != APFS_ERR_OK) {
        apfs_container_close(m->writer);
        m->writer = NULL;
    }
    return rc;
}

/* What says that a block is not what the ones above it take it for. */
static bool is_damage(int rc)
{
    return rc == APFS_ERR_CKSUM || rc == APFS_ERR_TYPE || rc == APFS_ERR_BOUNDS ||
           rc == APFS_ERR_CORRUPT || rc == APFS_ERR_KEYORDER || rc == APFS_ERR_MAGIC;
}

#define DEVICE_SHORT 1 /* beside the errors of the core */

/*
 * Opens the volume with every node of its tree read, as macOS does (ADR-215). A disk that wrote
 * its superblock before the blocks of the same checkpoint shows here, and then the checkpoint
 * before it is taken. With core_lock held, or the mount known to nobody else.
 */
static int volume_open(struct apfs_mounted *m, bool writing)
{
    struct apfs_nx *nx = IOMallocType(struct apfs_nx);
    uint64_t newest;
    int rc;

    m->open = false;
    apfs_host_init(m, writing);
    rc = apfs_nx_open(&m->host, nx);
    if (rc == APFS_ERR_OK) {
        newest = nx->xid;
        m->block_size = nx->block_size;
        m->block_count = nx->block_count;
        /* Before anything that grows with the count. */
        if (m->block_count > m->device_bytes / m->block_size) {
            printf("apfs: the container has %llu blocks and its device ends before them\n",
                   m->block_count);
            rc = DEVICE_SHORT;
        }
        if (rc == APFS_ERR_OK && m->fs_oid == 0)
            rc = volume_choose(m, nx, &m->fs_oid);
        if (rc == APFS_ERR_OK)
            rc = writing ? open_writing(m, 0) : open_reading(m, nx, 0);
        if (is_damage(rc)) {
            const int second = writing ? open_writing(m, newest) : open_reading(m, nx, newest);

            if (second == APFS_ERR_OK) {
                printf("apfs: %s: checkpoint %llu is damaged (%d), and %llu is used\n",
                       vfs_statfs(m->mp)->f_mntfromname, newest, rc, m->volume.xid);
                rc = second;
            }
        }
    }
    m->open = rc == APFS_ERR_OK;
    IOFreeType(nx, struct apfs_nx);
    return rc;
}

/* What a power cut, or a program that is still there, left without a name. */
static int leftovers_delete(struct apfs_mounted *m)
{
    uint64_t after = 0;
    int error = apfs_change_begin(m);
    int rc;

    if (error != 0)
        return error;
    do
        rc = apfs_volume_finish_truncations(&m->volume);
    while (apfs_change_again(m, &rc));
    error = apfs_change_end(m, rc);
    while (error == 0) {
        uint64_t ino = 0;

        lck_mtx_lock(m->core_lock);
        rc = apfs_volume_next_hidden(&m->volume, after, &ino);
        lck_mtx_unlock(m->core_lock);
        if (rc == APFS_ERR_NOTFOUND)
            break;
        error = apfs_errno(rc);
        if (error == 0 && !apfs_node_in_use(m, ino))
            error = apfs_reap(m, ino);
        after = ino;
    }
    return error;
}

/* Ends all writing and leaves the volume closed. With core_lock held. */
static int volume_close(struct apfs_mounted *m)
{
    int rc = APFS_ERR_OK;

    if (m->writer != NULL) {
        rc = apfs_volume_detach(&m->volume, apfs_now());
        apfs_container_close(m->writer);
        m->writer = NULL;
    }
    else if (m->open) {
        apfs_volume_close(&m->volume);
        apfs_cache_destroy(m->cache);
        m->cache = NULL;
    }
    m->open = false;
    return rc;
}

static int device_measure(struct apfs_mounted *m, vfs_context_t context)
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
    m->device_bytes = count * size;
    return 0;
}

static void mounted_free(struct apfs_mounted *m)
{
    apfs_nodes_free(m);
    lck_mtx_free(m->core_lock, apfs_lock_group);
    lck_mtx_free(m->flush_lock, apfs_lock_group);
    lck_mtx_free(m->gate_lock, apfs_lock_group);
    lck_mtx_free(m->node_lock, apfs_lock_group);
    lck_mtx_free(m->work_lock, apfs_lock_group);
    IOFreeType(m, struct apfs_mounted);
}

static struct apfs_mounted *mounted_new(mount_t mp, vnode_t device)
{
    struct apfs_mounted *m = IOMallocType(struct apfs_mounted);

    m->mp = mp;
    m->device = device;
    m->dev = vnode_specrdev(device);
    m->core_lock = lck_mtx_alloc_init(apfs_lock_group, LCK_ATTR_NULL);
    m->flush_lock = lck_mtx_alloc_init(apfs_lock_group, LCK_ATTR_NULL);
    m->gate_lock = lck_mtx_alloc_init(apfs_lock_group, LCK_ATTR_NULL);
    m->node_lock = lck_mtx_alloc_init(apfs_lock_group, LCK_ATTR_NULL);
    m->work_lock = lck_mtx_alloc_init(apfs_lock_group, LCK_ATTR_NULL);
    LIST_INIT(&m->changed);
    return m;
}

/* The VFS remembers who may write to a vnode, and asks no more whether the mount allows it. */
static int rights_forget(vnode_t vp, __unused void *arg)
{
    vnode_uncache_credentials(vp);
    return VNODE_RETURNED;
}

static int mapping_look(vnode_t vp, void *arg)
{
    bool *found = arg;

    *found |= vnode_isreg(vp) && ubc_is_mapped_writable(vp);
    return *found ? VNODE_RETURNED_DONE : VNODE_RETURNED;
}

/*
 * From reading and writing to reading only. Files that are open or mapped for writing are in the
 * way, unless the caller forces them. The VFS has set the flag already, which would turn the last
 * pages away.
 */
static int downgrade(struct apfs_mounted *m, bool force)
{
    mount_t mp = m->mp;
    bool mapped = false;
    int error;
    int rc;
    int closed;

    atomic_store(&m->closing, true);
    vfs_clearflags(mp, MNT_RDONLY);
    (void)apfs_sync_all(m);
    apfs_worker_pause(m);
    error = vflush(mp, NULLVP, WRITECLOSE | (force ? FORCECLOSE : 0));
    /* A mapping outlives the file that it was made through. */
    if (error == 0 && !force) {
        (void)vnode_iterate(mp, 0, mapping_look, &mapped);
        error = mapped ? EBUSY : 0;
    }
    if (error == 0)
        error = apfs_sync_all(m);
    if (error != 0 && !(force && atomic_load(&m->stopped))) {
        apfs_worker_resume(m);
        vfs_setflags(mp, MNT_RDONLY);
        atomic_store(&m->closing, false);
        return error;
    }
    apfs_worker_stop(m);
    apfs_removed_reap(m);
    /* Contents that have got their blocks are written, and no others get any. */
    lck_mtx_lock(m->core_lock);
    m->frozen = true;
    lck_mtx_unlock(m->core_lock);
    (void)apfs_commit(m, true);
    lck_mtx_lock(m->core_lock);
    vfs_setflags(mp, MNT_RDONLY);
    closed = volume_close(m);
    /* In any case it can be read, as it is on the disk. */
    rc = volume_open(m, false);
    if (closed != APFS_ERR_OK && !force)
        rc = closed;
    m->frozen = false;
    lck_mtx_unlock(m->core_lock);
    atomic_store(&m->closing, false);
    (void)vnode_iterate(mp, 0, rights_forget, NULL);
    return apfs_errno(rc);
}

static int upgrade(struct apfs_mounted *m)
{
    int error;
    int rc;

    lck_mtx_lock(m->core_lock);
    (void)volume_close(m);
    rc = volume_open(m, true);
    if (rc != APFS_ERR_OK) {
        printf("apfs: %s: the volume cannot be written to (%d)\n", vfs_statfs(m->mp)->f_mntonname,
               rc);
        if (volume_open(m, false) != APFS_ERR_OK)
            printf("apfs: %s: nor read any more\n", vfs_statfs(m->mp)->f_mntonname);
    }
    atomic_store(&m->stopped, false);
    lck_mtx_unlock(m->core_lock);
    if (rc != APFS_ERR_OK)
        return apfs_errno(rc);
    error = apfs_worker_start(m);
    if (error == 0)
        error = leftovers_delete(m);
    if (error != 0) {
        apfs_worker_stop(m);
        lck_mtx_lock(m->core_lock);
        (void)volume_close(m);
        (void)volume_open(m, false);
        lck_mtx_unlock(m->core_lock);
    }
    return error;
}

static int apfs_vfs_mount(mount_t mp, vnode_t device, user_addr_t data, vfs_context_t context)
{
    const bool writing = !vfs_isrdonly(mp);
    struct vfsstatfs *st = vfs_statfs(mp);
    struct apfs_file_info root;
    struct apfs_mounted *m;
    struct timeval now;
    int error;
    int rc;

    (void)data;
    if (vfs_isupdate(mp)) {
        m = apfs_mounted_of(mp);
        if (vfs_iswriteupgrade(mp))
            return m->writer == NULL ? upgrade(m) : 0;
        if (vfs_isrdonly(mp) && m->writer != NULL)
            return downgrade(m, vfs_isforce(mp));
        return 0;
    }
    if (device == NULLVP)
        return EINVAL;

    m = mounted_new(mp, device);
    error = apfs_nodes_init(m);
    if (error == 0)
        error = device_measure(m, context);
    if (error == 0) {
        rc = volume_open(m, writing);
        if (rc != APFS_ERR_OK) {
            if (rc == APFS_ERR_UNSUPPORTED && writing)
                printf("apfs: the volume has something that is not written here yet; it can be "
                       "mounted read-only\n");
            else if (rc != APFS_ERR_MAGIC && rc != APFS_ERR_CKSUM)
                printf("apfs: the volume does not open (%d)\n", rc);
            error = rc == DEVICE_SHORT ? EILSEQ : apfs_errno(rc);
        }
    }
    if (error != 0) {
        mounted_free(m);
        return error;
    }

    lck_mtx_lock(m->core_lock);
    rc = apfs_volume_stat(&m->volume, APFS_ROOT_INODE, &root);
    error = apfs_errno(rc == APFS_ERR_OK && !S_ISDIR(root.mode) ? APFS_ERR_CORRUPT : rc);
    if (error != 0)
        printf("apfs: %s: damaged volume (%d)\n", m->volume.info.name, rc);
    lck_mtx_unlock(m->core_lock);
    if (error == 0 && writing) {
        error = apfs_worker_start(m);
        if (error == 0)
            error = leftovers_delete(m);
        if (error != 0)
            apfs_worker_stop(m);
    }
    if (error != 0) {
        lck_mtx_lock(m->core_lock);
        (void)volume_close(m);
        lck_mtx_unlock(m->core_lock);
        mounted_free(m);
        return error;
    }

    microtime(&now);
    m->mount_time = (uint32_t)now.tv_sec;
    vfs_setfsprivate(mp, m);
    vfs_setflags(mp, MNT_DOVOLFS | MNT_JOURNALED);
    vfs_setlocklocal(mp);
    vfs_setextendedsecurity(mp);
    st->f_fsid.val[0] = (int32_t)m->dev;
    st->f_fsid.val[1] = vfs_typenum(mp);
    st->f_bsize = m->block_size;
    st->f_iosize = APFS_IO_SIZE;
    return 0;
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
    const bool force = (flags & MNT_FORCE) != 0;
    const bool writing = m->writer != NULL;
    /* Of a volume that has stopped everybody was told, and it can only go. */
    const bool strict = writing && !force && !atomic_load(&m->stopped);
    int error;
    int rc;

    (void)context;
    if (writing) {
        error = apfs_sync_all(m);
        if (error != 0 && strict)
            return error; /* the files are there still, and what they hold */
        /* The worker has vnodes in use while it works. */
        apfs_worker_pause(m);
    }
    error = vflush(mp, NULLVP, force ? FORCECLOSE : 0);
    if (error == 0 && strict) {
        /* What came with the end of the last users is written too, or the caller hears of it. So
         * it is with the checkpoint that the volume is left with. */
        apfs_removed_reap(m);
        error = apfs_sync_volume(m);
        if (error == 0)
            error = apfs_commit_last(m);
    }
    if (error != 0) {
        if (writing)
            apfs_worker_resume(m);
        return error;
    }
    if (writing)
        apfs_worker_stop(m);
    apfs_removed_reap(m);
    lck_mtx_lock(m->core_lock);
    rc = volume_close(m);
    lck_mtx_unlock(m->core_lock);
    if (rc != APFS_ERR_OK && !atomic_load(&m->stopped))
        printf("apfs: %s: the last checkpoint was not written (%d)\n", vfs_statfs(mp)->f_mntonname,
               rc);
    vfs_setfsprivate(mp, NULL);
    mounted_free(m);
    return 0;
}

static int apfs_vfs_root(mount_t mp, vnode_t *vpp, vfs_context_t context)
{
    (void)context;
    return apfs_node_get(apfs_mounted_of(mp), APFS_ROOT_INODE, vpp);
}

static int apfs_vfs_vget(mount_t mp, ino64_t ino, vnode_t *vpp, vfs_context_t context)
{
    (void)context;
    return apfs_node_by_number(apfs_mounted_of(mp), ino, vpp);
}

/* Of what macOS says (probes M.3), that which is true here. */
static void capabilities(const struct apfs_mounted *m, vol_capabilities_attr_t *c)
{
    const uint32_t format =
        VOL_CAP_FMT_PERSISTENTOBJECTIDS | VOL_CAP_FMT_SYMBOLICLINKS | VOL_CAP_FMT_HARDLINKS |
        VOL_CAP_FMT_JOURNAL | VOL_CAP_FMT_JOURNAL_ACTIVE | VOL_CAP_FMT_SPARSE_FILES |
        VOL_CAP_FMT_ZERO_RUNS | VOL_CAP_FMT_CASE_PRESERVING | VOL_CAP_FMT_FAST_STATFS |
        VOL_CAP_FMT_2TB_FILESIZE | VOL_CAP_FMT_HIDDEN_FILES | VOL_CAP_FMT_PATH_FROM_ID |
        VOL_CAP_FMT_DECMPFS_COMPRESSION | VOL_CAP_FMT_64BIT_OBJECT_IDS |
        VOL_CAP_FMT_WRITE_GENERATION_COUNT | VOL_CAP_FMT_SHARED_SPACE;
    const uint32_t interfaces = VOL_CAP_INT_ATTRLIST | VOL_CAP_INT_ALLOCATE |
                                VOL_CAP_INT_VOL_RENAME | VOL_CAP_INT_ADVLOCK | VOL_CAP_INT_FLOCK |
                                VOL_CAP_INT_EXTENDED_SECURITY | VOL_CAP_INT_EXTENDED_ATTR |
                                VOL_CAP_INT_RENAME_SWAP | VOL_CAP_INT_RENAME_EXCL |
                                VOL_CAP_INT_PUNCHHOLE | VOL_CAP_INT_BARRIERFSYNC;

    memset(c, 0, sizeof(*c));
    c->capabilities[VOL_CAPABILITIES_FORMAT] =
        format | ((m->volume.incompat_flags & APFS_INCOMPAT_CASE_INSENSITIVE) != 0
                      ? 0
                      : VOL_CAP_FMT_CASE_SENSITIVE);
    c->capabilities[VOL_CAPABILITIES_INTERFACES] = interfaces;
    /* Every bit the kernel defines is answered, set or not. */
    c->valid[VOL_CAPABILITIES_FORMAT] = 0x07ffffffu;
    c->valid[VOL_CAPABILITIES_INTERFACES] = 0x01ffffffu;
}

static int apfs_vfs_getattr(mount_t mp, struct vfs_attr *a, vfs_context_t context)
{
    struct apfs_mounted *m = apfs_mounted_of(mp);
    const struct apfs_volume_info *v = &m->volume.info;
    struct apfs_space space;
    uint64_t files;
    uint64_t spare;

    (void)context;
    lck_mtx_lock(m->core_lock);
    /* The volumes of a container share its space, so its size is that of each of them. */
    space.blocks = m->block_count;
    space.free = m->free_blocks;
    space.used = v->alloc_count;
    if (m->writer != NULL && apfs_volume_space(&m->volume, &space) != APFS_ERR_OK) {
        lck_mtx_unlock(m->core_lock);
        return EIO;
    }
    files = v->files + v->symlinks + v->others;
    spare = space.free * APFS_INODES_PER_FREE_BLOCK;
    VFSATTR_RETURN(a, f_objcount, files + v->directories);
    VFSATTR_RETURN(a, f_filecount, files);
    VFSATTR_RETURN(a, f_dircount, v->directories);
    VFSATTR_RETURN(a, f_maxobjcount, files + v->directories + spare);
    VFSATTR_RETURN(a, f_bsize, m->block_size);
    VFSATTR_RETURN(a, f_iosize, APFS_IO_SIZE);
    VFSATTR_RETURN(a, f_blocks, space.blocks);
    VFSATTR_RETURN(a, f_bfree, space.free);
    VFSATTR_RETURN(a, f_bavail, space.free);
    VFSATTR_RETURN(a, f_bused, space.used);
    VFSATTR_RETURN(a, f_files, files + v->directories + spare);
    VFSATTR_RETURN(a, f_ffree, spare);
    VFSATTR_RETURN(a, f_quota, v->quota_count);
    VFSATTR_RETURN(a, f_reserved, v->reserve_count);
    VFSATTR_RETURN(a, f_fssubtype,
                   (m->volume.incompat_flags & APFS_INCOMPAT_CASE_INSENSITIVE) != 0);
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
    lck_mtx_unlock(m->core_lock);
    return 0;
}

static int apfs_vfs_setattr(mount_t mp, struct vfs_attr *a, vfs_context_t context)
{
    struct apfs_mounted *m = apfs_mounted_of(mp);
    int error;
    int rc;

    (void)context;
    if (!VFSATTR_IS_ACTIVE(a, f_vol_name))
        return 0;
    if (a->f_vol_name[0] == 0)
        return EINVAL;
    error = apfs_change_begin(m);
    if (error != 0)
        return error;
    do
        rc = apfs_volume_set_name(&m->volume, a->f_vol_name, apfs_now());
    while (apfs_change_again(m, &rc));
    error = apfs_change_end(m, rc);
    if (error == 0)
        VFSATTR_SET_SUPPORTED(a, f_vol_name);
    return error;
}

static int apfs_vfs_sync(mount_t mp, int wait, vfs_context_t context)
{
    struct apfs_mounted *m = apfs_mounted_of(mp);
    /* Of a volume that has stopped everybody was told. The VFS asks before an unmount and does not
     * go on after an error, and such a volume can only go. */
    const bool stopped = atomic_load(&m->stopped);
    const int error = apfs_sync_all(m);

    (void)wait;
    (void)context;
    return stopped ? 0 : error;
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
    .vfs_setattr = apfs_vfs_setattr,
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
