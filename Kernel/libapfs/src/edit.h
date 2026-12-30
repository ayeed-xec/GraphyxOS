/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef APFS_EDIT_INTERNAL_H
#define APFS_EDIT_INTERNAL_H

/* What the files behind edit.h share. */

#include <apfs/apfs.h>
#include <apfs/edit.h>
#include <apfs/txn.h>

#include "mem.h"

#define ROOT_PARENT 1u
#define ROOT_INODE 2u
#define PRIVATE_INODE 3u

#define KIND(mode) ((uint32_t)(mode) >> 12)
#define KIND_FIFO 1u
#define KIND_DIRECTORY 4u
#define KIND_FILE 8u
#define KIND_SYMLINK 10u
#define KIND_SOCKET 12u

/* internal_flags of an inode */
#define INODE_DIR_STATS 0x2u
#define INODE_SECURITY 0x40u
#define INODE_TRUNCATING 0x80u
#define INODE_SPARSE 0x200u
#define INODE_FORK 0x4000u
#define INODE_NO_FORK 0x8000u
#define INODE_UNCOMPRESSED_SIZE 0x40000u
#define INODE_PREALLOCATED 0x8000000u /* probes K.4 */

#define UF_COMPRESSED 0x20u
#define UF_HIDDEN 0x8000u

/* extended fields: their types, and the flags that macOS gives them */
#define FIELD_SIBLING 1u
#define FIELD_NAME 4u
#define FIELD_DSTREAM 8u
#define FIELD_SPARSE 13u
#define FIELD_SIBLING_FLAGS 0x2u
#define FIELD_NAME_FLAGS 0x2u
#define FIELD_DSTREAM_FLAGS 0x20u
#define FIELD_SPARSE_FLAGS 0x28u

#define DSTREAM_BYTES 40u
#define DREC_FIXED 18u
#define INODE_FIXED ((uint32_t)sizeof(struct apfs_inode_val))
#define EXTENT_LENGTH 0x00ffffffffffffffull
#define EXTENT_NEW 1u /* the kind of an extent reference that is no change to a snapshot's */

#define I(field) offsetof(struct apfs_inode_val, field)
#define V(field) offsetof(struct apfs_apfs_superblock, field)

/* The longest records that are changed here. A key: a name of 255 characters of 3 bytes. */
#define KEY_BYTES 1040u
#define ENTRY_BYTES 512u
#define INODE_BYTES 2048u

struct key {
    uint32_t len;
    uint8_t b[KEY_BYTES];
};

/* A name in a directory. */
struct entry {
    struct key key;
    uint32_t len;
    uint8_t val[ENTRY_BYTES];
    uint64_t dir;
    uint64_t file;
    uint64_t sibling; /* 0 without one */
    uint32_t kind;
};

struct inode {
    uint64_t id;
    uint32_t len;
    uint8_t val[INODE_BYTES];
};

/* A data stream: the contents of a file, or of an attribute. */
struct stream {
    uint64_t id;
    uint64_t owner; /* of the extents that it gets */
    uint64_t size;
    uint64_t allocated;
    uint64_t sparse;
    uint64_t written;
    int exists; /* it has a record of its own already */
};

struct apfs_edit {
    struct apfs_container *c;
    struct apfs_volume *vol;
    struct apfs_edit *next;
    uint8_t *sb;
    struct apfs_txn_virtual nodes;
    struct apfs_btree extents; /* the extent-reference tree */
    uint64_t tree_nodes;       /* of the three trees, as alloc_count has them */
    uint64_t next_id;
    uint64_t reserved;
    uint64_t garbage; /* a hidden inode that an operation left to be deleted, or 0 */
    uint64_t time;    /* of the last change */
    int changed;      /* since the last commit */
    int touched;      /* since the volume was attached */
    int tails;        /* the caller clears what the last block of a file has behind the end */
    /* Room for an operation: one runs at a time, and the kernel's stack is small. */
    struct entry entry[3];
    struct inode inode[5];
    struct key key[2];
    struct key target; /* for the reading of records.c only, */
    struct key found;
    struct key inode_key; /* and for its inodes */
    uint8_t *val;         /* a node's size each */
    uint8_t *data;
};

#define MODE_KIND 0170000u
#define SYMLINK_NAME "com.apple.fs.symlink"
#define FORK_NAME "com.apple.ResourceFork"
#define COMPRESSION_NAME "com.apple.decmpfs"
#define XATTR_STREAM 0x1u
#define XATTR_EMBEDDED 0x2u
#define XATTR_FILE_SYSTEM 0x4u
#define XATTR_ORDINARY 0x10u /* with a stream; its meaning is unknown (probes H.2) */

/* What an operation can need at most. It is held against what is free before anything changes. */
struct need {
    uint32_t records;    /* that lie anywhere in the trees */
    uint32_t neighbours; /* that lie side by side */
    uint32_t runs;       /* of blocks that are freed, besides nodes */
    uint64_t blocks;     /* for contents */
    uint64_t reserved;   /* of them, set aside before */
    enum { NEED_REMOVE, NEED_CREATE, NEED_CONTENTS } kind;
};

/* ---- volume_txn.c ---- */

/* The volume's state for writing, or why there is none. */
int apfs_edit_of(const struct apfs_volume *vol, struct apfs_edit **e);
int apfs_edit_begin(struct apfs_edit *e, const struct need *need);
/* Ends an operation. An error stops the container. */
int apfs_edit_end(struct apfs_edit *e, int rc, uint64_t time);
struct apfs_txn *apfs_edit_txn(struct apfs_edit *e);
/* The most extents that one step frees. */
uint32_t apfs_edit_step(const struct apfs_edit *e);
uint64_t apfs_edit_new_id(struct apfs_edit *e);

/* ---- records.c ---- */

int apfs_record_order(const uint8_t *a, uint32_t a_len, const void *b, uint32_t b_len);
void apfs_key_make(struct key *k, uint64_t id, uint32_t type);
void apfs_key_make64(struct key *k, uint64_t id, uint32_t type, uint64_t second);
int apfs_key_xattr(struct key *k, uint64_t ino, const char *name, size_t len);

/* Reads the record with this key; APFS_ERR_OVERFLOW when it is longer than cap. */
int apfs_record_get(struct apfs_edit *e, struct apfs_btree *tree, const struct key *k, uint8_t *val,
                    uint32_t cap, uint32_t *len);
/* The last record that is not above the key, which becomes that record's. */
int apfs_record_before(struct apfs_edit *e, struct apfs_btree *tree, struct key *k, uint8_t *val,
                       uint32_t cap, uint32_t *len);
/* The first record that is not below the key, which becomes that record's. */
int apfs_record_after(struct apfs_edit *e, struct key *k, uint8_t *val, uint32_t cap,
                      uint32_t *len);
/* New, changed and removed records of the file-system tree. */
int apfs_record_add(struct apfs_edit *e, const struct key *k, const void *val, uint32_t len);
int apfs_record_set(struct apfs_edit *e, const struct key *k, const void *val, uint32_t len);
int apfs_record_remove(struct apfs_edit *e, const struct key *k);

/* Extended fields behind `base` bytes of a value of *len bytes. */
int apfs_fields_check(const uint8_t *val, uint32_t len, uint32_t base);
const uint8_t *apfs_field_get(const uint8_t *val, uint32_t len, uint32_t base, uint32_t type,
                              uint32_t *size);
int apfs_field_set(uint8_t *val, uint32_t *len, uint32_t cap, uint32_t base, uint32_t type,
                   uint32_t flags, const void *data, uint32_t size);
void apfs_field_remove(uint8_t *val, uint32_t *len, uint32_t base, uint32_t type);

int apfs_inode_load(struct apfs_edit *e, uint64_t id, struct inode *n);
int apfs_inode_add(struct apfs_edit *e, const struct inode *n);
int apfs_inode_store(struct apfs_edit *e, const struct inode *n);
int apfs_inode_remove(struct apfs_edit *e, const struct inode *n);
static inline uint32_t apfs_inode_kind(const struct inode *n)
{
    return KIND(apfs_le16(n->val + I(mode)));
}
static inline void apfs_inode_flag(struct inode *n, uint64_t set, uint64_t clear)
{
    apfs_put_le64(n->val + I(internal_flags),
                  (apfs_le64(n->val + I(internal_flags)) & ~clear) | set);
}
static inline void apfs_inode_changed(struct inode *n, uint64_t time)
{
    apfs_put_le32(n->val + I(write_generation_counter),
                  apfs_le32(n->val + I(write_generation_counter)) + 1u);
    apfs_put_le64(n->val + I(mod_time), time);
    apfs_put_le64(n->val + I(change_time), time);
}

/* ---- streams.c ---- */

int apfs_stream_of_inode(const struct inode *n, struct stream *s);
int apfs_stream_to_inode(struct inode *n, const struct stream *s);
int apfs_stream_of_xattr(const uint8_t *val, uint32_t len, struct stream *s);
void apfs_stream_to_xattr(uint8_t *val, const struct stream *s);
/* The record of a file's stream, which counts the inodes that use it: one. */
int apfs_stream_name(struct apfs_edit *e, struct stream *s);
int apfs_stream_unname(struct apfs_edit *e, struct stream *s);
/* The extent that holds an offset inside the allocated part. */
int apfs_stream_extent(struct apfs_edit *e, const struct stream *s, uint64_t offset,
                       struct apfs_extent *x);
/* Adds blocks, or a hole when paddr is 0, behind the last extent. */
int apfs_stream_append(struct apfs_edit *e, struct stream *s, uint64_t paddr, uint64_t length);
/* Allocates blocks for a part of a hole, or behind the last extent: as many of them as lie side by
 * side, but at least one. */
int apfs_stream_fill_hole(struct apfs_edit *e, struct stream *s, const struct apfs_extent *hole,
                          uint64_t offset, uint64_t length, struct apfs_extent *out);
int apfs_stream_grow(struct apfs_edit *e, struct stream *s, uint64_t length,
                     struct apfs_extent *out);
/* Adds all of the blocks. APFS_ERR_NOSPACE when that cannot be, and nothing has changed. */
int apfs_stream_grow_all(struct apfs_edit *e, struct stream *s, uint64_t length);
int apfs_stream_make_hole(struct apfs_edit *e, struct stream *s, const struct apfs_extent *x,
                          uint64_t offset, uint64_t length);
/* Removes up to *budget extents from the end, down to this many allocated bytes. */
int apfs_stream_cut(struct apfs_edit *e, struct stream *s, uint64_t to, uint32_t *budget);
/* The records from this key on that have its object and type, counted up to `most`. */
int apfs_record_count(struct apfs_edit *e, const struct key *from, uint32_t most, uint32_t *n);
int apfs_blocks_write(struct apfs_edit *e, uint64_t paddr, uint64_t skip, const uint8_t *buf,
                      size_t len, int fresh);
/* Writes a part of a stream without holes, which grows for it. APFS_ERR_NOSPACE as above. */
int apfs_stream_write(struct apfs_edit *e, struct stream *s, uint64_t offset, const uint8_t *buf,
                      size_t len);

/* ---- names.c ---- */

/* The most records that a name of an inode has. */
#define NAME_RECORDS 6u

/* Gives an inode that has lost its last name a place in the private directory. */
int apfs_hide(struct apfs_edit *e, struct inode *n, uint64_t time);
/* A new file without a name, for what waits to be used or to go. */
int apfs_hidden_file(struct apfs_edit *e, struct inode *n, uint64_t time);
/* Goes on with the hidden inode that an operation left. APFS_ERR_AGAIN as elsewhere. */
int apfs_edit_tidy(struct apfs_edit *e);

/* ---- xattrs.c ---- */

/* Removes what hangs on an inode, up to *budget pieces of it. All is gone when *budget is not 0 at
 * the end. The inode has to be stored or removed then. */
int apfs_inode_strip(struct apfs_edit *e, struct inode *n, uint32_t *budget);
/* How many such pieces there are, counted up to `most`. */
int apfs_inode_weigh(struct apfs_edit *e, const struct inode *n, uint32_t most, uint32_t *pieces);
/* Gives the attributes that make a file a compressed one to another inode. */
int apfs_compression_move(struct apfs_edit *e, struct inode *from, uint64_t to);
int apfs_compression_header(struct apfs_edit *e, uint64_t ino, uint64_t *size);
/* The Finder information of a file that loses UF_HIDDEN does not say so any more either. Uses
 * key[1]; changes one record. */
int apfs_finder_info_show(struct apfs_edit *e, const struct inode *n);
/* An attribute that is a record of its own, not a stream. */
int apfs_xattr_add(struct apfs_edit *e, uint64_t ino, const char *name, uint32_t flags,
                   const void *value, size_t len);

#endif
