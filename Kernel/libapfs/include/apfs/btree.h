/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef APFS_BTREE_H
#define APFS_BTREE_H

#include <apfs/host.h>
#include <apfs/types.h>

struct apfs_btree;
struct apfs_btree_cache;

typedef int (*apfs_btree_resolve)(const struct apfs_btree *tree, uint64_t oid, uint64_t *paddr);

struct apfs_btree {
    struct apfs_host *host;
    uint32_t block_size;
    uint32_t node_size;
    uint32_t key_size;
    uint32_t val_size;
    uint32_t flags;
    uint32_t subtype;
    uint64_t root_oid;
    uint64_t root_paddr;
    uint16_t root_level;
    int root_virtual;
    int fixed;
    apfs_btree_resolve resolve;
    struct apfs_btree_cache *cache;
};

struct apfs_btree_entry {
    const uint8_t *key;
    uint32_t key_len;
    const uint8_t *val;
    uint32_t val_len;
};

struct apfs_btree_match {
    uint8_t *key;
    uint32_t key_cap;
    uint32_t key_len;
    uint8_t *val;
    uint32_t val_cap;
    uint32_t val_len;
};

typedef int (*apfs_btree_cmp)(const uint8_t *entry_key, uint32_t entry_len, const void *target,
                              uint32_t target_len);
typedef int (*apfs_btree_walk_cb)(const struct apfs_btree_entry *e, void *arg);

int apfs_btree_open(struct apfs_host *host, uint32_t block_size, uint64_t root_oid,
                    uint32_t subtype, struct apfs_btree *tree);
int apfs_btree_open_at(struct apfs_host *host, uint32_t block_size, uint64_t root_oid,
                       uint64_t root_paddr, uint32_t subtype, struct apfs_btree *tree);
int apfs_btree_find_le(const struct apfs_btree *tree, apfs_btree_cmp cmp, const void *target,
                       uint32_t target_len, struct apfs_btree_match *m);
int apfs_btree_walk_from(const struct apfs_btree *tree, apfs_btree_cmp cmp, const void *target,
                         uint32_t target_len, apfs_btree_walk_cb cb, void *arg);
int apfs_btree_walk(const struct apfs_btree *tree, apfs_btree_walk_cb cb, void *arg);
int apfs_btree_cache_init(struct apfs_btree *tree, uint32_t slots, uint64_t max_xid);
void apfs_btree_cache_free(struct apfs_btree *tree);

#endif
