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

struct apfs_volume_info {
    uint64_t fs_flags;
    uint64_t incompatible_features;
    uint64_t alloc_count;
    uint64_t reserve_count;
    uint64_t quota_count;
    uint64_t files;
    uint64_t directories;
    uint64_t symlinks;
    uint64_t others;
    uint64_t formatted_time;
    uint64_t modified_time;
    uint16_t role;
    unsigned char uuid[16];
    char name[256];
};

struct apfs_edit;

struct apfs_volume {
    struct apfs_host *host;
    struct apfs_host *contents; /* for what files hold: the host, or the device behind a cache */
    struct apfs_edit *edit;     /* what makes the volume writable (edit.h), or NULL */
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
    struct apfs_volume_info info;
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
    uint64_t next; /* in a directory being read, the position after the entry */
    uint64_t link; /* of a name that was looked up: its number among the names of a file with
                      several, or 0 */
};

/* One of the names of a file that has, or had, several. */
struct apfs_link {
    uint64_t id; /* from the numbers that inodes have too, so it is not that of any file */
    uint64_t parent_id;
    size_t name_len;
};

/* in internal_flags */
#define APFS_INODE_HAS_FINDER_INFO 0x100u

struct apfs_file_info {
    uint64_t size;
    uint64_t allocated;
    uint64_t parent_id;
    uint64_t private_id;
    uint64_t create_time;
    uint64_t mod_time;
    uint64_t change_time;
    uint64_t access_time;
    uint64_t internal_flags;
    uint32_t links; /* the hard links of a file, the entries of a directory */
    uint32_t generation;
    uint32_t bsd_flags;
    uint32_t owner;
    uint32_t group;
    uint32_t rdev;
    uint16_t mode;
};

/* A run of a file, in bytes. A run without storage has no address and reads as zeros. */
struct apfs_extent {
    uint64_t offset;
    uint64_t length;
    uint64_t paddr;
};

/* A callback ends its walk with a non-zero value; a negative one is the error of the call. */
typedef int (*apfs_xattr_cb)(const char *name, uint32_t name_len, void *arg);
typedef int (*apfs_dir_entry_cb)(const uint8_t *name, uint32_t name_len,
                                 const struct apfs_drec *drec, void *arg);

int apfs_volume_open(struct apfs_host *host, const struct apfs_nx *nx, uint64_t fs_oid,
                     struct apfs_volume *vol);
/* These blocks get other contents: nothing of the old ones is read from memory again. */
void apfs_volume_forget(const struct apfs_volume *vol, uint64_t paddr, uint64_t count);
/* An inode, or an attribute of it, has changed. */
void apfs_volume_changed(const struct apfs_volume *vol, uint64_t ino);
/* The volume is now read as this transaction leaves it. */
void apfs_volume_advance(struct apfs_volume *vol, uint64_t xid);
int apfs_volume_walk(const struct apfs_volume *vol,
                     int (*cb)(const struct apfs_volume_entry *e, void *arg), void *arg);
int apfs_volume_lookup(const struct apfs_volume *vol, uint64_t dir_id, const uint8_t *name,
                       size_t name_len, struct apfs_drec *out);
/* The same, and the name as the directory stores it, without a NUL. */
#define APFS_NAME_BYTES 1024u
int apfs_volume_lookup_name(const struct apfs_volume *vol, uint64_t dir_id, const uint8_t *name,
                            size_t name_len, struct apfs_drec *out, uint8_t *stored,
                            size_t stored_cap);
/* The name an inode carries: that of its first link. */
int apfs_volume_name(const struct apfs_volume *vol, uint64_t ino, uint8_t *name, size_t cap,
                     size_t *len);
/* The file that a link's number belongs to. */
int apfs_volume_link_file(const struct apfs_volume *vol, uint64_t link, uint64_t *ino);
/* The link of a file with the lowest number that is not below one, and its name without a NUL. */
int apfs_volume_link_from(const struct apfs_volume *vol, uint64_t ino, uint64_t from,
                          struct apfs_link *out, uint8_t *name, size_t cap);
int apfs_volume_listdir(const struct apfs_volume *vol, uint64_t dir_id, apfs_dir_entry_cb cb,
                        void *arg);
/*
 * Reads a directory from a position: 0 is the start, and the call leaves the position of the first
 * entry the callback did not take. A caller at the end may pass APFS_READDIR_END.
 */
#define APFS_READDIR_END UINT64_MAX
int apfs_volume_readdir(const struct apfs_volume *vol, uint64_t dir_id, uint64_t *position,
                        apfs_dir_entry_cb cb, void *arg);
/* The run of a data stream that holds an offset; past the last extent it is one long hole. */
int apfs_volume_extent(const struct apfs_volume *vol, uint64_t stream_id, uint64_t offset,
                       struct apfs_extent *out);
int apfs_volume_listxattr(const struct apfs_volume *vol, uint64_t ino, apfs_xattr_cb cb, void *arg);
int apfs_volume_stat(const struct apfs_volume *vol, uint64_t ino, struct apfs_file_info *out);
int apfs_volume_read(const struct apfs_volume *vol, uint64_t file_id, uint64_t offset, void *buf,
                     size_t len, size_t *out_len);
void apfs_volume_close(struct apfs_volume *vol);
int apfs_volume_getxattr(const struct apfs_volume *vol, uint64_t ino, const char *name,
                         size_t name_len, void *buf, size_t cap, size_t *len);
/* Reads part of an attribute; size is that of the whole one. */
int apfs_volume_readxattr(const struct apfs_volume *vol, uint64_t ino, const char *name,
                          size_t name_len, uint64_t offset, void *buf, size_t cap, size_t *len,
                          uint64_t *size);

#endif
