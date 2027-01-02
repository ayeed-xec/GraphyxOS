/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef APFS_EDIT_H
#define APFS_EDIT_H

#include <apfs/apfs.h>
#include <apfs/fs.h>
#include <apfs/host.h>
#include <apfs/nx.h>
#include <apfs/types.h>

/*
 * A container that is open for writing, and the operations that change its volumes.
 *
 * All operations go into one open transaction. An operation first looks, and refuses what cannot
 * be done; nothing has changed then. After that it is done whole. So after a power cut an
 * operation is there or it is not, and so are all the ones before it. An error of the device or of
 * the memory in the middle of the changes stops the container (ADR-218): apfs_container_error
 * tells it from then on, every change is refused with that error, reading goes on, and the disk
 * has the last checkpoint.
 *
 * APFS_ERR_AGAIN says that a commit has to come first, for space or because the transaction is
 * large. The caller commits, which it may only do when no contents are on their way to new blocks
 * (section 7 of the design), and calls again with the same arguments. An operation that works in
 * steps goes on where it was.
 *
 * The calls on one container, reading of its volumes included, are serialised by the caller.
 */

struct apfs_container;

struct apfs_open_options {
    uint32_t cache_blocks; /* of the metadata cache, at least APFS_CACHE_BLOCKS_MIN */
    uint64_t before;       /* see apfs_writer_open_before */
    const char *name;      /* of the program, for the volumes' list of who changed them */
    /* The caller has the contents of files in a cache of its own. Before a file grows it clears
     * there what the last block has behind the end, and apfs_volume_truncate leaves it alone. */
    int clears_tails;
};

int apfs_container_open(struct apfs_host *device, const struct apfs_open_options *options,
                        struct apfs_container **out);
/* What was not committed is lost. The volumes have to be detached before. */
void apfs_container_close(struct apfs_container *c);
const struct apfs_nx *apfs_container_nx(const struct apfs_container *c);
int apfs_container_error(const struct apfs_container *c);
/* Writes a checkpoint, or nothing when there is nothing new. */
int apfs_container_commit(struct apfs_container *c);
/* The device's own cache, for contents that went to blocks which a checkpoint has already. After an
 * error nobody knows what the device has lost, so it stops the container as a failed commit does.
 */
int apfs_container_barrier(struct apfs_container *c);
/* Whether something waits for a commit, and whether so much that it should come soon. */
int apfs_container_changed(const struct apfs_container *c);
int apfs_container_due(const struct apfs_container *c);
/* Whether any volume has blocks promised (apfs_volume_reserve). */
int apfs_container_promises(const struct apfs_container *c);

/* Opens a volume for reading and writing. APFS_ERR_UNSUPPORTED: there is something in it that the
 * operations would not carry on correctly (snapshots, clones, encryption, a seal, statistics of
 * directories, or a feature that is not known here); it can still be opened for reading. */
int apfs_volume_attach(struct apfs_container *c, uint64_t fs_oid, struct apfs_volume *vol);
/* What an unmount leaves on the disk: commits, notes the time of the unmount when the volume was
 * changed since the last time, and brings block 0 up to date. The volume stays attached, so that
 * whoever hears of an error here still has it. */
int apfs_volume_rest(struct apfs_volume *vol, uint64_t time);
/* The same, and then the volume is closed, even when that failed. */
int apfs_volume_detach(struct apfs_volume *vol, uint64_t time);
/* The new name of the volume: up to 255 bytes of UTF-8. */
int apfs_volume_set_name(struct apfs_volume *vol, const char *name, uint64_t time);

/* Reads every node of a volume's trees, in the order of the disk, and says what kinds of records
 * are there. macOS does it at each mount (probes D.2). */
struct apfs_volume_survey {
    uint64_t nodes;
    uint64_t clones;      /* streams or extents that are used more than once */
    uint64_t others;      /* records that the operations of this file do not know */
    uint64_t interrupted; /* files whose truncation did not come to its end */
};
int apfs_volume_survey(const struct apfs_volume *vol, struct apfs_volume_survey *out);

struct apfs_space {
    uint64_t blocks; /* the size of the volume as programs are told */
    uint64_t free;   /* what contents can still take */
    uint64_t used;   /* by this volume */
};
int apfs_volume_space(const struct apfs_volume *vol, struct apfs_space *out);
/*
 * Sets blocks aside for contents that are written later. Never APFS_ERR_AGAIN. What is promised
 * here can be allocated whatever comes between, however many pieces it is in, so it is also held
 * against what the trees can need for it. That is more than they will need: APFS_ERR_NOSPACE is
 * the last word only when nothing is promised (apfs_container_promises), and else once the
 * promises are kept.
 */
int apfs_volume_reserve(struct apfs_volume *vol, uint64_t blocks);
void apfs_volume_unreserve(struct apfs_volume *vol, uint64_t blocks);

/* ---- names ---- */

struct apfs_new_file {
    uint16_t mode; /* with the type: a file, directory, symbolic link, fifo or socket */
    uint32_t owner;
    uint32_t group;
    uint32_t bsd_flags;
    uint64_t time;
    const void *target; /* of a symbolic link */
    size_t target_len;
};
int apfs_volume_make(struct apfs_volume *vol, uint64_t dir, const void *name, size_t name_len,
                     const struct apfs_new_file *file, uint64_t *ino);
int apfs_volume_link(struct apfs_volume *vol, uint64_t ino, uint64_t dir, const void *name,
                     size_t name_len, uint64_t time);

/* Removing a name. An inode that loses its last one stays, hidden, until apfs_volume_reap when
 * `keep` is set. Otherwise it goes at once, or is left hidden when it is too large for that: then
 * *left is its number, else 0. APFS_ERR_ISDIR and APFS_ERR_NOTDIR tell the wrong kind. */
int apfs_volume_unlink(struct apfs_volume *vol, uint64_t dir, const void *name, size_t name_len,
                       int keep, uint64_t time, uint64_t *left);
int apfs_volume_rmdir(struct apfs_volume *vol, uint64_t dir, const void *name, size_t name_len,
                      int keep, uint64_t time, uint64_t *left);

#define APFS_RENAME_SWAP 1u
#define APFS_RENAME_EXCL 2u
/* `keep`, `left`: for the file that had the new name. */
int apfs_volume_rename(struct apfs_volume *vol, uint64_t from_dir, const void *from,
                       size_t from_len, uint64_t to_dir, const void *to, size_t to_len,
                       uint32_t flags, int keep, uint64_t time, uint64_t *left);

/* Deletes a hidden inode for good, in steps. */
int apfs_volume_reap(struct apfs_volume *vol, uint64_t ino);
/* Deletes what an operation on attributes or a compressed file left, in steps. The next such
 * operation does it otherwise. */
int apfs_volume_tidy(struct apfs_volume *vol);
/* The first hidden inode with a number above `after`: what a crash left. APFS_ERR_NOTFOUND at the
 * end. */
int apfs_volume_next_hidden(const struct apfs_volume *vol, uint64_t after, uint64_t *ino);
/* Ends the truncations that a crash interrupted. */
int apfs_volume_finish_truncations(struct apfs_volume *vol);

/* ---- attributes ---- */

#define APFS_SET_MODE 0x1u
#define APFS_SET_OWNER 0x2u
#define APFS_SET_GROUP 0x4u
#define APFS_SET_FLAGS 0x8u
#define APFS_SET_CREATE_TIME 0x10u
#define APFS_SET_MOD_TIME 0x20u
#define APFS_SET_CHANGE_TIME 0x40u
#define APFS_SET_ACCESS_TIME 0x80u
#define APFS_SET_WRITTEN 0x100u /* the contents changed: the generation goes up */
struct apfs_file_change {
    uint32_t set;
    uint16_t mode; /* the permissions; the type stays */
    uint32_t owner;
    uint32_t group;
    uint32_t bsd_flags;
    uint64_t create_time;
    uint64_t mod_time;
    uint64_t change_time;
    uint64_t access_time;
};
int apfs_volume_setattr(struct apfs_volume *vol, uint64_t ino,
                        const struct apfs_file_change *change);

#define APFS_XATTR_CREATE 1u
#define APFS_XATTR_REPLACE 2u
#define APFS_XATTR_BYTES_MAX (128u << 20)
int apfs_volume_setxattr(struct apfs_volume *vol, uint64_t ino, const char *name, size_t name_len,
                         const void *value, size_t len, uint32_t flags, uint64_t time);
/* Writes a part of the resource fork, which grows for it. The part begins in the fork or at its
 * end (APFS_ERR_RANGE): whoever wants it further on writes what lies between. */
int apfs_volume_write_fork(struct apfs_volume *vol, uint64_t ino, uint64_t offset, const void *buf,
                           size_t len, uint64_t time);
int apfs_volume_removexattr(struct apfs_volume *vol, uint64_t ino, const char *name,
                            size_t name_len, uint64_t time);

/* ---- contents ---- */

/*
 * The blocks for a write to offset, up to length bytes; both are whole blocks. Blocks that the
 * file has are given as they are, holes are filled, and the file is extended, with a hole before
 * the offset if need be. *out starts at the offset and can be shorter than asked for. *fresh says
 * that the blocks are new: the caller writes every one of them, before the next commit. With
 * `reserved` set the new blocks were set aside by apfs_volume_reserve and are taken off there.
 * The file grows to `size` as far as *out reaches, in the same operation. With 0 its size stays,
 * and apfs_volume_extend can follow when the contents are written. A caller that goes past the
 * end, and leaves blocks out that were allocated beforehand, makes a hole of them first with
 * apfs_volume_truncate; apfs_volume_extent at the end of the file tells whether there are any.
 */
int apfs_volume_allocate(struct apfs_volume *vol, uint64_t ino, uint64_t offset, uint64_t length,
                         uint64_t size, int reserved, struct apfs_extent *out, int *fresh);
/* The size becomes at least this. The blocks for it have to be there. */
int apfs_volume_extend(struct apfs_volume *vol, uint64_t ino, uint64_t size);
/* Sets the size. Longer: with a hole, also in place of blocks that were behind the end. What
 * the last block has behind the end is cleared when the file grows, not when it shrinks. */
int apfs_volume_truncate(struct apfs_volume *vol, uint64_t ino, uint64_t size, uint64_t time);
/* Makes a hole of whole blocks. */
int apfs_volume_punch(struct apfs_volume *vol, uint64_t ino, uint64_t offset, uint64_t length);
/* Adds blocks behind the last one, all or none. They are not cleared. */
int apfs_volume_preallocate(struct apfs_volume *vol, uint64_t ino, uint64_t length, int persist);
/* Writes to a file through the operations above, for a caller without a cache of its own for
 * contents. On APFS_ERR_AGAIN *done tells how much is written already. */
int apfs_volume_write(struct apfs_volume *vol, uint64_t ino, uint64_t offset, const void *buf,
                      size_t len, uint64_t time, size_t *done);

/* Turns a compressed file into a plain one, step by step. The caller sets the state to zero and
 * gives it back with each call, until one succeeds and leaves `hidden` 0. A call does a few MiB at
 * most. The file changes in the last step only. */
struct apfs_expansion {
    uint64_t hidden; /* the inode that collects the contents */
    uint64_t done;
};
int apfs_volume_expand(struct apfs_volume *vol, uint64_t ino, struct apfs_expansion *state,
                       uint64_t time);

#endif
