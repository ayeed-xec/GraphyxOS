/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * What the file system keeps and VFS never sees: how much of the volume is used, the contents of
 * a file that the page cache has let go of, and the entries of a directory. Nothing here locks,
 * and nothing here knows a vnode, so Tests/host/tmpfs_core runs this code as it is.
 */

#ifndef TMPFS_CORE_H
#define TMPFS_CORE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

#ifdef KERNEL
#include <libkern/libkern.h>
#include <sys/errno.h>
#include <sys/time.h>
#else
#include <errno.h>
#include <string.h>
#include <time.h>
#endif

#include <libkern/tree.h>

/* ---- Space ---- */

/*
 * The limits of a volume. Everything a caller can make more of is charged, and not contents alone:
 * empty files, long names and attributes take memory of the kernel too.
 */
struct tmpfs_space {
    uint64_t page_size;
    uint64_t max_bytes;
    uint64_t max_nodes;
    _Atomic uint64_t bytes;
    _Atomic uint64_t nodes;
};

/* Both answer false, and charge nothing, when the limit would be passed. */
bool tmpfs_space_take(struct tmpfs_space *space, uint64_t bytes);
bool tmpfs_space_take_node(struct tmpfs_space *space);
void tmpfs_space_give(struct tmpfs_space *space, uint64_t bytes);
void tmpfs_space_give_node(struct tmpfs_space *space);

/* ---- Contents ---- */

#define TMPFS_CHUNK_PAGES 64u

/*
 * A run of 64 pages of a file. A reserved page is charged to the volume; a stored page has its
 * contents in memory. A page that is reserved and not stored is still in the page cache alone.
 */
struct tmpfs_chunk {
    RB_ENTRY(tmpfs_chunk) link;
    uint64_t index;
    uint64_t reserved;
    uint64_t stored;
    uint8_t *memory; /* pageable, and NULL until a page is stored */
};

RB_HEAD(tmpfs_chunks, tmpfs_chunk);

struct tmpfs_store {
    struct tmpfs_chunks chunks;
    struct tmpfs_space *space;
    uint64_t pages; /* reserved */
};

void tmpfs_store_init(struct tmpfs_store *store, struct tmpfs_space *space);
/*
 * Charges the pages of a range, and says how much of the range, from its start, is charged now.
 * That is less than was asked for when the volume is full.
 */
uint64_t tmpfs_store_reserve(struct tmpfs_store *store, uint64_t offset, uint64_t length);
/* The end of the last page that is charged. */
uint64_t tmpfs_store_end(struct tmpfs_store *store);
/* Whether a page of the range is stored; if none is, the range reads as zeros. */
bool tmpfs_store_holds(struct tmpfs_store *store, uint64_t offset, uint64_t length);
/* Holes, and pages that were never stored, read as zeros. */
void tmpfs_store_read(struct tmpfs_store *store, uint64_t offset, void *into, size_t length);
/*
 * Stores a range. The page cache hands over what a caller has already written, so this charges the
 * pages even past the limit: the alternative is to lose them. ENOMEM is its only error.
 */
int tmpfs_store_write(struct tmpfs_store *store, uint64_t offset, const void *from, size_t length);
/* Gives up what is past the size, and zeros the rest of its last page. */
void tmpfs_store_truncate(struct tmpfs_store *store, uint64_t size);
/* Gives up the pages that lie whole in the range. */
void tmpfs_store_punch(struct tmpfs_store *store, uint64_t offset, uint64_t length);
/* The next offset at or after this one in a hole, or in data; the size if there is none. */
uint64_t tmpfs_store_seek(struct tmpfs_store *store, uint64_t offset, uint64_t size, bool hole);

/* ---- Directories ---- */

struct tmpfs_node;
struct tmpfs_directory;

struct tmpfs_entry {
    RB_ENTRY(tmpfs_entry) by_name;
    RB_ENTRY(tmpfs_entry) by_cookie;
    uint64_t hash;
    /* Its place in the order of the directory, which it keeps while others come and go. */
    uint64_t cookie;
    struct tmpfs_node *node;
    struct tmpfs_node *parent;
    struct tmpfs_entry *next; /* the next name of the same node */
    struct timespec added;
    uint32_t length;
    char *name; /* with a NUL */
};

RB_HEAD(tmpfs_names, tmpfs_entry);
RB_HEAD(tmpfs_cookies, tmpfs_entry);

struct tmpfs_directory {
    struct tmpfs_names names;
    struct tmpfs_cookies cookies;
    uint64_t next_cookie;
    uint64_t count;
};

/* How a volume takes two names for the same one. */
struct tmpfs_naming {
    bool case_sensitive;
    uint64_t seed;
};

/* "." and ".." have the positions before this one. */
#define TMPFS_FIRST_COOKIE 2ull

void tmpfs_directory_init(struct tmpfs_directory *directory);
/* EILSEQ for a name that is not UTF-8. */
int tmpfs_name_hash(const struct tmpfs_naming *naming, const char *name, size_t length,
                    uint64_t *hash);
struct tmpfs_entry *tmpfs_directory_find(struct tmpfs_directory *directory,
                                         const struct tmpfs_naming *naming, uint64_t hash,
                                         const char *name, size_t length);
/* The entry has its hash and name, and no other entry has that name. */
void tmpfs_directory_insert(struct tmpfs_directory *directory, struct tmpfs_entry *entry);
void tmpfs_directory_remove(struct tmpfs_directory *directory, struct tmpfs_entry *entry);
/* The first entry at or after a position, or NULL. */
struct tmpfs_entry *tmpfs_directory_at(struct tmpfs_directory *directory, uint64_t cookie);
struct tmpfs_entry *tmpfs_directory_next(struct tmpfs_entry *entry);

/* An entry with a copy of the name, or NULL. The charge is taken here and given back there. */
struct tmpfs_entry *tmpfs_entry_new(struct tmpfs_space *space, const char *name, size_t length,
                                    uint64_t hash);
void tmpfs_entry_free(struct tmpfs_space *space, struct tmpfs_entry *entry);

/* ---- What the core asks of its host ---- */

struct tmpfs_chunk *tmpfs_host_chunk_new(void); /* zeroed */
void tmpfs_host_chunk_free(struct tmpfs_chunk *chunk);
struct tmpfs_entry *tmpfs_host_entry_new(void); /* zeroed */
void tmpfs_host_entry_free(struct tmpfs_entry *entry);
void *tmpfs_host_data_new(size_t size); /* zeroed, and without pointers in it */
void tmpfs_host_data_free(void *data, size_t size);
/* Memory the system may compress. Zeroed, and it takes none until it is touched. */
void *tmpfs_host_pageable_new(size_t size);
void tmpfs_host_pageable_free(void *memory, size_t size);

#endif
