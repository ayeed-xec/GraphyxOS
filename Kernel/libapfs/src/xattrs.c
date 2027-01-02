/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Extended attributes. A short value is in its record, a long one and every resource fork is a
 * stream (probes H.1 to H.3, I.3).
 */

#include <apfs/hash.h>

#include "edit.h"

#define NAME_MOST 127u
#define INLINE_MOST 3800u
#define INLINE_WITH_NAME 3921u
#define COMPRESSION_INLINE_MOST 128u
#define STREAM_VALUE (4u + 8u + DSTREAM_BYTES)
#define FINDER_INFO_NAME "com.apple.FinderInfo"
#define FINDER_INFO_BYTES 32u
#define FINDER_FLAGS 8u        /* where its flags are, big-endian, */
#define FINDER_INVISIBLE 0x40u /* and one of them */
#define SECURITY_NAME "com.apple.system.Security"
#define FIRMLINK_NAME "com.apple.fs.firmlink"
#define COMPRESSION_MAGIC 0x636d7066u
#define COMPRESSION_HEADER 16u

static int is_named(const char *name, size_t len, const char *other)
{
    size_t i;

    for (i = 0; i < len && other[i] != '\0'; i++) {
        if (name[i] != other[i])
            return 0;
    }
    return i == len && other[i] == '\0';
}

static uint32_t text_length(const char *s)
{
    uint32_t n = 0;

    while (s[n] != '\0')
        n++;
    return n;
}

/* ---- records ---- */

struct attribute {
    int exists;
    int is_stream;
    uint8_t val[STREAM_VALUE]; /* of a stream */
    struct stream s;
    uint32_t pieces; /* its extents, counted up to one step */
};

static int attribute_load(struct apfs_edit *e, const struct key *k, struct attribute *a)
{
    uint32_t len;
    int rc = apfs_record_get(e, &e->vol->tree, k, e->data, e->vol->block_size, &len);

    apfs_zero(a, sizeof(*a));
    if (rc == APFS_ERR_NOTFOUND)
        return APFS_ERR_OK;
    if (rc != APFS_ERR_OK)
        return rc;
    if (len < 4)
        return APFS_ERR_CORRUPT;
    a->exists = 1;
    a->is_stream = (apfs_le16(e->data) & XATTR_STREAM) != 0;
    if (!a->is_stream)
        return APFS_ERR_OK;
    if (len != STREAM_VALUE)
        return APFS_ERR_CORRUPT;
    apfs_copy(a->val, e->data, STREAM_VALUE);
    rc = apfs_stream_of_xattr(a->val, STREAM_VALUE, &a->s);
    if (rc != APFS_ERR_OK)
        return rc;
    apfs_key_make64(&e->key[0], a->s.id, APFS_FILE_EXTENT, 0);
    return apfs_record_count(e, &e->key[0], apfs_edit_step(e), &a->pieces);
}

int apfs_xattr_add(struct apfs_edit *e, uint64_t ino, const char *name, uint32_t flags,
                   const void *value, size_t len)
{
    const int rc = apfs_key_xattr(&e->key[0], ino, name, text_length(name));

    if (rc != APFS_ERR_OK || len + 4u > e->vol->block_size)
        return rc != APFS_ERR_OK ? rc : APFS_ERR_INVAL;
    apfs_put_le16(e->val, (uint16_t)flags);
    apfs_put_le16(e->val + 2, (uint16_t)len);
    apfs_copy(e->val + 4, value, len);
    return apfs_record_add(e, &e->key[0], e->val, (uint32_t)len + 4u);
}

/* ---- all of an inode's ---- */

int apfs_inode_weigh(struct apfs_edit *e, const struct inode *n, uint32_t most, uint32_t *pieces)
{
    struct key *k = &e->key[1];
    struct stream s;
    int rc = apfs_stream_of_inode(n, &s);

    *pieces = 0;
    if (rc != APFS_ERR_OK)
        return rc;
    if (s.exists) {
        apfs_key_make64(&e->key[0], s.id, APFS_FILE_EXTENT, 0);
        rc = apfs_record_count(e, &e->key[0], most, pieces);
    }
    apfs_key_make(k, n->id, APFS_XATTR);
    while (rc == APFS_ERR_OK && *pieces < most) {
        uint32_t more = 0;
        uint32_t len;

        rc = apfs_record_after(e, k, e->data, e->vol->block_size, &len);
        if (rc == APFS_ERR_NOTFOUND)
            return APFS_ERR_OK;
        if (rc != APFS_ERR_OK || apfs_jkey_id(apfs_le64(k->b)) != n->id ||
            apfs_jkey_type(apfs_le64(k->b)) != APFS_XATTR)
            break;
        if (len >= 4 && (apfs_le16(e->data) & XATTR_STREAM) != 0) {
            rc = apfs_stream_of_xattr(e->data, len, &s);
            apfs_key_make64(&e->key[0], s.id, APFS_FILE_EXTENT, 0);
            if (rc == APFS_ERR_OK)
                rc = apfs_record_count(e, &e->key[0], most - *pieces, &more);
        }
        *pieces += more + 1u;
        /* The next key that can be. */
        if (k->len == KEY_BYTES)
            return APFS_ERR_CORRUPT;
        k->b[k->len++] = 0;
    }
    if (*pieces > most)
        *pieces = most;
    return rc;
}

int apfs_inode_strip(struct apfs_edit *e, struct inode *n, uint32_t *budget)
{
    struct key *k = &e->key[1];
    struct stream s;
    uint32_t len;
    int rc = apfs_stream_of_inode(n, &s);

    if (rc == APFS_ERR_OK && s.exists) {
        rc = apfs_stream_cut(e, &s, 0, budget);
        if (rc == APFS_ERR_OK && s.allocated == 0 && *budget != 0)
            rc = apfs_stream_unname(e, &s);
        if (rc == APFS_ERR_OK)
            rc = apfs_stream_to_inode(n, &s);
    }
    while (rc == APFS_ERR_OK && *budget != 0) {
        apfs_key_make(k, n->id, APFS_XATTR);
        rc = apfs_record_after(e, k, e->data, e->vol->block_size, &len);
        if (rc == APFS_ERR_NOTFOUND)
            return APFS_ERR_OK;
        if (rc != APFS_ERR_OK || apfs_jkey_id(apfs_le64(k->b)) != n->id ||
            apfs_jkey_type(apfs_le64(k->b)) != APFS_XATTR)
            break;
        if (len < 4)
            return APFS_ERR_CORRUPT;
        if ((apfs_le16(e->data) & XATTR_STREAM) != 0) {
            uint8_t val[STREAM_VALUE];

            rc = apfs_stream_of_xattr(e->data, len, &s);
            if (rc != APFS_ERR_OK || len != STREAM_VALUE)
                return rc != APFS_ERR_OK ? rc : APFS_ERR_CORRUPT;
            apfs_copy(val, e->data, STREAM_VALUE);
            rc = apfs_stream_cut(e, &s, 0, budget);
            if (rc != APFS_ERR_OK)
                return rc;
            if (*budget == 0) {
                apfs_stream_to_xattr(val, &s);
                return apfs_record_set(e, k, val, STREAM_VALUE);
            }
        }
        if (is_named((const char *)k->b + 10, k->len - 11u, FORK_NAME))
            apfs_inode_flag(n, INODE_NO_FORK, INODE_FORK);
        rc = apfs_record_remove(e, k);
        (*budget)--;
    }
    return rc;
}

/* ---- setting and removing ---- */

/* The extents of the stream, all in this step, or for later: then a hidden file takes the attribute
   over. */
static int attribute_drop(struct apfs_edit *e, const struct key *k, struct attribute *a,
                          uint64_t time)
{
    struct inode *hidden = &e->inode[3];
    uint32_t budget = UINT32_MAX;
    int fork;
    int rc;

    if (!a->exists)
        return APFS_ERR_OK;
    rc = apfs_record_remove(e, k);
    if (rc != APFS_ERR_OK || !a->is_stream)
        return rc;
    if (a->pieces < apfs_edit_step(e))
        return apfs_stream_cut(e, &a->s, 0, &budget);
    rc = apfs_hidden_file(e, hidden, time);
    fork = is_named((const char *)k->b + 10, k->len - 11u, FORK_NAME);
    if (fork)
        apfs_inode_flag(hidden, INODE_FORK, INODE_NO_FORK);
    if (rc == APFS_ERR_OK)
        rc = apfs_inode_add(e, hidden);
    e->garbage = hidden->id;
    e->key[0].len = k->len;
    apfs_copy(e->key[0].b, k->b, k->len);
    apfs_put_le64(e->key[0].b, hidden->id | (uint64_t)APFS_XATTR << APFS_JKEY_TYPE_SHIFT);
    return rc == APFS_ERR_OK ? apfs_record_add(e, &e->key[0], a->val, STREAM_VALUE) : rc;
}

static struct need need_for(const struct apfs_edit *e, const struct attribute *a, uint64_t blocks)
{
    const uint32_t pieces = a->pieces < apfs_edit_step(e) ? a->pieces : 0;
    const struct need need = {.records = 7,
                              .neighbours = 4u * pieces + 4u,
                              .runs = pieces,
                              .blocks = blocks,
                              .kind = blocks != 0 ? NEED_CONTENTS : NEED_CREATE};
    return need;
}

static void inode_touched(struct inode *n, uint64_t time)
{
    apfs_put_le32(n->val + I(write_generation_counter),
                  apfs_le32(n->val + I(write_generation_counter)) + 1u);
    apfs_put_le64(n->val + I(change_time), time);
}

static int all_zero(const uint8_t *p, size_t len)
{
    size_t i;

    for (i = 0; i < len && p[i] == 0; i++)
        ;
    return i == len;
}

static uint64_t blocks_of(const struct apfs_edit *e, uint64_t bytes)
{
    return (bytes + e->vol->block_size - 1u) / e->vol->block_size;
}

static int name_check(const char *name, size_t len)
{
    uint32_t hash;

    if (name == NULL || len == 0)
        return APFS_ERR_INVAL;
    if (len > NAME_MOST)
        return APFS_ERR_NAMETOOLONG;
    if (apfs_name_hash_utf8((const uint8_t *)name, len, 0, &hash) != APFS_ERR_OK)
        return APFS_ERR_INVAL;
    return is_named(name, len, SYMLINK_NAME) || is_named(name, len, FIRMLINK_NAME) ? APFS_ERR_PERM
                                                                                   : APFS_ERR_OK;
}

/*
 * The size of a compressed file is in the header that this attribute is, and the flag of the inode
 * says that it is there. So it stays as it is while the flag is set: without it, or with one that
 * says nothing, nobody could look at the file, open it or remove it.
 */
static int compressed(const struct inode *n)
{
    return (apfs_le32(n->val + I(bsd_flags)) & UF_COMPRESSED) != 0;
}

int apfs_volume_setxattr(struct apfs_volume *vol, uint64_t ino, const char *name, size_t name_len,
                         const void *value, size_t len, uint32_t flags, uint64_t time)
{
    const int fork = name != NULL && is_named(name, name_len, FORK_NAME);
    const int compression = name != NULL && is_named(name, name_len, COMPRESSION_NAME);
    struct attribute a;
    struct stream s;
    struct need need;
    struct apfs_edit *e;
    struct inode *n;
    struct key *k;
    uint32_t inline_most = INLINE_MOST;
    int as_stream;
    int rc = apfs_edit_of(vol, &e);

    if (rc == APFS_ERR_OK)
        rc = name_check(name, name_len);
    if (rc != APFS_ERR_OK)
        return rc;
    if ((value == NULL && len != 0) ||
        (flags & (APFS_XATTR_CREATE | APFS_XATTR_REPLACE)) != flags ||
        flags == (APFS_XATTR_CREATE | APFS_XATTR_REPLACE))
        return APFS_ERR_INVAL;
    if (len > APFS_XATTR_BYTES_MAX)
        return APFS_ERR_NOSPACE;
    if (is_named(name, name_len, FINDER_INFO_NAME) && len != FINDER_INFO_BYTES)
        return APFS_ERR_RANGE;
    if (INLINE_WITH_NAME - name_len < inline_most)
        inline_most = INLINE_WITH_NAME - (uint32_t)name_len;
    if (compression)
        inline_most = COMPRESSION_INLINE_MOST;
    as_stream = fork || len > inline_most;
    n = &e->inode[1];
    k = &e->key[1];
    rc = apfs_inode_load(e, ino, n);
    if (rc == APFS_ERR_OK && fork && apfs_inode_kind(n) != KIND_FILE)
        rc = APFS_ERR_PERM;
    if (rc == APFS_ERR_OK && compression && compressed(n))
        rc = APFS_ERR_PERM;
    if (rc == APFS_ERR_OK)
        rc = apfs_edit_tidy(e);
    if (rc == APFS_ERR_OK)
        rc = apfs_key_xattr(k, ino, name, name_len);
    if (rc == APFS_ERR_OK)
        rc = attribute_load(e, k, &a);
    if (rc != APFS_ERR_OK)
        return rc;
    if (a.exists && flags == APFS_XATTR_CREATE)
        return APFS_ERR_EXIST;
    if (!a.exists && flags == APFS_XATTR_REPLACE)
        return APFS_ERR_NOTFOUND;
    if (is_named(name, name_len, FINDER_INFO_NAME) && all_zero(value, len))
        return a.exists ? apfs_volume_removexattr(vol, ino, name, name_len, time) : APFS_ERR_OK;
    need = need_for(e, &a, as_stream ? blocks_of(e, len) : 0);
    rc = apfs_edit_begin(e, &need);
    if (rc != APFS_ERR_OK)
        return rc;

    apfs_zero(&s, sizeof(s));
    if (as_stream) {
        s.id = apfs_edit_new_id(e);
        s.owner = s.id;
        rc = apfs_stream_write(e, &s, 0, value, len);
        if (rc == APFS_ERR_NOSPACE) {
            /* Too many pieces; nothing has changed. */
            rc = apfs_edit_end(e, APFS_ERR_OK, 0);
            return rc == APFS_ERR_OK ? APFS_ERR_NOSPACE : rc;
        }
        s.written = fork || compression ? len : 0;
    }
    if (rc == APFS_ERR_OK)
        rc = attribute_drop(e, k, &a, time);
    if (as_stream) {
        apfs_zero(e->val, STREAM_VALUE);
        apfs_put_le16(e->val, fork || compression ? XATTR_STREAM : XATTR_STREAM | XATTR_ORDINARY);
        apfs_put_le16(e->val + 2, 8u + DSTREAM_BYTES);
        apfs_stream_to_xattr(e->val, &s);
    }
    else {
        apfs_put_le16(e->val, XATTR_EMBEDDED);
        apfs_put_le16(e->val + 2, (uint16_t)len);
        apfs_copy(e->val + 4, value, len);
    }
    if (rc == APFS_ERR_OK)
        rc = apfs_record_add(e, k, e->val, as_stream ? STREAM_VALUE : (uint32_t)len + 4u);
    if (fork)
        apfs_inode_flag(n, len != 0 ? INODE_FORK : 0, INODE_FORK | INODE_NO_FORK);
    else if (is_named(name, name_len, FINDER_INFO_NAME)) {
        apfs_inode_flag(n, APFS_INODE_HAS_FINDER_INFO, 0);
        /* One that says that nobody is to see the file sets the flag, which stays when the
           information goes (probes H.4). */
        if ((((const uint8_t *)value)[FINDER_FLAGS] & FINDER_INVISIBLE) != 0)
            apfs_put_le32(n->val + I(bsd_flags), apfs_le32(n->val + I(bsd_flags)) | UF_HIDDEN);
    }
    else if (is_named(name, name_len, SECURITY_NAME))
        apfs_inode_flag(n, INODE_SECURITY, 0);
    inode_touched(n, time);
    if (rc == APFS_ERR_OK)
        rc = apfs_inode_store(e, n);
    return apfs_edit_end(e, rc, time);
}

int apfs_volume_write_fork(struct apfs_volume *vol, uint64_t ino, uint64_t offset, const void *buf,
                           size_t len, uint64_t time)
{
    struct attribute a;
    struct need need;
    struct apfs_edit *e;
    struct inode *n;
    struct key *k;
    uint64_t blocks;
    uint64_t at;
    int rc = apfs_edit_of(vol, &e);

    if (rc != APFS_ERR_OK)
        return rc;
    if (buf == NULL && len != 0)
        return APFS_ERR_INVAL;
    if (offset > APFS_XATTR_BYTES_MAX || len > APFS_XATTR_BYTES_MAX - offset)
        return APFS_ERR_NOSPACE;
    n = &e->inode[1];
    k = &e->key[1];
    rc = apfs_inode_load(e, ino, n);
    if (rc == APFS_ERR_OK && apfs_inode_kind(n) != KIND_FILE)
        rc = APFS_ERR_PERM;
    if (rc == APFS_ERR_OK)
        rc = apfs_key_xattr(k, ino, FORK_NAME, sizeof(FORK_NAME) - 1u);
    if (rc == APFS_ERR_OK)
        rc = attribute_load(e, k, &a);
    if (rc == APFS_ERR_OK && a.exists && !a.is_stream)
        rc = APFS_ERR_CORRUPT;
    /* A fork has no holes, and what would fill one is not the work of one change. */
    if (rc == APFS_ERR_OK && offset > (a.exists ? a.s.size : 0))
        rc = APFS_ERR_RANGE;
    /* The blocks that the part is written over are looked at before anything changes: a fork
       with a hole is one that nothing here has made, and is left as it is (ADR-217). */
    for (at = offset; rc == APFS_ERR_OK && a.exists && at < a.s.allocated && at - offset < len;) {
        struct apfs_extent x;

        rc = apfs_stream_extent(e, &a.s, at, &x);
        if (rc == APFS_ERR_OK && x.paddr == 0)
            rc = APFS_ERR_UNSUPPORTED;
        at = x.offset + x.length;
    }
    if (rc != APFS_ERR_OK)
        return rc;
    blocks = blocks_of(e, len == 0 ? 0 : offset + len);
    blocks -= blocks < blocks_of(e, a.s.allocated) ? blocks : blocks_of(e, a.s.allocated);
    a.pieces = 0;
    need = need_for(e, &a, blocks);
    rc = apfs_edit_begin(e, &need);
    if (rc != APFS_ERR_OK)
        return rc;
    if (!a.exists) {
        a.s.id = apfs_edit_new_id(e);
        a.s.owner = a.s.id;
        apfs_put_le16(a.val, XATTR_STREAM);
        apfs_put_le16(a.val + 2, 8u + DSTREAM_BYTES);
    }
    if (len != 0)
        rc = apfs_stream_write(e, &a.s, offset, buf, len);
    if (rc == APFS_ERR_NOSPACE) {
        rc = apfs_edit_end(e, APFS_ERR_OK, 0);
        return rc == APFS_ERR_OK ? APFS_ERR_NOSPACE : rc;
    }
    a.s.written += len;
    apfs_stream_to_xattr(a.val, &a.s);
    if (rc == APFS_ERR_OK)
        rc = apfs_record_set(e, k, a.val, STREAM_VALUE);
    apfs_inode_flag(n, a.s.size != 0 ? INODE_FORK : 0, INODE_FORK | INODE_NO_FORK);
    inode_touched(n, time);
    if (rc == APFS_ERR_OK)
        rc = apfs_inode_store(e, n);
    return apfs_edit_end(e, rc, time);
}

int apfs_volume_removexattr(struct apfs_volume *vol, uint64_t ino, const char *name,
                            size_t name_len, uint64_t time)
{
    struct attribute a;
    struct need need;
    struct apfs_edit *e;
    struct inode *n;
    struct key *k;
    int rc = apfs_edit_of(vol, &e);

    if (rc == APFS_ERR_OK)
        rc = name_check(name, name_len);
    if (rc != APFS_ERR_OK)
        return rc;
    n = &e->inode[1];
    k = &e->key[1];
    rc = apfs_inode_load(e, ino, n);
    if (rc == APFS_ERR_OK && compressed(n) && is_named(name, name_len, COMPRESSION_NAME))
        rc = APFS_ERR_PERM;
    if (rc == APFS_ERR_OK)
        rc = apfs_edit_tidy(e);
    if (rc == APFS_ERR_OK)
        rc = apfs_key_xattr(k, ino, name, name_len);
    if (rc == APFS_ERR_OK)
        rc = attribute_load(e, k, &a);
    if (rc == APFS_ERR_OK && !a.exists)
        rc = APFS_ERR_NOTFOUND;
    if (rc != APFS_ERR_OK)
        return rc;
    need = need_for(e, &a, 0);
    need.kind = NEED_REMOVE;
    rc = apfs_edit_begin(e, &need);
    if (rc != APFS_ERR_OK)
        return rc;
    rc = attribute_drop(e, k, &a, time);
    if (is_named(name, name_len, FORK_NAME))
        apfs_inode_flag(n, INODE_NO_FORK, INODE_FORK);
    else if (is_named(name, name_len, SECURITY_NAME))
        apfs_inode_flag(n, 0, INODE_SECURITY);
    inode_touched(n, time);
    if (rc == APFS_ERR_OK)
        rc = apfs_inode_store(e, n);
    return apfs_edit_end(e, rc, time);
}

int apfs_finder_info_show(struct apfs_edit *e, const struct inode *n)
{
    struct key *k = &e->key[1];
    uint8_t *info = e->data + 4;
    uint32_t len;
    int rc;

    if ((apfs_le64(n->val + I(internal_flags)) & APFS_INODE_HAS_FINDER_INFO) == 0)
        return APFS_ERR_OK;
    rc = apfs_key_xattr(k, n->id, FINDER_INFO_NAME, sizeof(FINDER_INFO_NAME) - 1u);
    if (rc == APFS_ERR_OK)
        rc = apfs_record_get(e, &e->vol->tree, k, e->data, e->vol->block_size, &len);
    if (rc != APFS_ERR_OK)
        return rc == APFS_ERR_NOTFOUND ? APFS_ERR_OK : rc;
    if (len != 4u + FINDER_INFO_BYTES || (apfs_le16(e->data) & XATTR_STREAM) != 0 ||
        (info[FINDER_FLAGS] & FINDER_INVISIBLE) == 0)
        return APFS_ERR_OK;
    info[FINDER_FLAGS] &= (uint8_t)~FINDER_INVISIBLE;
    if (all_zero(info, FINDER_INFO_BYTES))
        return apfs_record_remove(e, k);
    apfs_copy(e->val, e->data, len);
    return apfs_record_set(e, k, e->val, len);
}

/* ---- compressed files ---- */

int apfs_compression_header(struct apfs_edit *e, uint64_t ino, uint64_t *size)
{
    uint8_t header[COMPRESSION_HEADER];
    uint64_t whole;
    size_t got;
    const int rc =
        apfs_volume_readxattr(e->vol, ino, COMPRESSION_NAME, sizeof(COMPRESSION_NAME) - 1u, 0,
                              header, sizeof(header), &got, &whole);

    if (rc != APFS_ERR_OK)
        return rc;
    /* A size that no file can have says nothing, like a header that is none. */
    if (got != sizeof(header) || apfs_le32(header) != COMPRESSION_MAGIC ||
        apfs_le64(header + 8) > (uint64_t)INT64_MAX)
        return APFS_ERR_NOTFOUND;
    *size = apfs_le64(header + 8);
    return APFS_ERR_OK;
}

int apfs_compression_move(struct apfs_edit *e, struct inode *from, uint64_t to)
{
    static const char *const names[] = {COMPRESSION_NAME, FORK_NAME};
    struct key *k = &e->key[1];
    uint32_t i;

    for (i = 0; i < 2; i++) {
        uint32_t len;
        int rc = apfs_key_xattr(k, from->id, names[i], text_length(names[i]));

        if (rc == APFS_ERR_OK)
            rc = apfs_record_get(e, &e->vol->tree, k, e->data, e->vol->block_size, &len);
        if (rc == APFS_ERR_NOTFOUND)
            continue;
        if (rc == APFS_ERR_OK)
            rc = apfs_record_remove(e, k);
        apfs_put_le64(k->b, to | (uint64_t)APFS_XATTR << APFS_JKEY_TYPE_SHIFT);
        if (rc == APFS_ERR_OK)
            rc = apfs_record_add(e, k, e->data, len);
        if (rc != APFS_ERR_OK)
            return rc;
    }
    return APFS_ERR_OK;
}
