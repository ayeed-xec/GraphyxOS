/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* Mounting a volume, and what statfs(2) and getattrlist(2) say about it. */

#include <sys/param.h>

#include <sys/attr.h>
#include <sys/errno.h>
#include <sys/random.h>
#include <sys/stat.h>
#include <sys/systm.h>
#include <sys/time.h>

#include <IOKit/IOLib.h>

#include <tmpfs/tmpfs_mount.h>

#include "tmpfs_vfs.h"

#define BYTES_PER_NODE 4096ull
/* A volume has to hold its root and a file or two. */
#define LEAST_BYTES 65536ull
#define LEAST_NODES 2ull

static int arguments_read(user_addr_t data, vfs_context_t context, struct tmpfs_mount_args *args)
{
    int error;

    error = copyin(data, args, sizeof(*args));
    if (error != 0)
        return error;
    if (args->version != TMPFS_MOUNT_VERSION || (args->flags & ~TMPFS_MOUNT_CASE_SENSITIVE) != 0)
        return EINVAL;
    /* A volume takes memory from everybody. */
    if (!vfs_context_issuser(context))
        return EPERM;
    if (args->max_bytes == 0)
        args->max_bytes = max_mem / 2;
    args->max_bytes = MIN(args->max_bytes, (uint64_t)INT64_MAX) & ~PAGE_MASK_64;
    if (args->max_nodes == 0)
        args->max_nodes = MAX(args->max_bytes / BYTES_PER_NODE, LEAST_NODES);
    if (args->max_bytes < LEAST_BYTES || args->max_nodes < LEAST_NODES)
        return EINVAL;
    return 0;
}

/* The root takes the place of a directory, and looks like it: /tmp stays open to everybody. */
static int root_make(struct tmpfs_volume *v, vfs_context_t context)
{
    vnode_t covered = vfs_vnodecovered(v->mp);
    struct tmpfs_node *root;
    struct vnode_attr va;
    int error;

    if (covered == NULLVP)
        return EINVAL;
    VATTR_INIT(&va);
    VATTR_WANTED(&va, va_mode);
    VATTR_WANTED(&va, va_uid);
    VATTR_WANTED(&va, va_gid);
    error = vnode_getattr(covered, &va, context);
    vnode_put(covered);
    if (error != 0)
        return error;
    error = tmpfs_node_new(v, VDIR, &root);
    if (error != 0)
        return error;
    root->mode = va.va_mode & ALLPERMS;
    root->owner = va.va_uid;
    root->group = va.va_gid;
    root->links = 1;
    v->root = root;
    return 0;
}

/* Every node goes, whatever still names it: no vnode is left. */
static void nodes_free(struct tmpfs_volume *v)
{
    struct tmpfs_node *node;

    if (v->root == NULL)
        return;
    /* A directory without entries is let go by its own name; so from the leaves up, in turns. */
    node = v->root;
    for (;;) {
        struct tmpfs_entry *entry = tmpfs_directory_at(&node->directory, 0);
        struct tmpfs_node *child;

        if (entry == NULL) {
            struct tmpfs_node *parent;

            if (node == v->root)
                break;
            /* Its own entry is the first of its directory. */
            parent = node->entry->parent;
            entry = node->entry;
            tmpfs_directory_remove(&parent->directory, entry);
            tmpfs_entry_free(&v->space, entry);
            tmpfs_node_release(node);
            tmpfs_node_release(parent);
            node = parent;
            continue;
        }
        child = entry->node;
        if (child->type == VDIR) {
            node = child;
            continue;
        }
        tmpfs_directory_remove(&node->directory, entry);
        tmpfs_entry_free(&v->space, entry);
        tmpfs_node_release(child);
        tmpfs_node_release(node);
    }
    tmpfs_node_release(v->root);
    v->root = NULL;
}

static void volume_free(struct tmpfs_volume *v)
{
    nodes_free(v);
    if (atomic_load(&v->space.nodes) != 0 || atomic_load(&v->space.bytes) != 0)
        printf("tmpfs: %llu nodes and %llu bytes are left over\n", atomic_load(&v->space.nodes),
               atomic_load(&v->space.bytes));
    if (v->nodes_lock != NULL)
        lck_mtx_free(v->nodes_lock, tmpfs_lock_group);
    if (v->rename_lock != NULL)
        lck_mtx_free(v->rename_lock, tmpfs_lock_group);
    IOFreeType(v, struct tmpfs_volume);
}

static int tmpfs_vfs_mount(mount_t mp, vnode_t device, user_addr_t data, vfs_context_t context)
{
    struct vfsstatfs *st = vfs_statfs(mp);
    struct tmpfs_mount_args args;
    struct tmpfs_volume *v;
    int error;

    (void)device;
    /* What the kernel keeps of a mount can change, and that is no business of the volume. */
    if (vfs_isupdate(mp))
        return 0;
    error = arguments_read(data, context, &args);
    if (error != 0)
        return error;

    v = IOMallocType(struct tmpfs_volume);
    v->mp = mp;
    v->space.page_size = PAGE_SIZE;
    v->space.max_bytes = args.max_bytes;
    v->space.max_nodes = args.max_nodes;
    v->naming.case_sensitive = (args.flags & TMPFS_MOUNT_CASE_SENSITIVE) != 0;
    /* So that nobody can choose names that all have one hash. */
    read_random(&v->naming.seed, sizeof(v->naming.seed));
    v->next_ino = TMPFS_ROOT_INODE;
    v->rename_lock = lck_mtx_alloc_init(tmpfs_lock_group, LCK_ATTR_NULL);
    v->nodes_lock = lck_mtx_alloc_init(tmpfs_lock_group, LCK_ATTR_NULL);
    nanotime(&v->created);
    error = root_make(v, context);
    if (error != 0) {
        volume_free(v);
        return error;
    }

    vfs_setfsprivate(mp, v);
    vfs_getnewfsid(mp);
    v->dev = st->f_fsid.val[0];
    vfs_setlocklocal(mp);
    vfs_setextendedsecurity(mp);
    st->f_bsize = PAGE_SIZE;
    st->f_iosize = TMPFS_IO_SIZE;
    strlcpy(st->f_mntfromname, "tmpfs", sizeof(st->f_mntfromname));
    return 0;
}

static int tmpfs_vfs_start(mount_t mp, int flags, vfs_context_t context)
{
    (void)mp;
    (void)flags;
    (void)context;
    return 0;
}

static int tmpfs_vfs_unmount(mount_t mp, int flags, vfs_context_t context)
{
    struct tmpfs_volume *v = tmpfs_volume_of(mp);
    int error;

    (void)context;
    error = vflush(mp, NULLVP, (flags & MNT_FORCE) != 0 ? FORCECLOSE : 0);
    if (error != 0)
        return error;
    vfs_setfsprivate(mp, NULL);
    volume_free(v);
    return 0;
}

static int tmpfs_vfs_root(mount_t mp, vnode_t *vpp, vfs_context_t context)
{
    (void)context;
    return tmpfs_node_vnode(tmpfs_volume_of(mp)->root, vpp);
}

static int tmpfs_vfs_vget(mount_t mp, ino64_t ino, vnode_t *vpp, vfs_context_t context)
{
    struct tmpfs_node *node = tmpfs_node_by_number(tmpfs_volume_of(mp), ino);
    int error;

    (void)context;
    if (node == NULL)
        return ENOENT;
    error = node->links == 0 ? ENOENT : tmpfs_node_vnode(node, vpp);
    /* A path is built from the names of vnodes, so this one needs its own. */
    if (error == 0) {
        char *name = IOMallocZeroData(TMPFS_NAME_BYTES + 1);

        if (name != NULL) {
            lck_mtx_lock(node->leaf);
            if (node->entry != NULL)
                strlcpy(name, node->entry->name, TMPFS_NAME_BYTES + 1);
            lck_mtx_unlock(node->leaf);
            if (name[0] != 0)
                vnode_update_identity(*vpp, NULLVP, name, (int)strlen(name), 0, VNODE_UPDATE_NAME);
            IOFreeData(name, TMPFS_NAME_BYTES + 1);
        }
    }
    tmpfs_node_release(node);
    return error;
}

static void capabilities(const struct tmpfs_volume *v, vol_capabilities_attr_t *c)
{
    memset(c, 0, sizeof(*c));
    c->capabilities[VOL_CAPABILITIES_FORMAT] =
        VOL_CAP_FMT_SYMBOLICLINKS | VOL_CAP_FMT_HARDLINKS | VOL_CAP_FMT_SPARSE_FILES |
        VOL_CAP_FMT_CASE_PRESERVING | VOL_CAP_FMT_FAST_STATFS | VOL_CAP_FMT_2TB_FILESIZE |
        VOL_CAP_FMT_HIDDEN_FILES | VOL_CAP_FMT_PATH_FROM_ID | VOL_CAP_FMT_64BIT_OBJECT_IDS |
        (v->naming.case_sensitive ? VOL_CAP_FMT_CASE_SENSITIVE : 0);
    c->capabilities[VOL_CAPABILITIES_INTERFACES] =
        VOL_CAP_INT_ATTRLIST | VOL_CAP_INT_ALLOCATE | VOL_CAP_INT_ADVLOCK | VOL_CAP_INT_FLOCK |
        VOL_CAP_INT_EXTENDED_SECURITY | VOL_CAP_INT_EXTENDED_ATTR | VOL_CAP_INT_RENAME_SWAP |
        VOL_CAP_INT_RENAME_EXCL;
    /* Every bit the kernel defines is answered, set or not. */
    c->valid[VOL_CAPABILITIES_FORMAT] = 0x07ffffffu;
    c->valid[VOL_CAPABILITIES_INTERFACES] = 0x01ff7fffu;
}

static int tmpfs_vfs_getattr(mount_t mp, struct vfs_attr *a, vfs_context_t context)
{
    struct tmpfs_volume *v = tmpfs_volume_of(mp);
    const uint64_t bytes = atomic_load(&v->space.bytes);
    const uint64_t nodes = atomic_load(&v->space.nodes);
    const uint64_t directories = atomic_load(&v->directories);
    const uint64_t total = v->space.max_bytes / PAGE_SIZE;
    const uint64_t used = MIN(howmany(bytes, (uint64_t)PAGE_SIZE), total);

    (void)context;
    VFSATTR_RETURN(a, f_objcount, nodes);
    VFSATTR_RETURN(a, f_filecount, nodes - MIN(nodes, directories));
    VFSATTR_RETURN(a, f_dircount, directories);
    VFSATTR_RETURN(a, f_maxobjcount, v->space.max_nodes);
    VFSATTR_RETURN(a, f_bsize, PAGE_SIZE);
    VFSATTR_RETURN(a, f_iosize, TMPFS_IO_SIZE);
    VFSATTR_RETURN(a, f_blocks, total);
    VFSATTR_RETURN(a, f_bfree, total - used);
    VFSATTR_RETURN(a, f_bavail, total - used);
    VFSATTR_RETURN(a, f_bused, used);
    VFSATTR_RETURN(a, f_files, v->space.max_nodes);
    VFSATTR_RETURN(a, f_ffree, v->space.max_nodes - MIN(nodes, v->space.max_nodes));
    a->f_fsid = vfs_statfs(mp)->f_fsid;
    VFSATTR_SET_SUPPORTED(a, f_fsid);
    if (VFSATTR_IS_ACTIVE(a, f_capabilities)) {
        capabilities(v, &a->f_capabilities);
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
    VFSATTR_RETURN(a, f_create_time, v->created);
    if (VFSATTR_IS_ACTIVE(a, f_vol_name)) {
        strlcpy(a->f_vol_name, "tmpfs", MAXPATHLEN);
        VFSATTR_SET_SUPPORTED(a, f_vol_name);
    }
    return 0;
}

/* Memory is as far as anything here goes. */
static int tmpfs_vfs_sync(mount_t mp, int wait, vfs_context_t context)
{
    (void)mp;
    (void)wait;
    (void)context;
    return 0;
}

static int tmpfs_vfs_init(struct vfsconf *conf)
{
    (void)conf;
    return 0;
}

static struct vfsops tmpfs_vfsops = {
    .vfs_mount = tmpfs_vfs_mount,
    .vfs_start = tmpfs_vfs_start,
    .vfs_unmount = tmpfs_vfs_unmount,
    .vfs_root = tmpfs_vfs_root,
    .vfs_getattr = tmpfs_vfs_getattr,
    .vfs_sync = tmpfs_vfs_sync,
    .vfs_vget = tmpfs_vfs_vget,
    .vfs_init = tmpfs_vfs_init,
};

static struct vnodeopv_desc *tmpfs_vnodeop_descs[] = {
    &tmpfs_vnodeop_opv_desc,
    &tmpfs_specop_opv_desc,
    &tmpfs_fifoop_opv_desc,
    NULL,
};

/* The volume is local and has no device, so mount(2) is not to look for the path of one. */
struct vfs_fsentry tmpfs_fsentry = {
    .vfe_vfsops = &tmpfs_vfsops,
    .vfe_vopcnt = 3,
    .vfe_opvdescs = tmpfs_vnodeop_descs,
    .vfe_fsname = "tmpfs",
    .vfe_flags = VFS_TBLTHREADSAFE | VFS_TBLNOTYPENUM | VFS_TBLLOCALVOL | VFS_TBLGENERICMNTARGS |
                 VFS_TBL64BITREADY | VFS_TBLREADDIR_EXTENDED | VFS_TBLNATIVEXATTR |
                 VFS_TBLVNOP_PAGEINV2,
};
