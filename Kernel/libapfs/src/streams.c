/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Data streams: the extents of a file or of an attribute, the records that say which blocks are in
 * use, and the bytes in them. The extents of a stream have no gaps: a hole is an extent with the
 * address 0 (probes K.2). Two that go on from each other are one.
 */

#include "edit.h"

#define EXTENT_BYTES 24u
#define REFERENCE_BYTES 20u
#define RUNS_MOST 256u /* that a value or a preallocation may consist of */
#define PIECE_BLOCKS 256u

struct run {
    uint64_t paddr;
    uint64_t count;
};

static uint64_t whole(const struct apfs_edit *e, uint64_t bytes)
{
    const uint64_t bs = e->vol->block_size;

    return (bytes + bs - 1u) / bs * bs;
}

/* ---- the blocks in use ---- */

static int reference_order(const uint8_t *a, uint32_t a_len, const void *target, uint32_t b_len)
{
    const uint8_t *b = target;

    if (a_len != 8 || b_len != 8)
        return a_len < b_len ? -1 : a_len > b_len;
    return apfs_le64(a) < apfs_le64(b) ? -1 : apfs_le64(a) > apfs_le64(b);
}

struct reference {
    uint64_t paddr;
    uint64_t count;
    uint64_t owner;
};

/* The run of blocks in use that starts last at or before an address. */
static int reference_before(struct apfs_edit *e, uint64_t paddr, struct reference *r)
{
    uint8_t target[8];
    uint8_t key[8];
    uint8_t val[REFERENCE_BYTES];
    struct apfs_btree_match m = {key, sizeof(key), 0, val, sizeof(val), 0};
    int rc;

    apfs_put_le64(target, paddr | (uint64_t)APFS_EXTENT << APFS_JKEY_TYPE_SHIFT);
    rc = apfs_btree_find_le(&e->extents, reference_order, target, 8, &m);
    if (rc != APFS_ERR_OK)
        return rc;
    if (m.key_len != 8 || m.val_len != REFERENCE_BYTES)
        return APFS_ERR_CORRUPT;
    r->paddr = apfs_jkey_id(apfs_le64(key));
    r->count = apfs_jkey_id(apfs_le64(val));
    r->owner = apfs_le64(val + 8);
    if (apfs_jkey_type(apfs_le64(val)) != EXTENT_NEW || apfs_le32(val + 16) != 1 || r->count == 0)
        return APFS_ERR_CORRUPT;
    return APFS_ERR_OK;
}

static int reference_put(struct apfs_edit *e, const struct reference *r)
{
    uint8_t key[8];
    uint8_t val[REFERENCE_BYTES];

    apfs_put_le64(key, r->paddr | (uint64_t)APFS_EXTENT << APFS_JKEY_TYPE_SHIFT);
    apfs_put_le64(val, r->count | (uint64_t)EXTENT_NEW << APFS_JKEY_TYPE_SHIFT);
    apfs_put_le64(val + 8, r->owner);
    apfs_put_le32(val + 16, 1);
    return apfs_btree_insert(&e->extents, apfs_txn_physical(apfs_edit_txn(e)), reference_order, key,
                             8, val, REFERENCE_BYTES, APFS_BTREE_INSERT_REPLACE);
}

static int reference_delete(struct apfs_edit *e, uint64_t paddr)
{
    uint8_t key[8];

    apfs_put_le64(key, paddr | (uint64_t)APFS_EXTENT << APFS_JKEY_TYPE_SHIFT);
    return apfs_btree_delete(&e->extents, apfs_txn_physical(apfs_edit_txn(e)), reference_order, key,
                             8);
}

/* Blocks next to those of the same owner join them, as macOS has it (probes F.1). */
static int reference_add(struct apfs_edit *e, uint64_t paddr, uint64_t count, uint64_t owner)
{
    struct reference r = {paddr, count, owner};
    struct reference near;
    int rc = reference_before(e, paddr + count, &near);

    if (rc == APFS_ERR_OK && near.paddr > paddr && near.paddr < paddr + count)
        return APFS_ERR_CORRUPT;
    if (rc == APFS_ERR_OK && near.paddr == paddr + count && near.owner == owner) {
        r.count += near.count;
        rc = reference_delete(e, near.paddr);
    }
    if (rc == APFS_ERR_OK || rc == APFS_ERR_NOTFOUND)
        rc = reference_before(e, paddr, &near);
    if (rc == APFS_ERR_OK && near.paddr + near.count > paddr)
        return APFS_ERR_CORRUPT;
    if (rc == APFS_ERR_OK && near.paddr + near.count == paddr && near.owner == owner) {
        r.paddr = near.paddr;
        r.count += near.count;
    }
    return rc == APFS_ERR_OK || rc == APFS_ERR_NOTFOUND ? reference_put(e, &r) : rc;
}

static int reference_remove(struct apfs_edit *e, uint64_t paddr, uint64_t count)
{
    while (count != 0) {
        struct reference r;
        struct reference rest;
        uint64_t n;
        int rc = reference_before(e, paddr, &r);

        if (rc != APFS_ERR_OK)
            return rc == APFS_ERR_NOTFOUND ? APFS_ERR_CORRUPT : rc;
        if (paddr - r.paddr >= r.count)
            return APFS_ERR_CORRUPT;
        rest.paddr = r.paddr + r.count;
        n = rest.paddr - paddr < count ? rest.paddr - paddr : count;
        rest.count = rest.paddr - (paddr + n);
        rest.paddr = paddr + n;
        rest.owner = r.owner;
        r.count = paddr - r.paddr;
        rc = r.count != 0 ? reference_put(e, &r) : reference_delete(e, r.paddr);
        if (rc == APFS_ERR_OK && rest.count != 0)
            rc = reference_put(e, &rest);
        if (rc != APFS_ERR_OK)
            return rc;
        paddr += n;
        count -= n;
    }
    return APFS_ERR_OK;
}

static void count_blocks(struct apfs_edit *e, uint32_t field, uint64_t blocks)
{
    apfs_put_le64(e->sb + field, apfs_le64(e->sb + field) + blocks);
}

static int take_blocks(struct apfs_edit *e, uint64_t most, uint64_t near, struct run *r)
{
    const int rc = apfs_txn_alloc_some(apfs_edit_txn(e), most, near, &r->paddr, &r->count);

    if (rc == APFS_ERR_OK) {
        apfs_volume_forget(e->vol, r->paddr, r->count);
        e->vol->info.alloc_count += r->count;
        count_blocks(e, V(apfs_total_blocks_alloced), r->count);
    }
    return rc;
}

static int give_blocks(struct apfs_edit *e, uint64_t paddr, uint64_t count)
{
    const int rc = apfs_txn_free(apfs_edit_txn(e), paddr, count);

    if (rc == APFS_ERR_OK) {
        e->vol->info.alloc_count -= count;
        count_blocks(e, V(apfs_total_blocks_freed), count);
    }
    return rc;
}

/* Takes so many blocks in at most RUNS_MOST runs, which e->val holds then, or none. */
static int take_runs(struct apfs_edit *e, uint64_t blocks, uint64_t near, uint32_t *n)
{
    struct run r = {near, 0};
    int rc = APFS_ERR_OK;

    *n = 0;
    while (blocks != 0 && *n < RUNS_MOST) {
        rc = take_blocks(e, blocks, r.paddr + r.count, &r);
        if (rc != APFS_ERR_OK)
            break;
        apfs_copy(e->val + (size_t)*n * sizeof(r), &r, sizeof(r));
        (*n)++;
        blocks -= r.count;
    }
    if (blocks == 0 || (rc != APFS_ERR_OK && rc != APFS_ERR_NOSPACE))
        return rc;
    while (*n != 0) {
        (*n)--;
        apfs_copy(&r, e->val + (size_t)*n * sizeof(r), sizeof(r));
        rc = give_blocks(e, r.paddr, r.count);
        if (rc != APFS_ERR_OK)
            return rc;
    }
    return APFS_ERR_NOSPACE;
}

/* ---- the stream itself ---- */

static int stream_read(const uint8_t *val, struct stream *s)
{
    s->size = apfs_le64(val);
    s->allocated = apfs_le64(val + 8);
    s->written = apfs_le64(val + 24);
    return s->size <= s->allocated && s->allocated <= EXTENT_LENGTH ? APFS_ERR_OK
                                                                    : APFS_ERR_CORRUPT;
}

static void stream_write(uint8_t *val, const struct stream *s)
{
    apfs_put_le64(val, s->size);
    apfs_put_le64(val + 8, s->allocated);
    apfs_put_le64(val + 24, s->written);
}

int apfs_stream_of_inode(const struct inode *n, struct stream *s)
{
    const uint8_t *p;
    uint32_t len;
    int rc;

    apfs_zero(s, sizeof(*s));
    s->id = apfs_le64(n->val + I(private_id));
    s->owner = s->id;
    if (s->id == 0 || (s->id & ~APFS_JKEY_ID_MASK) != 0)
        return APFS_ERR_CORRUPT;
    p = apfs_field_get(n->val, n->len, INODE_FIXED, FIELD_DSTREAM, &len);
    if (p == NULL)
        return APFS_ERR_OK;
    if (len != DSTREAM_BYTES)
        return APFS_ERR_CORRUPT;
    s->exists = 1;
    rc = stream_read(p, s);
    p = apfs_field_get(n->val, n->len, INODE_FIXED, FIELD_SPARSE, &len);
    if (p != NULL && len != 8)
        return APFS_ERR_CORRUPT;
    s->sparse = p == NULL ? 0 : apfs_le64(p);
    return rc == APFS_ERR_OK && s->sparse > s->allocated ? APFS_ERR_CORRUPT : rc;
}

int apfs_stream_to_inode(struct inode *n, const struct stream *s)
{
    uint8_t val[DSTREAM_BYTES];
    uint8_t sparse[8];
    const uint8_t *p;
    uint32_t len;
    int rc;

    if (!s->exists) {
        apfs_field_remove(n->val, &n->len, INODE_FIXED, FIELD_DSTREAM);
    }
    else {
        apfs_zero(val, sizeof(val));
        p = apfs_field_get(n->val, n->len, INODE_FIXED, FIELD_DSTREAM, &len);
        if (p != NULL)
            apfs_copy(val, p, sizeof(val));
        stream_write(val, s);
        rc = apfs_field_set(n->val, &n->len, INODE_BYTES, INODE_FIXED, FIELD_DSTREAM,
                            FIELD_DSTREAM_FLAGS, val, sizeof(val));
        if (rc != APFS_ERR_OK)
            return rc;
    }
    if (s->sparse == 0) {
        apfs_field_remove(n->val, &n->len, INODE_FIXED, FIELD_SPARSE);
        apfs_inode_flag(n, 0, INODE_SPARSE);
        return APFS_ERR_OK;
    }
    apfs_inode_flag(n, INODE_SPARSE, 0);
    apfs_put_le64(sparse, s->sparse);
    return apfs_field_set(n->val, &n->len, INODE_BYTES, INODE_FIXED, FIELD_SPARSE,
                          FIELD_SPARSE_FLAGS, sparse, sizeof(sparse));
}

int apfs_stream_of_xattr(const uint8_t *val, uint32_t len, struct stream *s)
{
    apfs_zero(s, sizeof(*s));
    if (len < 4u + 8u + DSTREAM_BYTES || apfs_le16(val + 2) != 8u + DSTREAM_BYTES)
        return APFS_ERR_CORRUPT;
    s->id = apfs_le64(val + 4);
    s->owner = s->id;
    if (s->id == 0 || (s->id & ~APFS_JKEY_ID_MASK) != 0)
        return APFS_ERR_CORRUPT;
    return stream_read(val + 12, s);
}

void apfs_stream_to_xattr(uint8_t *val, const struct stream *s)
{
    apfs_put_le64(val + 4, s->id);
    stream_write(val + 12, s);
}

int apfs_stream_name(struct apfs_edit *e, struct stream *s)
{
    uint8_t count[4];

    if (s->exists)
        return APFS_ERR_OK;
    s->exists = 1;
    apfs_put_le32(count, 1);
    apfs_key_make(&e->key[0], s->id, APFS_DSTREAM_ID);
    return apfs_record_add(e, &e->key[0], count, sizeof(count));
}

int apfs_stream_unname(struct apfs_edit *e, struct stream *s)
{
    if (!s->exists)
        return APFS_ERR_OK;
    s->exists = 0;
    apfs_key_make(&e->key[0], s->id, APFS_DSTREAM_ID);
    return apfs_record_remove(e, &e->key[0]);
}

/* ---- extents ---- */

int apfs_stream_extent(struct apfs_edit *e, const struct stream *s, uint64_t offset,
                       struct apfs_extent *x)
{
    struct key *k = &e->key[0];
    uint8_t val[EXTENT_BYTES];
    uint32_t len;
    int rc;

    apfs_key_make64(k, s->id, APFS_FILE_EXTENT, offset);
    rc = apfs_record_before(e, &e->vol->tree, k, val, sizeof(val), &len);
    if (rc == APFS_ERR_NOTFOUND || rc == APFS_ERR_OVERFLOW)
        return APFS_ERR_CORRUPT;
    if (rc != APFS_ERR_OK)
        return rc;
    if (k->len != 16 || len != EXTENT_BYTES || apfs_jkey_id(apfs_le64(k->b)) != s->id ||
        apfs_jkey_type(apfs_le64(k->b)) != APFS_FILE_EXTENT)
        return APFS_ERR_CORRUPT;
    x->offset = apfs_le64(k->b + 8);
    x->length = apfs_le64(val);
    x->paddr = apfs_le64(val + 8);
    if (x->length == 0 || x->length > s->allocated || x->length % e->vol->block_size != 0 ||
        x->offset > s->allocated - x->length || offset - x->offset >= x->length ||
        x->offset % e->vol->block_size != 0 || apfs_le64(val + 16) != 0)
        return APFS_ERR_CORRUPT;
    return APFS_ERR_OK;
}

static int extent_put(struct apfs_edit *e, const struct stream *s, const struct apfs_extent *x)
{
    uint8_t val[EXTENT_BYTES];

    apfs_put_le64(val, x->length);
    apfs_put_le64(val + 8, x->paddr);
    apfs_put_le64(val + 16, 0);
    apfs_key_make64(&e->key[0], s->id, APFS_FILE_EXTENT, x->offset);
    return apfs_record_set(e, &e->key[0], val, sizeof(val));
}

static int extent_delete(struct apfs_edit *e, const struct stream *s, uint64_t offset)
{
    apfs_key_make64(&e->key[0], s->id, APFS_FILE_EXTENT, offset);
    return apfs_record_remove(e, &e->key[0]);
}

/* Whether the second goes on where the first ends, in the file and on the disk. */
static int joins(const struct apfs_edit *e, const struct apfs_extent *a,
                 const struct apfs_extent *b)
{
    if (a->offset + a->length != b->offset)
        return 0;
    if (a->paddr == 0 || b->paddr == 0)
        return a->paddr == b->paddr;
    return a->paddr + a->length / e->vol->block_size == b->paddr;
}

int apfs_stream_append(struct apfs_edit *e, struct stream *s, uint64_t paddr, uint64_t length)
{
    struct apfs_extent x = {s->allocated, length, paddr};
    struct apfs_extent last;
    int rc;

    if (length > EXTENT_LENGTH - s->allocated)
        return APFS_ERR_TOOBIG;
    if (s->allocated != 0) {
        rc = apfs_stream_extent(e, s, s->allocated - 1u, &last);
        if (rc != APFS_ERR_OK)
            return rc;
        if (joins(e, &last, &x)) {
            x = last;
            x.length += length;
        }
    }
    rc = extent_put(e, s, &x);
    if (rc == APFS_ERR_OK && paddr != 0)
        rc = reference_add(e, paddr, length / e->vol->block_size, s->owner);
    s->allocated += length;
    if (paddr == 0)
        s->sparse += length;
    return rc;
}

int apfs_stream_cut(struct apfs_edit *e, struct stream *s, uint64_t to, uint32_t *budget)
{
    const uint64_t bs = e->vol->block_size;

    while (s->allocated > to && *budget != 0) {
        struct apfs_extent x;
        uint64_t from;
        int rc = apfs_stream_extent(e, s, s->allocated - 1u, &x);

        if (rc != APFS_ERR_OK)
            return rc;
        from = x.offset > to ? x.offset : to;
        if (x.paddr != 0) {
            const uint64_t paddr = x.paddr + (from - x.offset) / bs;

            rc = reference_remove(e, paddr, (s->allocated - from) / bs);
            if (rc == APFS_ERR_OK)
                rc = give_blocks(e, paddr, (s->allocated - from) / bs);
        }
        else {
            const uint64_t hole = s->allocated - from;

            s->sparse -= hole < s->sparse ? hole : s->sparse;
        }
        x.length = from - x.offset;
        if (rc == APFS_ERR_OK)
            rc = x.length != 0 ? extent_put(e, s, &x) : extent_delete(e, s, x.offset);
        if (rc != APFS_ERR_OK)
            return rc;
        s->allocated = from;
        if (s->size > from)
            s->size = from;
        (*budget)--;
    }
    return APFS_ERR_OK;
}

/* Gives a part of one extent another address, or none. */
static int splice(struct apfs_edit *e, const struct stream *s, const struct apfs_extent *old,
                  uint64_t offset, uint64_t length, uint64_t paddr)
{
    const uint64_t bs = e->vol->block_size;
    const uint64_t end = old->offset + old->length;
    struct apfs_extent x = {offset, length, paddr};
    struct apfs_extent left = *old;
    struct apfs_extent right = {offset + length, end - (offset + length), 0};
    struct apfs_extent near;
    int rc = APFS_ERR_OK;

    if (old->paddr != 0)
        right.paddr = old->paddr + (right.offset - old->offset) / bs;
    left.length = offset - old->offset;
    if (left.length != 0) {
        rc = extent_put(e, s, &left);
    }
    else if (offset != 0) {
        rc = apfs_stream_extent(e, s, offset - 1u, &near);
        if (rc == APFS_ERR_OK && joins(e, &near, &x)) {
            rc = extent_delete(e, s, offset);
            x = near;
            x.length += length;
        }
    }
    if (rc != APFS_ERR_OK)
        return rc;
    if (right.length != 0) {
        rc = extent_put(e, s, &right);
    }
    else if (end < s->allocated) {
        rc = apfs_stream_extent(e, s, end, &near);
        if (rc == APFS_ERR_OK && joins(e, &x, &near)) {
            rc = extent_delete(e, s, end);
            x.length += near.length;
        }
    }
    return rc == APFS_ERR_OK ? extent_put(e, s, &x) : rc;
}

int apfs_stream_fill_hole(struct apfs_edit *e, struct stream *s, const struct apfs_extent *hole,
                          uint64_t offset, uint64_t length, struct apfs_extent *out)
{
    const uint64_t bs = e->vol->block_size;
    struct apfs_extent near = {0};
    struct run r;
    int rc = APFS_ERR_OK;

    if (offset != 0)
        rc = apfs_stream_extent(e, s, offset - 1u, &near);
    if (rc == APFS_ERR_OK)
        rc = take_blocks(e, length / bs, near.paddr == 0 ? 0 : near.paddr + near.length / bs, &r);
    if (rc != APFS_ERR_OK)
        return rc;
    out->offset = offset;
    out->length = r.count * bs;
    out->paddr = r.paddr;
    s->sparse -= out->length < s->sparse ? out->length : s->sparse;
    s->written += out->length;
    rc = splice(e, s, hole, offset, out->length, r.paddr);
    return rc == APFS_ERR_OK ? reference_add(e, r.paddr, r.count, s->owner) : rc;
}

int apfs_stream_make_hole(struct apfs_edit *e, struct stream *s, const struct apfs_extent *x,
                          uint64_t offset, uint64_t length)
{
    const uint64_t bs = e->vol->block_size;
    const uint64_t paddr = x->paddr + (offset - x->offset) / bs;
    int rc = splice(e, s, x, offset, length, 0);

    if (rc == APFS_ERR_OK)
        rc = reference_remove(e, paddr, length / bs);
    s->sparse += length;
    return rc == APFS_ERR_OK ? give_blocks(e, paddr, length / bs) : rc;
}

int apfs_stream_grow(struct apfs_edit *e, struct stream *s, uint64_t length,
                     struct apfs_extent *out)
{
    const uint64_t bs = e->vol->block_size;
    struct apfs_extent last = {0};
    struct run r;
    int rc = APFS_ERR_OK;

    if (s->allocated != 0)
        rc = apfs_stream_extent(e, s, s->allocated - 1u, &last);
    if (rc == APFS_ERR_OK)
        rc = take_blocks(e, length / bs, last.paddr == 0 ? 0 : last.paddr + last.length / bs, &r);
    if (rc != APFS_ERR_OK)
        return rc;
    out->offset = s->allocated;
    out->length = r.count * bs;
    out->paddr = r.paddr;
    s->written += out->length;
    return apfs_stream_append(e, s, r.paddr, out->length);
}

int apfs_stream_grow_all(struct apfs_edit *e, struct stream *s, uint64_t length)
{
    const uint64_t bs = e->vol->block_size;
    struct apfs_extent last = {0};
    uint32_t n = 0;
    uint32_t i;
    int rc = APFS_ERR_OK;

    if (length == 0)
        return APFS_ERR_OK;
    if (s->allocated != 0)
        rc = apfs_stream_extent(e, s, s->allocated - 1u, &last);
    if (rc == APFS_ERR_OK)
        rc = take_runs(e, length / bs, last.paddr == 0 ? 0 : last.paddr + last.length / bs, &n);
    for (i = 0; rc == APFS_ERR_OK && i < n; i++) {
        struct run r;

        apfs_copy(&r, e->val + (size_t)i * sizeof(r), sizeof(r));
        rc = apfs_stream_append(e, s, r.paddr, r.count * bs);
    }
    return rc;
}

struct weight {
    uint64_t id;
    uint32_t type;
    uint32_t n;
    uint32_t most;
};

static int weigh(const struct apfs_btree_entry *r, void *arg)
{
    struct weight *w = arg;

    if (r->key_len < 8 || apfs_jkey_id(apfs_le64(r->key)) != w->id ||
        apfs_jkey_type(apfs_le64(r->key)) != w->type)
        return 1;
    return ++w->n >= w->most;
}

int apfs_record_count(struct apfs_edit *e, const struct key *from, uint32_t most, uint32_t *n)
{
    struct weight w = {apfs_jkey_id(apfs_le64(from->b)),
                       (uint32_t)apfs_jkey_type(apfs_le64(from->b)), 0, most};
    int rc = APFS_ERR_OK;

    if (most != 0)
        rc = apfs_btree_walk_from(&e->vol->tree, apfs_record_order, from->b, from->len, weigh, &w);
    *n = w.n;
    return rc < 0 ? rc : APFS_ERR_OK;
}

/* ---- bytes ---- */

/* Writes to blocks one after another, from a byte of the first on. When they are new, the rest of
   the first and last is cleared. */
int apfs_blocks_write(struct apfs_edit *e, uint64_t paddr, uint64_t skip, const uint8_t *buf,
                      size_t len, int fresh)
{
    const struct apfs_host *host = e->vol->contents;
    const uint32_t bs = host->block_size;

    paddr += skip / bs;
    skip %= bs;
    while (len != 0) {
        size_t n = len;
        uint32_t blocks = 1;
        const uint8_t *from = buf;

        if (skip == 0 && len >= bs) {
            blocks = len / bs < PIECE_BLOCKS ? (uint32_t)(len / bs) : PIECE_BLOCKS;
            n = (size_t)blocks * bs;
        }
        else {
            if (n > bs - skip)
                n = (size_t)(bs - skip);
            if (fresh)
                apfs_zero(e->data, bs);
            else if (host->read_blocks(host->dev, paddr, 1, e->data) != 0)
                return APFS_ERR_IO;
            apfs_copy(e->data + skip, buf, n);
            from = e->data;
        }
        apfs_volume_forget(e->vol, paddr, blocks);
        if (host->write_blocks(host->dev, paddr, blocks, from) != 0)
            return APFS_ERR_IO;
        paddr += blocks;
        buf += n;
        len -= n;
        skip = 0;
    }
    return APFS_ERR_OK;
}

int apfs_stream_write(struct apfs_edit *e, struct stream *s, uint64_t offset, const uint8_t *buf,
                      size_t len)
{
    const uint64_t bs = e->vol->block_size;
    const uint64_t old = s->allocated;
    const uint64_t end = offset + len;
    uint64_t gap;
    int rc = APFS_ERR_OK;

    if (whole(e, end) > old)
        rc = apfs_stream_grow_all(e, s, whole(e, end) - old);
    /* What lies between the old end and the block of the offset is cleared. */
    for (gap = old; rc == APFS_ERR_OK && gap + bs <= offset; gap += bs) {
        struct apfs_extent x;

        rc = apfs_stream_extent(e, s, gap, &x);
        apfs_zero(e->data, (size_t)bs);
        if (rc == APFS_ERR_OK)
            rc = apfs_blocks_write(e, x.paddr, gap - x.offset, e->data, (size_t)bs, 1);
    }
    while (rc == APFS_ERR_OK && len != 0) {
        struct apfs_extent x;
        uint64_t n;

        rc = apfs_stream_extent(e, s, offset, &x);
        if (rc != APFS_ERR_OK)
            break;
        if (x.paddr == 0)
            return APFS_ERR_UNSUPPORTED;
        n = x.offset + x.length - offset;
        n = n < len ? n : len;
        if (offset < old && offset + n > old)
            n = old - offset;
        rc = apfs_blocks_write(e, x.paddr, offset - x.offset, buf, (size_t)n, offset >= old);
        buf += n;
        offset += n;
        len -= (size_t)n;
    }
    if (rc == APFS_ERR_OK && end > s->size)
        s->size = end;
    return rc;
}
