/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef APFS_FS_H
#define APFS_FS_H

#include <apfs/btree.h>
#include <apfs/host.h>
#include <apfs/nx.h>
#include <apfs/omap.h>
#include <apfs/types.h>

#define APFS_NODE_CACHE_SLOTS 32u
#define APFS_DATA_CACHE_SLOTS 256u
#define APFS_CHUNK_CACHE_SLOTS 32u
#define APFS_INODE_CACHE_SLOTS 64u

struct apfs_chunk_cache;
struct apfs_block_cache;
struct apfs_inode_cache;

struct apfs_volume {
    struct apfs_host *host;
    uint32_t block_size;
    uint64_t block_count;
    uint64_t xid;
    uint64_t fs_oid;
    uint64_t omap_oid;
    uint64_t root_tree_oid;
    uint32_t incompat_flags;
    struct apfs_omap omap;
    struct apfs_btree tree;
    struct apfs_chunk_cache *chunks;
    struct apfs_block_cache *blocks;
    struct apfs_inode_cache *inodes;
};

struct apfs_volume_entry {
    uint64_t obj_id;
    uint32_t type;
    const uint8_t *key;
    uint32_t key_len;
    const uint8_t *val;
    uint32_t val_len;
};

struct apfs_drec {
    uint64_t file_id;
    uint64_t date_added;
    uint16_t flags;
    uint32_t name_hash;
    uint32_t name_len;
};

struct apfs_file_info {
    uint64_t size;
    uint64_t parent_id;
    uint64_t private_id;
    uint32_t bsd_flags;
    uint16_t mode;
};

typedef int (*apfs_dir_entry_cb)(const uint8_t *name, uint32_t name_len,
                                 const struct apfs_drec *drec, void *arg);

int apfs_volume_open(struct apfs_host *host, const struct apfs_nx *nx, uint64_t fs_oid,
                     struct apfs_volume *vol);
int apfs_volume_walk(const struct apfs_volume *vol,
                     int (*cb)(const struct apfs_volume_entry *e, void *arg), void *arg);
int apfs_volume_lookup(const struct apfs_volume *vol, uint64_t dir_id, const uint8_t *name,
                       size_t name_len, struct apfs_drec *out);
int apfs_volume_listdir(const struct apfs_volume *vol, uint64_t dir_id, apfs_dir_entry_cb cb,
                        void *arg);
int apfs_volume_stat(const struct apfs_volume *vol, uint64_t ino, struct apfs_file_info *out);
int apfs_volume_read(const struct apfs_volume *vol, uint64_t file_id, uint64_t offset, void *buf,
                     size_t len, size_t *out_len);
void apfs_volume_close(struct apfs_volume *vol);
int apfs_volume_getxattr(const struct apfs_volume *vol, uint64_t ino, const char *name,
                         size_t name_len, void *buf, size_t cap, size_t *len);

#endif
