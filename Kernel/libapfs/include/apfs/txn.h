/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef APFS_TXN_H
#define APFS_TXN_H

#include <apfs/host.h>
#include <apfs/omap.h>
#include <apfs/spaceman.h>
#include <apfs/types.h>

/*
 * Container transaction writer. A writer opens the newest checkpoint of a
 * writable container and keeps the container state in memory: the space
 * manager, the object map and the superblock of the newest checkpoint.
 *
 * A transaction starts from the committed state; blocks allocated in it are
 * written to the host at once, and commit writes the next checkpoint (data
 * ring, free-queue trees, spaceman object, object map, descriptor map and
 * superblock, in that order, with a barrier between them). Ephemeral objects
 * of the previous checkpoint that the writer does not itself regenerate, such
 * as the reaper, are copied forward with the new transaction id.
 *
 * A commit never reuses data ring blocks that the previous checkpoint refers
 * to; it fails with APFS_ERR_NOSPACE when the ring cannot hold it. A failed
 * commit leaves the committed state on disk untouched but the writer must be
 * closed and reopened before it is used again, because the space manager may
 * already have rotated its pool bitmap ring.
 */

struct apfs_writer;
struct apfs_txn;

struct apfs_writer_stats {
    uint64_t xid;          /* xid of the newest checkpoint */
    uint64_t next_xid;     /* xid the next transaction will use */
    uint64_t omap_oid;     /* block address of the container object map */
    uint64_t spaceman_oid; /* checkpoint oid of the spaceman object (1024) */
    uint64_t free_blocks;  /* free content blocks */
    uint32_t desc_next;    /* next free block index in the descriptor ring */
    uint32_t data_next;    /* next data ring block index */
    uint32_t checkpoints;  /* checkpoints committed by this writer */
};

int apfs_writer_open(struct apfs_host *host, struct apfs_writer **out);
void apfs_writer_close(struct apfs_writer *w);
int apfs_writer_stats(const struct apfs_writer *w, struct apfs_writer_stats *out);
struct apfs_spaceman *apfs_writer_spaceman(struct apfs_writer *w);
struct apfs_omap *apfs_writer_omap(struct apfs_writer *w);

struct apfs_txn *apfs_txn_begin(struct apfs_writer *w);
/* Allocates one content block (metadata). */
int apfs_txn_alloc(struct apfs_txn *t, uint64_t *paddr);
/* Queues one content block in the main free queue under this transaction. */
int apfs_txn_free(struct apfs_txn *t, uint64_t paddr);
/* Writes one block of block_size bytes to an allocated content block. */
int apfs_txn_write(struct apfs_txn *t, uint64_t paddr, const void *buf);
/* Maps virtual oid to paddr (size bytes) at this transaction's xid. */
int apfs_txn_set_mapping(struct apfs_txn *t, uint64_t oid, uint32_t size, uint64_t paddr);
/* Allocates a block, writes data to it and maps oid to it. */
int apfs_txn_set_object(struct apfs_txn *t, uint64_t oid, uint32_t size, const void *data,
                        uint64_t *paddr_out);
int apfs_txn_commit(struct apfs_txn *t);
/* Discards the transaction's in-memory state; the writer must be closed. */
void apfs_txn_abort(struct apfs_txn *t);

#endif
