/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef APFS_TXN_H
#define APFS_TXN_H

#include <apfs/host.h>
#include <apfs/omap.h>
#include <apfs/spaceman.h>
#include <apfs/types.h>

/*
 * Container transaction writer. A writer opens the newest checkpoint of a container and keeps its
 * state in memory: the space manager, the object map and the superblock. Writers of different
 * containers share nothing; the calls on one writer are serialised by the caller.
 *
 * A transaction starts from the committed state. The blocks it allocates are free in the last
 * checkpoint, so they are written at once, and no block of the last checkpoint is written over.
 * Commit writes the next checkpoint: the ephemeral objects (those that the writer does not know,
 * such as the reaper, are copied with the new transaction id), the object map, the space manager
 * and the checkpoint map; a barrier; the superblock; a barrier. A commit that finds the data ring
 * too short fails with APFS_ERR_NOSPACE.
 *
 * The first transaction after an open clears the superblocks in the ring that are newer than the
 * checkpoint, such as one that a power cut tore, and always issues a barrier before a block is
 * used again (ADR-215). If that fails, the writer stops as after a failed commit.
 *
 * An error in a transaction leaves the last checkpoint intact. What failed is remembered, and the
 * commit reports it (apfs_txn_error tells beforehand). Abort takes the transaction back and the
 * writer goes on. A failed commit stops the writer for good (ADR-212): it has to be closed, and
 * the container opened again.
 *
 * Open refuses, with APFS_ERR_UNSUPPORTED, a container with something in it that a commit would
 * not carry on correctly: unknown read-only-compatible features, a second device, a shrink in
 * progress, a reaper with work left, or a checkpoint reached by passing over more than one other,
 * whether what was wrong with those was their superblock or what it needs.
 */

struct apfs_writer;
struct apfs_txn;

struct apfs_writer_stats {
    uint64_t xid;          /* xid of the newest checkpoint */
    uint64_t next_xid;     /* xid the next transaction will use */
    uint64_t next_oid;     /* object id the next new object gets */
    uint64_t omap_oid;     /* block address of the container object map */
    uint64_t spaceman_oid; /* checkpoint oid of the spaceman object (1024) */
    uint64_t free_blocks;  /* free content blocks */
    uint32_t desc_next;    /* next free block index in the descriptor ring */
    uint32_t data_next;    /* next data ring block index */
    uint32_t checkpoints;  /* checkpoints committed by this writer */
};

int apfs_writer_open(struct apfs_host *host, struct apfs_writer **out);
/* The same from a checkpoint older than this transaction, 0 for the newest: see
 * apfs_nx_open_before. The rule of one step back holds. */
int apfs_writer_open_before(struct apfs_host *host, uint64_t before, struct apfs_writer **out);
/* Aborts the open transaction, if there is one. */
void apfs_writer_close(struct apfs_writer *w);
int apfs_writer_stats(const struct apfs_writer *w, struct apfs_writer_stats *out);
/* The newest checkpoint: this writer's own after its first commit. */
const struct apfs_nx *apfs_writer_nx(const struct apfs_writer *w);
struct apfs_spaceman *apfs_writer_spaceman(struct apfs_writer *w);
struct apfs_omap *apfs_writer_omap(struct apfs_writer *w);

/* One transaction is open at a time. After a failed commit this returns that commit's error. */
int apfs_txn_begin(struct apfs_writer *w, struct apfs_txn **out);
int apfs_txn_commit(struct apfs_txn *t);
/* Ends the transaction as if it had never begun. Structures of the caller, such as the object map
 * of a volume, are the caller's to restore. */
void apfs_txn_abort(struct apfs_txn *t);
uint64_t apfs_txn_xid(const struct apfs_txn *t);
struct apfs_host *apfs_txn_host(struct apfs_txn *t);
/* The first error that makes this transaction fail to commit, or APFS_ERR_OK. */
int apfs_txn_error(const struct apfs_txn *t);

/* Allocates count adjacent blocks: for file content when data is set, else for metadata. */
int apfs_txn_alloc(struct apfs_txn *t, uint64_t count, int data, uint64_t *paddr);
/* The same for file content, up to `most` blocks: see apfs_spaceman_alloc_some. */
int apfs_txn_alloc_some(struct apfs_txn *t, uint64_t most, uint64_t near, uint64_t *paddr,
                        uint64_t *count);
/* Frees blocks when the transaction commits. They stay as they are for the checkpoints before. */
int apfs_txn_free(struct apfs_txn *t, uint64_t paddr, uint64_t count);
/* Writes blocks that this transaction allocated; any other address is refused. */
int apfs_txn_write(struct apfs_txn *t, uint64_t paddr, uint32_t count, const void *buf);
/* A new object id, never used in this container. */
int apfs_txn_new_oid(struct apfs_txn *t, uint64_t *oid);
/* Maps a virtual object of the container to size bytes, whole blocks that this transaction
 * allocated. The bytes that it had before are freed. */
int apfs_txn_set_mapping(struct apfs_txn *t, uint64_t oid, uint32_t size, uint64_t paddr);
/* Allocates size bytes, which must be whole blocks, writes data there and maps oid to it. */
int apfs_txn_set_object(struct apfs_txn *t, uint64_t oid, uint32_t size, const void *data,
                        uint64_t *paddr_out);
/* Removes a virtual object of the container and frees its bytes. */
int apfs_txn_delete_object(struct apfs_txn *t, uint64_t oid);

/* Enters a volume, whose superblock is the virtual object oid, in the container superblock, and
 * sets blocks aside that no other volume may have; the volume itself takes some at once. *index is
 * the place that it got. Fails with APFS_ERR_OVERFLOW when every place is taken, and with
 * APFS_ERR_NOSPACE when the blocks that are free do not cover all that is set aside. */
int apfs_txn_add_volume(struct apfs_txn *t, uint64_t oid, uint64_t reserve, uint64_t takes,
                        uint32_t *index);

/* The store for the nodes of physical trees, such as those of object maps. Valid until the
 * transaction ends. */
const struct apfs_btree_txn *apfs_txn_physical(struct apfs_txn *t);

/* The store for the nodes of the virtual trees that one object map serves: a volume's. The tree
 * gets apfs_txn_virtual_resolve with the store as resolve_ctx. */
struct apfs_txn_virtual {
    struct apfs_btree_txn nodes;
    struct apfs_txn *txn;
    struct apfs_omap *omap;
};
int apfs_txn_virtual_init(struct apfs_txn_virtual *v, struct apfs_txn *t, struct apfs_omap *omap);
int apfs_txn_virtual_resolve(const struct apfs_btree *tree, uint64_t oid, uint64_t *paddr);

#endif
