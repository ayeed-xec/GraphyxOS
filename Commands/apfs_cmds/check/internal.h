/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef APFS_CHECK_INTERNAL_H
#define APFS_CHECK_INTERNAL_H

#include <apfs/apfs.h>
#include <apfs/spaceman.h>
#include <setjmp.h>
#include <stdarg.h>
#include <stddef.h>

#include "check.h"

#define NX(field) offsetof(struct apfs_nx_superblock, field)
#define FS(field) offsetof(struct apfs_apfs_superblock, field)
#define OM(field) offsetof(struct apfs_omap_phys, field)

/* More of the same helps nobody: a tree that is all garbage has a line for each of its nodes. */
#define MAX_LINES 200u

struct mapping {
    uint64_t oid;
    uint64_t xid;
    uint64_t paddr;
    uint32_t size;
    uint32_t flags;
    int used;
};

struct mappings {
    struct mapping *m;
    size_t n;
    size_t cap;
};

/* An object in the checkpoint's data area. */
struct ephemeral {
    uint64_t oid;
    uint64_t paddr;
    uint64_t fs_oid;
    uint32_t type;
    uint32_t subtype;
    uint32_t size;
    int used;
};

/* One bit for each block, in pieces that exist once a bit in them is set. */
struct bitmap {
    uint8_t **piece;
    uint64_t pieces;
};

/* What Apple's summary of the space counts apart. */
struct usage {
    uint64_t container;
    uint64_t spaceman;
    uint64_t omap;
    uint64_t files_tree;
    uint64_t extents_tree;
    uint64_t volume;
    uint64_t data;
    uint64_t *now; /* where check_claim counts */
};

struct check {
    struct apfs_host *host;
    const struct apfs_check_options *options;
    struct apfs_check_result *result;
    jmp_buf stop; /* no memory */
    uint32_t bs;
    uint64_t blocks;
    uint64_t xid;
    uint8_t *nx; /* the superblock of the checkpoint */
    struct ephemeral *eph;
    size_t eph_n;
    size_t eph_cap;
    struct bitmap used; /* blocks that something refers to */
    struct apfs_sm_geom geom;
    uint64_t pool_base;
    uint64_t pool_blocks;
    struct bitmap pool_used;
    struct usage usage;
    uint32_t lines;
    int quiet; /* a checkpoint is being tried: count, and keep the messages down to one */
    int unavailable;
    int encrypted; /* there is a volume that is */
    int locked;    /* and it should have been checked whole */
};

void *check_alloc(struct check *c, size_t size);
/* A larger array when it is full. */
void *check_grow(struct check *c, void *array, size_t n, size_t *cap, size_t size);

/* The messages of Apple's tool; message.c has them. */
enum check_message {
    SAY_CONTAINER_SUPERBLOCK,
    SAY_CHECKPOINT,
    SAY_SPACEMAN,
    SAY_QUEUES,
    SAY_OMAP,
    SAY_KEYS,
    SAY_VOLUME,
    SAY_VOLUME_SUPERBLOCK,
    SAY_VOLUME_MADE_BY,
    SAY_SNAPSHOT_TREE,
    SAY_SNAPSHOTS,
    SAY_FILES,
    SAY_EXTENTS,
    SAY_VOLUME_SPACE,
    SAY_VOLUME_OK,
    SAY_SPACE,
    SAY_CONTAINER_OK,
    SAY_BAD_CONTAINER_SUPERBLOCK,
    SAY_BAD_CHECKPOINT,
    SAY_BAD_SPACEMAN,
    SAY_BAD_OMAP,
    SAY_BAD_SNAPSHOT_TREE,
    SAY_BAD_FILES,
    SAY_BAD_EXTENTS,
    SAY_BAD_SPACE,
    SAY_VOLUME_CORRUPT,
    SAY_VOLUME_REPAIR,
    SAY_REPAIRS,
    SAY_VOLUME_INCOMPLETE,
    SAY_CONTAINER_INCOMPLETE,
    SAY_QUICK_CLEAN,
    SAY_QUICK_DIRTY,
    SAY_LOST, /* ours */
};

/* Up to three arguments, as many as the message has places for. */
void check_say(struct check *c, enum check_message message, ...);
__attribute__((format(printf, 2, 3))) void check_warning(struct check *c, const char *format, ...);
__attribute__((format(printf, 2, 3))) void check_error(struct check *c, const char *format, ...);
/* Damage to a volume that a repair would put right without a loss. */
__attribute__((format(printf, 2, 3))) void check_repairable(struct check *c, const char *format,
                                                            ...);
/* Damage in a checkpoint that is passed over. Apple's tool calls it an error, and can exit 0. */
__attribute__((format(printf, 2, 3))) void check_spoiled(struct check *c, const char *format, ...);
/* A line of the space summary. */
__attribute__((format(printf, 2, 3))) void check_line(struct check *c, const char *format, ...);

int bitmap_get(const struct bitmap *b, uint64_t at);
void bitmap_free(struct bitmap *b);
/* Notes that something refers to the blocks; they are in the container and have no other use. */
int check_claim(struct check *c, const char *what, uint64_t paddr, uint64_t count);
int check_claim_pool(struct check *c, const char *what, uint64_t paddr, uint64_t count);

/*
 * Reads an object of size bytes, whole blocks, and holds it to its checksum, identifier, type and
 * an xid that the checkpoint can know. storage is one of the APFS_OBJ_ storage types.
 */
int check_object(struct check *c, const char *what, uint64_t paddr, uint32_t size, uint64_t oid,
                 uint32_t storage, uint32_t type, uint32_t subtype, uint8_t *into);

/* ---- trees ---- */

struct check_tree {
    const char *what;
    uint32_t storage;
    uint32_t subtype;
    uint32_t key; /* of fixed-size records, else 0 */
    uint32_t val;
    int claim; /* its nodes are blocks of the volume or container that nothing else claims */
    /* Where a node is. NULL when its identifier is its address. */
    int (*find)(struct check *c, void *arg, uint64_t oid, uint64_t *paddr);
    int (*compare)(const uint8_t *a, uint32_t a_len, const uint8_t *b, uint32_t b_len);
    /* A record, in key order; it says itself what is wrong with it. val is NULL for a ghost. */
    void (*record)(struct check *c, void *arg, const uint8_t *key, uint32_t key_len,
                   const uint8_t *val, uint32_t val_len);
    void *arg;
    uint64_t nodes;
    uint64_t records;
    /* The key before this one. */
    uint8_t last[4096];
    uint32_t last_len;
    uint32_t longest_key;
    uint32_t longest_val;
};

/* Walks the tree. Returns 0 when a node of it could not be used, after saying so. */
int check_tree(struct check *c, struct check_tree *t, uint64_t root_oid);

/* ---- object maps ---- */

/* Reads the map at paddr with its tree, and claims the blocks of the map, not those it maps. */
int check_omap(struct check *c, const char *what, uint64_t paddr, struct mappings *all,
               uint32_t *snapshots);
/* The newest mapping of an object that a transaction up to xid sees. */
struct mapping *check_mapping(const struct mappings *all, uint64_t oid, uint64_t xid);

/* Checks one volume, the superblock of which has been read. */
void check_volume(struct check *c, const uint8_t *sb, uint32_t number);

#endif
