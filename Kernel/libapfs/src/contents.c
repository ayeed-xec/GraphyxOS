/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* What files hold: sizes, blocks and holes; and the attributes that are fields of the inode. */

#include "edit.h"

#define PIECE_BYTES (1u << 20)
#define EXPAND_BYTES (1u << 16)           /* what one step decompresses: a chunk (probes I.3) */
#define EXPAND_STEPS 64u                  /* in one call, for others wait meanwhile */
#define EXTENT_MOST 0x00ffffffffff0000ull /* what the length of one can say */

static uint64_t up(const struct apfs_edit *e, uint64_t bytes)
{
    const uint64_t bs = e->vol->block_size;

    return (bytes + bs - 1u) / bs * bs;
}

static int is_compressed(const struct inode *n)
{
    return (apfs_le32(n->val + I(bsd_flags)) & UF_COMPRESSED) != 0;
}

/* A plain file. A compressed one is expanded before its contents change. */
static int file_load(struct apfs_edit *e, uint64_t ino, struct inode *n, struct stream *s)
{
    int rc = apfs_inode_load(e, ino, n);

    if (rc == APFS_ERR_OK && apfs_inode_kind(n) != KIND_FILE)
        rc = apfs_inode_kind(n) == KIND_DIRECTORY ? APFS_ERR_ISDIR : APFS_ERR_INVAL;
    if (rc == APFS_ERR_OK && is_compressed(n))
        rc = APFS_ERR_INVAL;
    return rc == APFS_ERR_OK ? apfs_stream_of_inode(n, s) : rc;
}

static int file_store(struct apfs_edit *e, struct inode *n, const struct stream *s)
{
    const int rc = apfs_stream_to_inode(n, s);

    return rc == APFS_ERR_OK ? apfs_inode_store(e, n) : rc;
}

static uint64_t least(uint64_t a, uint64_t b)
{
    return a < b ? a : b;
}

int apfs_volume_allocate(struct apfs_volume *vol, uint64_t ino, uint64_t offset, uint64_t length,
                         uint64_t size, int reserved, struct apfs_extent *out, int *fresh)
{
    const struct need need_size = {.records = 1, .kind = NEED_REMOVE};
    struct need need = {.records = 4, .neighbours = 8, .kind = NEED_CONTENTS};
    struct apfs_extent hole = {0};
    struct stream s;
    struct apfs_edit *e;
    struct inode *n;
    int rc = apfs_edit_of(vol, &e);

    if (rc != APFS_ERR_OK)
        return rc;
    if (out == NULL || fresh == NULL || length == 0 || (offset | length) % vol->block_size != 0)
        return APFS_ERR_INVAL;
    if (offset > EXTENT_MOST || length > EXTENT_MOST - offset)
        return APFS_ERR_TOOBIG;
    n = &e->inode[1];
    rc = file_load(e, ino, n, &s);
    if (rc == APFS_ERR_OK && offset < s.allocated)
        rc = apfs_stream_extent(e, &s, offset, &hole);
    if (rc != APFS_ERR_OK)
        return rc;
    if (offset < s.allocated)
        length = least(length, hole.offset + hole.length - offset);
    if (hole.paddr != 0) {
        /* Blocks behind the end were allocated beforehand, and nothing was written there. */
        const uint64_t end = up(e, s.size);

        out->offset = offset;
        out->length = offset < end ? least(length, end - offset) : length;
        out->paddr = hole.paddr + (offset - hole.offset) / vol->block_size;
        *fresh = offset >= end;
        size = least(size, offset + out->length);
        if (size <= s.size)
            return APFS_ERR_OK;
        rc = apfs_edit_begin(e, &need_size);
        if (rc != APFS_ERR_OK)
            return rc;
        s.size = size;
        return apfs_edit_end(e, file_store(e, n, &s), 0);
    }
    need.blocks = length / vol->block_size;
    need.reserved = reserved ? need.blocks : 0;
    if (need.reserved > e->reserved)
        return APFS_ERR_INVAL;
    rc = apfs_edit_begin(e, &need);
    if (rc != APFS_ERR_OK)
        return rc;
    rc = apfs_stream_name(e, &s);
    if (rc == APFS_ERR_OK && offset > s.allocated)
        rc = apfs_stream_append(e, &s, 0, offset - s.allocated);
    if (rc == APFS_ERR_OK)
        rc = offset < s.allocated ? apfs_stream_fill_hole(e, &s, &hole, offset, length, out)
                                  : apfs_stream_grow(e, &s, length, out);
    if (rc == APFS_ERR_OK && reserved)
        apfs_volume_unreserve(vol, out->length / vol->block_size);
    if (rc == APFS_ERR_OK) {
        size = least(size, offset + out->length);
        if (size > s.size)
            s.size = size;
        rc = file_store(e, n, &s);
    }
    *fresh = 1;
    return apfs_edit_end(e, rc, 0);
}

/* With a time, the file is also written to then. */
static int extend(struct apfs_edit *e, uint64_t ino, uint64_t size, uint64_t time)
{
    const struct need need = {.records = 1, .kind = NEED_REMOVE};
    struct stream s;
    struct inode *n = &e->inode[1];
    int rc = file_load(e, ino, n, &s);

    if (rc != APFS_ERR_OK || (size <= s.size && time == 0))
        return rc;
    if (size > s.allocated)
        return APFS_ERR_INVAL;
    rc = apfs_edit_begin(e, &need);
    if (rc != APFS_ERR_OK)
        return rc;
    if (size > s.size)
        s.size = size;
    if (time != 0)
        apfs_inode_changed(n, time);
    return apfs_edit_end(e, file_store(e, n, &s), time);
}

int apfs_volume_extend(struct apfs_volume *vol, uint64_t ino, uint64_t size)
{
    struct apfs_edit *e;
    const int rc = apfs_edit_of(vol, &e);

    return rc == APFS_ERR_OK ? extend(e, ino, size, 0) : rc;
}

/* The bytes behind the end in the last block can be of a longer file that was there before. They
   become part of this one when it grows. */
static int clear_tail(struct apfs_edit *e, const struct stream *s)
{
    const uint32_t in_block = (uint32_t)(s->size % e->vol->block_size);
    struct apfs_host *host = e->vol->contents;
    struct apfs_extent x;
    uint64_t paddr;
    int rc;

    if (in_block == 0)
        return APFS_ERR_OK;
    rc = apfs_stream_extent(e, s, s->size, &x);
    if (rc != APFS_ERR_OK || x.paddr == 0)
        return rc;
    paddr = x.paddr + (s->size - x.offset) / e->vol->block_size;
    if (host->read_blocks(host->dev, paddr, 1, e->data) != 0)
        return APFS_ERR_IO;
    apfs_zero(e->data + in_block, e->vol->block_size - in_block);
    apfs_volume_forget(e->vol, paddr, 1);
    return host->write_blocks(host->dev, paddr, 1, e->data) != 0 ? APFS_ERR_IO : APFS_ERR_OK;
}

/* One step of a truncation. *done says that it was the last one. */
static int truncate_step(struct apfs_edit *e, uint64_t ino, uint64_t size, uint64_t time, int *done)
{
    const uint32_t step = apfs_edit_step(e);
    struct need need = {.records = 4, .kind = NEED_REMOVE};
    uint32_t budget = step;
    struct stream s;
    struct inode *n = &e->inode[1];
    uint64_t keep;
    int cutting;
    int rc = file_load(e, ino, n, &s);

    *done = 1;
    if (rc == APFS_ERR_OK && size > s.size && !e->tails)
        rc = clear_tail(e, &s);
    if (rc != APFS_ERR_OK)
        return rc;
    /* Blocks behind the old end hold anything, so a file that grows gets a hole there. */
    keep = up(e, least(s.size, size));
    cutting = size != s.size || (apfs_le64(n->val + I(internal_flags)) & INODE_TRUNCATING) != 0;
    if (cutting && s.allocated > keep) {
        uint32_t extents;

        apfs_key_make64(&e->key[0], s.id, APFS_FILE_EXTENT, 0);
        rc = apfs_record_count(e, &e->key[0], step, &extents);
        if (rc != APFS_ERR_OK)
            return rc;
        need.neighbours = 4u * extents;
        need.runs = extents;
    }
    if (size > s.size)
        need.kind = NEED_CREATE;
    rc = apfs_edit_begin(e, &need);
    if (rc != APFS_ERR_OK)
        return rc;
    if (cutting) {
        if (size < s.size)
            s.size = size;
        rc = apfs_stream_cut(e, &s, keep, &budget);
        *done = s.allocated <= keep;
    }
    if (rc == APFS_ERR_OK && *done && size > s.size) {
        rc = apfs_stream_name(e, &s);
        if (rc == APFS_ERR_OK && up(e, size) > s.allocated)
            rc = apfs_stream_append(e, &s, 0, up(e, size) - s.allocated);
        s.size = size;
    }
    if (rc == APFS_ERR_OK && *done && s.allocated == 0)
        rc = apfs_stream_unname(e, &s);
    /* A file that grows is as it was until the last step. */
    apfs_inode_flag(n, !*done && size <= s.size ? INODE_TRUNCATING : 0, INODE_TRUNCATING);
    if (time != 0)
        apfs_inode_changed(n, time);
    if (rc == APFS_ERR_OK)
        rc = file_store(e, n, &s);
    return apfs_edit_end(e, rc, time);
}

int apfs_volume_truncate(struct apfs_volume *vol, uint64_t ino, uint64_t size, uint64_t time)
{
    struct apfs_edit *e;
    int done = 0;
    int rc = apfs_edit_of(vol, &e);

    if (rc == APFS_ERR_OK && size > EXTENT_MOST)
        return APFS_ERR_TOOBIG;
    while (rc == APFS_ERR_OK && !done)
        rc = truncate_step(e, ino, size, time, &done);
    return rc;
}

/* ---- truncations that a crash interrupted ---- */

struct interrupted {
    uint64_t after;
    uint64_t found;
};

static int interrupted_inode(const struct apfs_btree_entry *r, void *arg)
{
    struct interrupted *s = arg;
    uint64_t id;

    if (r->key_len != 8 || apfs_jkey_type(apfs_le64(r->key)) != APFS_INODE)
        return 0;
    id = apfs_jkey_id(apfs_le64(r->key));
    if (r->val == NULL || r->val_len < INODE_FIXED)
        return APFS_ERR_CORRUPT;
    if (id <= s->after || (apfs_le64(r->val + I(internal_flags)) & INODE_TRUNCATING) == 0)
        return 0;
    s->found = id;
    return 1;
}

int apfs_volume_finish_truncations(struct apfs_volume *vol)
{
    struct interrupted s = {0, 0};
    struct stream stream;
    struct apfs_edit *e;
    int rc = apfs_edit_of(vol, &e);

    while (rc == APFS_ERR_OK) {
        uint8_t key[8];

        s.found = 0;
        apfs_put_le64(key, s.after + 1u);
        rc = apfs_btree_walk_from(&vol->tree, apfs_record_order, key, sizeof(key),
                                  interrupted_inode, &s);
        if (rc < 0 || s.found == 0)
            return rc < 0 ? rc : APFS_ERR_OK;
        rc = apfs_inode_load(e, s.found, &e->inode[1]);
        if (rc == APFS_ERR_OK)
            rc = apfs_stream_of_inode(&e->inode[1], &stream);
        /* A hidden one goes with its file. */
        if (rc == APFS_ERR_OK && apfs_le64(e->inode[1].val + I(parent_id)) != PRIVATE_INODE)
            rc = apfs_volume_truncate(vol, s.found, stream.size, 0);
        s.after = s.found;
    }
    return rc;
}

/* ---- holes and blocks beforehand ---- */

int apfs_volume_punch(struct apfs_volume *vol, uint64_t ino, uint64_t offset, uint64_t length)
{
    struct stream s;
    struct apfs_edit *e;
    struct inode *n;
    int rc = apfs_edit_of(vol, &e);

    if (rc != APFS_ERR_OK)
        return rc;
    if ((offset | length) % vol->block_size != 0)
        return APFS_ERR_INVAL;
    n = &e->inode[1];
    while (rc == APFS_ERR_OK) {
        const uint32_t step = apfs_edit_step(e);
        const struct need need = {
            .records = 6, .neighbours = 4u * step, .runs = step, .kind = NEED_REMOVE};
        uint32_t budget = step;
        uint64_t end;
        uint64_t at = offset;
        struct apfs_extent x = {0};

        rc = file_load(e, ino, n, &s);
        if (rc != APFS_ERR_OK)
            break;
        end = least(up(e, s.size), length > UINT64_MAX - offset ? UINT64_MAX : offset + length);
        end = least(end, s.allocated);
        /* The first blocks; most often there is one hole before them at most. */
        while (rc == APFS_ERR_OK && at < end) {
            rc = apfs_stream_extent(e, &s, at, &x);
            if (rc == APFS_ERR_OK && x.paddr != 0)
                break;
            at = x.offset + x.length;
        }
        if (rc != APFS_ERR_OK || at >= end)
            break;
        rc = apfs_edit_begin(e, &need);
        if (rc != APFS_ERR_OK)
            break;
        while (rc == APFS_ERR_OK && at < end && budget != 0) {
            const uint64_t to = least(end, x.offset + x.length);

            if (x.paddr != 0) {
                rc = apfs_stream_make_hole(e, &s, &x, at, to - at);
                budget--;
            }
            at = to;
            if (rc == APFS_ERR_OK && at < end)
                rc = apfs_stream_extent(e, &s, at, &x);
        }
        if (rc == APFS_ERR_OK)
            rc = file_store(e, n, &s);
        rc = apfs_edit_end(e, rc, 0);
    }
    return rc;
}

int apfs_volume_preallocate(struct apfs_volume *vol, uint64_t ino, uint64_t length, int persist)
{
    struct need need = {.records = 4, .kind = NEED_CONTENTS};
    struct stream s;
    struct apfs_edit *e;
    struct inode *n;
    int rc = apfs_edit_of(vol, &e);

    if (rc != APFS_ERR_OK)
        return rc;
    n = &e->inode[1];
    rc = file_load(e, ino, n, &s);
    if (rc != APFS_ERR_OK || length == 0)
        return rc;
    if (length > EXTENT_MOST - s.allocated)
        return APFS_ERR_NOSPACE;
    length = up(e, length);
    need.blocks = length / vol->block_size;
    need.neighbours = 4u * apfs_edit_step(e);
    rc = apfs_edit_begin(e, &need);
    if (rc != APFS_ERR_OK)
        return rc;
    rc = apfs_stream_grow_all(e, &s, length);
    if (rc == APFS_ERR_NOSPACE) {
        rc = apfs_edit_end(e, APFS_ERR_OK, 0);
        return rc == APFS_ERR_OK ? APFS_ERR_NOSPACE : rc;
    }
    if (rc == APFS_ERR_OK)
        rc = apfs_stream_name(e, &s);
    if (persist)
        apfs_inode_flag(n, INODE_PREALLOCATED, 0);
    if (rc == APFS_ERR_OK)
        rc = file_store(e, n, &s);
    return apfs_edit_end(e, rc, 0);
}

/* ---- writing ---- */

int apfs_volume_write(struct apfs_volume *vol, uint64_t ino, uint64_t offset, const void *buf,
                      size_t len, uint64_t time, size_t *done)
{
    const uint8_t *from = buf;
    struct stream s;
    struct apfs_edit *e;
    int rc = apfs_edit_of(vol, &e);

    if (rc != APFS_ERR_OK)
        return rc;
    if (done == NULL || (buf == NULL && len != 0))
        return APFS_ERR_INVAL;
    *done = 0;
    if (offset > EXTENT_MOST || len > EXTENT_MOST - offset)
        return APFS_ERR_TOOBIG;
    rc = file_load(e, ino, &e->inode[1], &s);
    if (rc != APFS_ERR_OK || len == 0)
        return rc;
    if (offset > s.size)
        rc = apfs_volume_truncate(vol, ino, offset, time);
    while (rc == APFS_ERR_OK && *done < len) {
        const uint64_t at = offset + *done;
        const uint64_t first = at / vol->block_size * vol->block_size;
        uint64_t want = least(up(e, offset + len) - first, PIECE_BYTES);
        struct apfs_extent x;
        uint64_t n;
        int fresh;

        rc = apfs_volume_allocate(vol, ino, first, want, 0, 0, &x, &fresh);
        while (rc == APFS_ERR_NOSPACE && want > vol->block_size) {
            want = up(e, want / 2u);
            rc = apfs_volume_allocate(vol, ino, first, want, 0, 0, &x, &fresh);
        }
        if (rc != APFS_ERR_OK)
            break;
        n = least(x.offset + x.length, offset + len) - at;
        rc = apfs_blocks_write(e, x.paddr, at - first, from + *done, (size_t)n, fresh);
        if (rc != APFS_ERR_OK) {
            /* New blocks do not keep what was there before. */
            if (fresh)
                (void)apfs_volume_punch(vol, ino, x.offset, x.length);
            return rc;
        }
        rc = extend(e, ino, at + n, time);
        if (rc != APFS_ERR_OK)
            break;
        *done += (size_t)n;
    }
    return rc;
}

/* ---- attributes ---- */

int apfs_volume_setattr(struct apfs_volume *vol, uint64_t ino,
                        const struct apfs_file_change *change)
{
    const struct need need = {.records = 2, .kind = NEED_REMOVE};
    struct apfs_edit *e;
    struct inode *n;
    uint32_t flags;
    uint64_t size = 0;
    int compress = 0;
    int rc = apfs_edit_of(vol, &e);

    if (rc != APFS_ERR_OK)
        return rc;
    if (change == NULL)
        return APFS_ERR_INVAL;
    n = &e->inode[1];
    rc = apfs_inode_load(e, ino, n);
    if (rc != APFS_ERR_OK || change->set == 0)
        return rc;
    flags = change->bsd_flags;
    /* The flag of a compressed file goes with what makes it one (probes I.4). */
    if ((change->set & APFS_SET_FLAGS) != 0 && (flags & UF_COMPRESSED) != 0 && !is_compressed(n)) {
        struct stream s;

        rc = apfs_stream_of_inode(n, &s);
        if (rc == APFS_ERR_OK && apfs_inode_kind(n) == KIND_FILE && s.size == 0)
            rc = apfs_compression_header(e, ino, &size);
        else if (rc == APFS_ERR_OK)
            rc = APFS_ERR_NOTFOUND;
        if (rc != APFS_ERR_OK && rc != APFS_ERR_NOTFOUND)
            return rc;
        compress = rc == APFS_ERR_OK;
        if (!compress)
            flags &= ~UF_COMPRESSED;
    }
    rc = apfs_edit_begin(e, &need);
    if (rc != APFS_ERR_OK)
        return rc;
    if ((change->set & APFS_SET_MODE) != 0)
        apfs_put_le16(n->val + I(mode), (uint16_t)((apfs_le16(n->val + I(mode)) & MODE_KIND) |
                                                   (change->mode & ~MODE_KIND)));
    if ((change->set & APFS_SET_OWNER) != 0)
        apfs_put_le32(n->val + I(owner), change->owner);
    if ((change->set & APFS_SET_GROUP) != 0)
        apfs_put_le32(n->val + I(group), change->group);
    if ((change->set & APFS_SET_FLAGS) != 0) {
        if (compress) {
            apfs_inode_flag(n, INODE_UNCOMPRESSED_SIZE, 0);
            apfs_put_le64(n->val + I(uncompressed_size), size);
        }
        else if (is_compressed(n) && (flags & UF_COMPRESSED) == 0) {
            apfs_inode_flag(n, 0, INODE_UNCOMPRESSED_SIZE);
            apfs_put_le64(n->val + I(uncompressed_size), 0);
        }
        apfs_put_le32(n->val + I(bsd_flags), flags);
        if ((flags & UF_HIDDEN) == 0)
            rc = apfs_finder_info_show(e, n);
    }
    if ((change->set & APFS_SET_CREATE_TIME) != 0)
        apfs_put_le64(n->val + I(create_time), change->create_time);
    if ((change->set & APFS_SET_MOD_TIME) != 0)
        apfs_put_le64(n->val + I(mod_time), change->mod_time);
    if ((change->set & APFS_SET_CHANGE_TIME) != 0)
        apfs_put_le64(n->val + I(change_time), change->change_time);
    if ((change->set & APFS_SET_ACCESS_TIME) != 0)
        apfs_put_le64(n->val + I(access_time), change->access_time);
    if ((change->set & ~APFS_SET_ACCESS_TIME) != 0)
        apfs_put_le32(n->val + I(write_generation_counter),
                      apfs_le32(n->val + I(write_generation_counter)) + 1u);
    if (rc == APFS_ERR_OK)
        rc = apfs_inode_store(e, n);
    return apfs_edit_end(e, rc, change->change_time);
}

/* ---- compressed files ---- */

/* The file and the hidden one that has its contents change their streams. The compressed form goes
   with the hidden one. */
static int expand_end(struct apfs_edit *e, uint64_t ino, uint64_t hidden, uint64_t time)
{
    const struct need need = {.records = 8, .kind = NEED_CREATE};
    struct inode *n = &e->inode[1];
    struct inode *h = &e->inode[2];
    struct stream s;
    struct stream none;
    uint64_t flags;
    int rc = apfs_edit_tidy(e);

    if (rc == APFS_ERR_OK)
        rc = apfs_inode_load(e, ino, n);
    if (rc == APFS_ERR_OK)
        rc = apfs_inode_load(e, hidden, h);
    if (rc == APFS_ERR_OK)
        rc = apfs_stream_of_inode(n, &none);
    if (rc == APFS_ERR_OK && none.exists)
        rc = APFS_ERR_CORRUPT;
    if (rc == APFS_ERR_OK)
        rc = apfs_stream_of_inode(h, &s);
    if (rc == APFS_ERR_OK)
        rc = apfs_edit_begin(e, &need);
    if (rc != APFS_ERR_OK)
        return rc;
    rc = apfs_compression_move(e, n, hidden);
    apfs_put_le64(n->val + I(private_id), s.id);
    apfs_put_le64(h->val + I(private_id), none.id);
    flags = apfs_le64(n->val + I(internal_flags)) & (INODE_FORK | INODE_NO_FORK);
    apfs_inode_flag(h, flags, INODE_FORK | INODE_NO_FORK);
    apfs_inode_flag(n, INODE_NO_FORK, INODE_FORK | INODE_UNCOMPRESSED_SIZE);
    apfs_put_le64(n->val + I(uncompressed_size), 0);
    apfs_put_le32(n->val + I(bsd_flags), apfs_le32(n->val + I(bsd_flags)) & ~UF_COMPRESSED);
    apfs_put_le32(n->val + I(write_generation_counter),
                  apfs_le32(n->val + I(write_generation_counter)) + 1u);
    if (rc == APFS_ERR_OK)
        rc = file_store(e, n, &s);
    if (rc == APFS_ERR_OK)
        rc = file_store(e, h, &none);
    e->garbage = hidden;
    return apfs_edit_end(e, rc, time);
}

int apfs_volume_expand(struct apfs_volume *vol, uint64_t ino, struct apfs_expansion *state,
                       uint64_t time)
{
    const struct need need = {.records = 4, .kind = NEED_CREATE};
    struct apfs_file_info info;
    struct apfs_edit *e;
    uint8_t *buf;
    uint32_t i;
    int rc = apfs_edit_of(vol, &e);

    if (rc == APFS_ERR_OK && state == NULL)
        rc = APFS_ERR_INVAL;
    if (rc == APFS_ERR_OK)
        rc = apfs_volume_stat(vol, ino, &info);
    if (rc != APFS_ERR_OK || KIND(info.mode) != KIND_FILE || (info.bsd_flags & UF_COMPRESSED) == 0)
        return rc;
    if (state->hidden == 0) {
        struct inode *n = &e->inode[1];

        rc = apfs_edit_tidy(e);
        if (rc == APFS_ERR_OK)
            rc = apfs_edit_begin(e, &need);
        if (rc != APFS_ERR_OK)
            return rc;
        rc = apfs_hidden_file(e, n, time);
        if (rc == APFS_ERR_OK)
            rc = apfs_inode_add(e, n);
        rc = apfs_edit_end(e, rc, time);
        if (rc != APFS_ERR_OK)
            return rc;
        state->hidden = n->id;
        state->done = 0;
    }
    buf = vol->host->alloc(EXPAND_BYTES);
    if (buf == NULL)
        return APFS_ERR_NOMEM;
    for (i = 0; rc == APFS_ERR_OK && state->done < info.size && i < EXPAND_STEPS; i++) {
        size_t got = 0;
        size_t done = 0;

        rc = apfs_volume_read(vol, ino, state->done, buf,
                              (size_t)least(EXPAND_BYTES, info.size - state->done), &got);
        if (rc == APFS_ERR_OK && got == 0)
            rc = APFS_ERR_CORRUPT;
        if (rc == APFS_ERR_OK)
            rc = apfs_volume_write(vol, state->hidden, state->done, buf, got, time, &done);
        state->done += done;
    }
    vol->host->free(buf, EXPAND_BYTES);
    if (rc == APFS_ERR_OK && state->done < info.size)
        return rc;
    if (rc == APFS_ERR_OK)
        rc = expand_end(e, ino, state->hidden, time);
    /* The next mount deletes it if another operation has left something already. */
    if (rc != APFS_ERR_OK && rc != APFS_ERR_AGAIN && e->garbage == 0)
        e->garbage = state->hidden;
    if (rc != APFS_ERR_AGAIN)
        state->hidden = 0;
    return rc;
}
