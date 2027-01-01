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
    int root_ephemeral;
    int fixed;
    apfs_btree_resolve resolve;
    void *resolve_ctx;
    uint64_t max_xid; /* the newest xid a node may have, 0 for any */
    int damaged;      /* an update failed halfway: only the open transaction's end helps */
    struct apfs_btree_cache *cache;
    uint64_t key_count;
    uint64_t node_count; /* what the tree says, and at most the blocks of its container */
    uint32_t longest_key;
    uint32_t longest_val;
};

/*
 * What a write operation may do to the store of its transaction. A physical node has its block
 * address as object id. The nodes of a virtual or ephemeral tree keep their object id when they
 * move, so that their parents stay as they are.
 */
struct apfs_btree_txn {
    uint64_t xid;
    void *ctx;
    /* Allocates one block for a node. For a virtual or ephemeral tree *oid is the object id the
       node keeps, or 0 for a node that needs a new one, which is returned there. */
    int (*alloc_node)(void *ctx, uint64_t *oid, uint64_t *paddr);
    /* Releases the block of a node: one that the tree no longer reaches, or one allocated by an
       update that failed. */
    void (*free_node)(void *ctx, uint64_t oid, uint64_t paddr);
    /* For virtual and ephemeral trees: node oid is now at new_paddr, or gone when that is 0. The
       store releases old_paddr, which is 0 for a new node, when nothing else needs it. */
    int (*map_node)(void *ctx, uint64_t oid, uint64_t old_paddr, uint64_t new_paddr);
    /* Whether this transaction allocated the block, so that a node can be written over in place.
       May be NULL. */
    int (*owns_node)(void *ctx, uint64_t paddr);
};

#define APFS_BTREE_INSERT_REPLACE 1u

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

/*
 * `blocks` is how many blocks the container has. A tree cannot have more nodes than that, and one
 * that says so is refused: a walk visits as many nodes as the tree says it has, and no more.
 */
int apfs_btree_open(struct apfs_host *host, uint32_t block_size, uint64_t blocks, uint64_t root_oid,
                    uint32_t subtype, struct apfs_btree *tree);
int apfs_btree_open_at(struct apfs_host *host, uint32_t block_size, uint64_t blocks,
                       uint64_t root_oid, uint64_t root_paddr, uint32_t subtype,
                       struct apfs_btree *tree);
/* Creates an empty tree (one root node, no records) in the transaction's
 * store. storage is APFS_OBJ_PHYSICAL, APFS_OBJ_VIRTUAL or APFS_OBJ_EPHEMERAL;
 * a physical tree takes its object id from the allocated block, the other two
 * keep root_oid. */
int apfs_btree_create(struct apfs_host *host, uint32_t block_size, uint32_t storage,
                      uint32_t subtype, uint32_t flags, uint32_t key_size, uint32_t val_size,
                      uint64_t root_oid, const struct apfs_btree_txn *txn, struct apfs_btree *tree);
int apfs_btree_find_le(const struct apfs_btree *tree, apfs_btree_cmp cmp, const void *target,
                       uint32_t target_len, struct apfs_btree_match *m);
int apfs_btree_walk_from(const struct apfs_btree *tree, apfs_btree_cmp cmp, const void *target,
                         uint32_t target_len, apfs_btree_walk_cb cb, void *arg);
int apfs_btree_walk(const struct apfs_btree *tree, apfs_btree_walk_cb cb, void *arg);
/* The records of one node of the tree, whose checksum was verified, when it is a leaf. For any node
 * it checks the header and where the records lie. */
int apfs_btree_node_walk(const struct apfs_btree *tree, const uint8_t *node, uint64_t oid,
                         apfs_btree_walk_cb cb, void *arg);
int apfs_btree_cache_init(struct apfs_btree *tree, uint32_t slots, uint64_t max_xid);
void apfs_btree_cache_free(struct apfs_btree *tree);
/* Copy-on-write updates. A ghost record (value of length 0 with no bytes) is written when val is
   NULL and the tree allows ghosts. insert with APFS_BTREE_INSERT_REPLACE overwrites the value of
   an existing key; without it a duplicate key fails with APFS_ERR_KEYORDER. An error leaves the
   tree unchanged, except when the store fails after the first node was replaced: then the tree is
   marked damaged, refuses further updates, and the transaction has to be aborted. */
int apfs_btree_insert(struct apfs_btree *tree, const struct apfs_btree_txn *txn, apfs_btree_cmp cmp,
                      const void *key, uint32_t key_len, const void *val, uint32_t val_len,
                      uint32_t flags);
int apfs_btree_delete(struct apfs_btree *tree, const struct apfs_btree_txn *txn, apfs_btree_cmp cmp,
                      const void *key, uint32_t key_len);

/* Builds a tree of fixed-size records from start to end, in packed nodes. next puts the records in
   key order in key and val, and sets *ghost for one without a value. */
typedef int (*apfs_btree_next)(void *arg, uint8_t *key, uint8_t *val, int *ghost);
int apfs_btree_build(struct apfs_host *host, uint32_t block_size, uint32_t storage,
                     uint32_t subtype, uint32_t flags, uint32_t key_size, uint32_t val_size,
                     uint64_t root_oid, const struct apfs_btree_txn *txn, uint64_t records,
                     apfs_btree_next next, void *arg, struct apfs_btree *tree);

#endif
