/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef APFS_SPACEMAN_H
#define APFS_SPACEMAN_H

#include <apfs/host.h>
#include <apfs/types.h>

/* The space manager's in-memory state: chunk bitmaps, the main and pool free
 * queues, the internal pool and the pool bitmap ring. Its on-disk form is
 * written by the checkpoint layer. */

struct apfs_spaceman;

#define APFS_SM_BLOCKS_PER_CHUNK 32768u
#define APFS_SM_CHUNKS_PER_CIB 126u
#define APFS_SM_CIBS_PER_CAB 507u
#define APFS_SM_POOL_BITMAP_SLOTS 16u
/* Transaction T releases main-queue entries freed in T - 33 or earlier. */
#define APFS_SM_AGE 33u
/* If the main queue holds more than 1/32 of the container blocks when a
 * transaction starts, whole xids are released until at most 1/64 is left. */
#define APFS_SM_TRIGGER_DIV 32u
#define APFS_SM_FLOOR_DIV 64u
/* A pool block freed in transaction F is reusable from F + 2. */
#define APFS_SM_POOL_HOLD 2u
#define APFS_SM_QUEUE_NODES_MAX 512u
#define APFS_SM_CLEAN_BITMAPS 256u

struct apfs_sm_geom {
    uint32_t block_size;
    uint64_t blocks;
    uint32_t blocks_per_chunk;
    uint32_t chunks_per_cib;
    uint32_t cibs_per_cab;
    uint64_t chunks;
    uint32_t cibs;
    uint32_t cabs;
    uint64_t pool_blocks;        /* 3 * (chunks + cibs + cabs) */
    uint32_t pool_bitmap_blocks; /* blocks of one pool bitmap */
    uint32_t pool_bitmap_slots;  /* 16 * pool_bitmap_blocks ring slots */
    uint32_t pool_node_limit;
    uint32_t main_node_limit;
    uint32_t sm_bytes; /* 4096, or 8192 when the addresses do not fit */
};

/* The container layout observed on macOS 26.3 (probes.md B.7). */
int apfs_sm_geometry(uint32_t block_size, uint64_t blocks, struct apfs_sm_geom *geom);

struct apfs_spaceman_options {
    /* Blocks [0, fixed_end) are block 0 and the checkpoint rings. Right after
     * them the pool bitmap ring and the internal pool are placed, then the
     * content blocks. */
    uint64_t fixed_end;
    /* Our own choice, because macOS does not publish its holdback: data
     * allocations fail with APFS_ERR_NOSPACE while fewer than this many
     * blocks are free, so a full volume can still delete and write metadata. */
    uint64_t reserve;
};

int apfs_spaceman_create(struct apfs_host *host, uint32_t block_size, uint64_t blocks,
                         const struct apfs_spaceman_options *options, struct apfs_spaceman **out);
void apfs_spaceman_destroy(struct apfs_spaceman *sm);

/* Starts a transaction. Main-queue entries that are due are released first, by
 * amount (whole oldest xids) and by age. The pool queue is left alone until a
 * pool allocation needs blocks. On an error nothing has changed. */
int apfs_spaceman_begin(struct apfs_spaceman *sm, uint64_t xid);
/* Takes back everything since begin: allocations, frees and releases. It reads
 * nothing and allocates nothing, so it cannot fail. */
void apfs_spaceman_abort(struct apfs_spaceman *sm);
/* Allocates count contiguous content blocks. data != 0 may not dip into the
 * reserve. Blocks in the main queue are not free until they are released. The
 * moving position comes first (probes.md B.4); past the end of the container it
 * moves to the longest hole of the chunk with the most free blocks. */
int apfs_spaceman_alloc(struct apfs_spaceman *sm, uint64_t count, int data, uint64_t *paddr);
/* Allocates up to `most` adjacent blocks for file content, for a caller that can do with less: at
 * `near` when blocks are free there and it is not 0, else a run of the full length, else the
 * longest hole of the chunk with the most free blocks. */
int apfs_spaceman_alloc_some(struct apfs_spaceman *sm, uint64_t most, uint64_t near,
                             uint64_t *paddr, uint64_t *count);
/* Gives back main-queue entries before they are due, the oldest first, until this many blocks are
 * free or none is left that may go. Those freed in the transaction before or in the open one
 * stay: the newest two checkpoints can refer to them (ADR-219). */
int apfs_spaceman_release(struct apfs_spaceman *sm, uint64_t blocks);
/* The runs that the open transaction has freed, and how many runs the main queue can hold in the
 * tree nodes that it may have. */
void apfs_spaceman_runs(const struct apfs_spaceman *sm, uint64_t *freed, uint64_t *limit);
/* Frees content blocks into the main queue under the open xid. Their bitmap
 * bits stay set until the xid is released. */
int apfs_spaceman_free(struct apfs_spaceman *sm, uint64_t paddr, uint64_t count);
/* 1 when every one of these content blocks was allocated by the open
 * transaction and not freed since, so no checkpoint refers to them. */
int apfs_spaceman_owned(const struct apfs_spaceman *sm, uint64_t paddr, uint64_t count);
/* Allocates and frees blocks of the internal pool: CIBs, CABs, chunk bitmaps.
 * pool_alloc releases the oldest pool-queue xid only when it cannot find a free
 * run, and never releases an xid freed in txn_xid - 1 or txn_xid. */
int apfs_spaceman_pool_alloc(struct apfs_spaceman *sm, uint32_t count, uint64_t *paddr);
int apfs_spaceman_pool_free(struct apfs_spaceman *sm, uint64_t paddr, uint32_t count);
/* Ends the transaction and takes the next pool bitmap ring blocks for it:
 * bitmap[0..geom.pool_bitmap_blocks-1] receives their block addresses. */
int apfs_spaceman_end(struct apfs_spaceman *sm, uint64_t *bitmap);

/* Writes the space manager's on-disk state at the end of transaction xid: new
 * copies of the chunk bitmaps that changed and of the CIBs and CABs above them,
 * from the internal pool, and the next pool bitmap ring block(s). Returns the
 * spaceman_phys object (g.sm_bytes, caller frees) to be placed in the
 * checkpoint's data area. A queue that would need more tree nodes than its node
 * limit gives its oldest xids back first. A queue that needs its first tree gets
 * the object id *next_oid, which then moves on. After an error the space manager
 * matches no checkpoint and can only be destroyed. */
int apfs_spaceman_finish(struct apfs_spaceman *sm, uint64_t xid, uint64_t *next_oid, uint8_t **obj,
                         uint32_t *bytes);
/* The blocks set aside for volumes, sm_fs_reserve_block_count, and how many of them their volumes
 * have in use, sm_fs_reserve_alloc_count. The next finish writes what was set. */
void apfs_spaceman_volume_reserve(const struct apfs_spaceman *sm, uint64_t *blocks, uint64_t *used);
void apfs_spaceman_set_volume_reserve(struct apfs_spaceman *sm, uint64_t blocks, uint64_t used);
/* The object id of a queue's tree in the last checkpoint, 0 when it has none. */
uint64_t apfs_spaceman_queue_oid(const struct apfs_spaceman *sm, int pool);
/* Restores a space manager from the spaceman_phys object read from a
 * checkpoint and the CIBs and CABs it names. A chunk bitmap is read when it is
 * first needed, and at most APFS_SM_CLEAN_BITMAPS unchanged ones stay in
 * memory. The space manager must have been created with the same options as the
 * container. */
int apfs_spaceman_load(struct apfs_spaceman *sm, const uint8_t *obj, uint32_t bytes);
/* Compares the queues read since load with the block counts of the spaceman_phys object. */
int apfs_spaceman_load_done(const struct apfs_spaceman *sm);
/* Adds one free-queue record, as read from a queue B-tree (key order), and
 * walks the queue's records. pool selects the pool queue (1) or main queue (0). */
int apfs_spaceman_queue_load(struct apfs_spaceman *sm, int pool, uint64_t xid, uint64_t paddr,
                             uint64_t count);
typedef int (*apfs_sm_run_cb)(void *arg, uint64_t xid, uint64_t paddr, uint64_t count);
int apfs_spaceman_queue_walk(const struct apfs_spaceman *sm, int pool, apfs_sm_run_cb cb,
                             void *arg);
int apfs_spaceman_queue_blocks(const struct apfs_spaceman *sm, int pool, uint64_t *blocks);
int apfs_spaceman_queue_records(const struct apfs_spaceman *sm, int pool, uint64_t *records);
/* The most tree nodes that a queue of this many records can need. */
uint32_t apfs_sm_queue_tree_nodes(uint32_t block_size, uint64_t records);

struct apfs_sm_counts {
    uint64_t blocks;
    uint64_t fixed_blocks;
    uint64_t content_start;
    uint64_t content_blocks;
    uint64_t content_allocated; /* bit set: live plus queued */
    uint64_t content_free;      /* zero bits, sm_free_count */
    uint64_t main_queue_blocks;
    uint64_t main_queue_xids;
    uint64_t oldest_main_xid; /* 0 when the main queue is empty */
    uint64_t pool_start;
    uint64_t pool_blocks;
    uint64_t pool_allocated; /* bit set: referenced plus queued */
    uint64_t pool_free;
    uint64_t pool_queue_blocks;
    uint64_t pool_queue_xids;
    uint64_t oldest_pool_xid;
    uint64_t pool_bitmap_start;
    uint64_t pool_bitmap_blocks;     /* blocks of one pool bitmap */
    uint64_t pool_bitmap_slots;      /* blocks in the ring: 16 * pool_bitmap_blocks */
    uint64_t pool_bitmap_first_slot; /* first ring block of the newest bitmap */
    uint64_t pool_bitmap_xid;        /* xid written in it */
    uint64_t reserve;
};

int apfs_spaceman_counts(const struct apfs_spaceman *sm, struct apfs_sm_counts *out);
/* 1 or 0, or an APFS_ERR_ code when the bitmap cannot be read. */
int apfs_spaceman_block_allocated(struct apfs_spaceman *sm, uint64_t paddr);
int apfs_spaceman_pool_block_allocated(const struct apfs_spaceman *sm, uint64_t paddr);
/* The bitmap of a chunk, 8 bits per byte, least significant bit first, 1 =
 * allocated. NULL when the chunk has never been used and is all free, or
 * cannot be read. It stays valid until the next call. */
const uint8_t *apfs_spaceman_chunk_bitmap(struct apfs_spaceman *sm, uint32_t chunk,
                                          uint32_t *bytes_out);
/* Checks the internal accounting against every chunk bitmap: APFS_ERR_OK,
 * APFS_ERR_CORRUPT, or the error of a bitmap that cannot be read. */
int apfs_spaceman_check(struct apfs_spaceman *sm);

#endif
