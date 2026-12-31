/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * A volume: its object map and trees, and what the records of the file-system tree say of each
 * other. The tree is read once, in order; what a record says of another object is noted and
 * compared at the end.
 */

#include "internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define ROOT_PARENT 1u
#define ROOT_INODE 2u
#define PRIVATE_INODE 3u
#define FIRST_INODE 16u
/* A system volume numbers its own files from here on (probes K.9). */
#define SYSTEM_IDS 0x0fffffff00000000u

#define INODE_FIXED 92u
#define DREC_FIXED 18u
#define FIELD_SIBLING 1u
#define FIELD_NAME 4u
#define FIELD_DSTREAM 8u
#define FIELD_SPARSE 13u
#define DSTREAM_BYTES 40u
#define XATTR_STREAM 1u
#define XATTR_EMBEDDED 2u
#define EXTENT_LENGTH 0x00ffffffffffffffu
#define KIND_UPDATE 2u

#define TYPE_FILE 8u
#define TYPE_DIRECTORY 4u

struct inode {
    uint64_t id;
    uint64_t stream;
    uint64_t size;
    uint64_t allocated;
    uint64_t sparse;
    uint32_t links; /* as the inode says: names, or the entries of a directory */
    uint32_t names; /* found */
    uint32_t entries;
    uint32_t name; /* a sum of the name it says it has */
    uint16_t mode;
    uint8_t walk; /* see check_reach */
    int named;    /* one of its names is that one, in the directory it says */
    int has_stream;
    uint64_t parent;
    int kept; /* it has a name in the private directory */
};

struct name {
    uint64_t parent;
    uint64_t file;
    uint64_t sibling;
    uint32_t hash;
    uint16_t type;
};

struct stream {
    uint64_t id;
    uint64_t end;
    uint64_t holes;
    uint32_t count; /* what its record says, 0 without one */
    uint32_t users; /* inodes that have it */
    uint32_t forks; /* attributes that have it */
};

struct sibling {
    uint64_t file;
    uint64_t id;
    uint64_t parent;
    uint32_t hash;
    int used;
};

/* An attribute that is stored as a stream. */
struct fork {
    uint64_t file;
    uint64_t stream;
    uint64_t size;
    uint64_t allocated;
};

struct run {
    uint64_t paddr;
    uint64_t count;
};

struct edge {
    uint64_t at;
    int change;
};

#define LIST(type)                                                                                 \
    struct {                                                                                       \
        type *e;                                                                                   \
        size_t n;                                                                                  \
        size_t cap;                                                                                \
    }

struct volume {
    const uint8_t *sb;
    struct mappings map;
    int fold;
    int damaged; /* the file-system tree could not be read whole */
    uint64_t most_id;
    LIST(struct inode) inodes;
    LIST(struct name) names;
    LIST(struct stream) streams;
    LIST(struct sibling) links;
    LIST(struct sibling) maps;
    LIST(struct fork) forks;
    LIST(struct run) runs;
    /* The extent-reference tree, against the runs. */
    struct edge *edge;
    size_t edges;
    size_t edge_at;
    int64_t depth;
    uint64_t swept; /* up to this block every reference was looked at */
    uint64_t end;   /* of the extent before */
};

#define ADD(c, list)                                                                               \
    ((list).e = check_grow(c, (list).e, (list).n, &(list).cap, sizeof(*(list).e)),                 \
     memset(&(list).e[(list).n], 0, sizeof(*(list).e)), &(list).e[(list).n++])

/* Finds an element by its id, in a list that the order of the tree has sorted. */
#define FIND(list, field, wanted, out)                                                             \
    do {                                                                                           \
        size_t from_ = 0;                                                                          \
        size_t n_ = (list).n;                                                                      \
        (out) = NULL;                                                                              \
        while (n_ > 0) {                                                                           \
            const size_t half_ = n_ / 2;                                                           \
            if ((list).e[from_ + half_].field < (wanted)) {                                        \
                from_ += half_ + 1;                                                                \
                n_ -= half_ + 1;                                                                   \
            }                                                                                      \
            else {                                                                                 \
                n_ = half_;                                                                        \
            }                                                                                      \
        }                                                                                          \
        if (from_ < (list).n && (list).e[from_].field == (wanted))                                 \
            (out) = &(list).e[from_];                                                              \
    } while (0)

/* ---- the file-system tree ---- */

static int compare_bytes(const uint8_t *a, uint32_t a_len, const uint8_t *b, uint32_t b_len)
{
    const int r = memcmp(a, b, a_len < b_len ? a_len : b_len);

    return r != 0 ? r : a_len < b_len ? -1 : a_len > b_len;
}

static int compare_fs(const uint8_t *a, uint32_t a_len, const uint8_t *b, uint32_t b_len)
{
    uint64_t x;
    uint64_t y;

    if (a_len < 8 || b_len < 8)
        return a_len < b_len ? -1 : a_len > b_len;
    x = apfs_le64(a);
    y = apfs_le64(b);
    if (apfs_jkey_id(x) != apfs_jkey_id(y))
        return apfs_jkey_id(x) < apfs_jkey_id(y) ? -1 : 1;
    if (x != y)
        return x < y ? -1 : 1;
    switch (apfs_jkey_type(x)) {
    case APFS_DIR_REC:
        if (a_len < 12 || b_len < 12)
            break;
        if (apfs_le32(a + 8) != apfs_le32(b + 8))
            return apfs_le32(a + 8) < apfs_le32(b + 8) ? -1 : 1;
        return compare_bytes(a + 12, a_len - 12u, b + 12, b_len - 12u);
    case APFS_XATTR:
        if (a_len < 10 || b_len < 10)
            break;
        return compare_bytes(a + 10, a_len - 10u, b + 10, b_len - 10u);
    case APFS_FILE_EXTENT:
    case APFS_SIBLING_LINK:
        if (a_len < 16 || b_len < 16)
            break;
        if (apfs_le64(a + 8) != apfs_le64(b + 8))
            return apfs_le64(a + 8) < apfs_le64(b + 8) ? -1 : 1;
        return 0;
    default:
        break;
    }
    return compare_bytes(a + 8, a_len - 8u, b + 8, b_len - 8u);
}

/* Finds an extended field. Returns 0 when the fields as a whole are not sound. */
static int fields(const uint8_t *p, uint32_t len, uint32_t wanted, const uint8_t **data,
                  uint32_t *data_len)
{
    uint32_t count;
    uint32_t at;
    uint32_t i;

    *data = NULL;
    *data_len = 0;
    if (len == 0)
        return 1;
    if (len < 4)
        return 0;
    count = apfs_le16(p);
    at = 4u + 4u * count;
    if (at > len || apfs_le16(p + 2) != len - at)
        return 0;
    for (i = 0; i < count; i++) {
        const uint8_t *f = p + 4u + 4u * i;
        const uint32_t size = apfs_le16(f + 2);
        const uint32_t room = (size + 7u) & ~7u;

        if (room > len - at)
            return 0;
        if (f[0] == wanted) {
            *data = p + at;
            *data_len = size;
        }
        at += room;
    }
    return at == len;
}

static int is_string(const uint8_t *p, uint32_t len)
{
    return len >= 2 && p[len - 1u] == 0 && memchr(p, 0, len - 1u) == NULL;
}

static void note_id(struct volume *v, uint64_t id)
{
    if (id > v->most_id && id < SYSTEM_IDS)
        v->most_id = id;
}

#define BAD(what)                                                                                  \
    do {                                                                                           \
        check_error(c, "(oid 0x%llx) apfs_root: %s", (unsigned long long)id, what);                \
        return;                                                                                    \
    } while (0)

static void inode_record(struct check *c, struct volume *v, uint64_t id, const uint8_t *val,
                         uint32_t len)
{
    const uint8_t *data;
    uint32_t data_len;
    struct inode *n;
    uint32_t kind;

    if (len < INODE_FIXED || !fields(val + INODE_FIXED, len - INODE_FIXED, 0, &data, &data_len))
        BAD("inode: invalid extended fields");
    n = ADD(c, v->inodes);
    n->id = id;
    n->parent = apfs_le64(val);
    n->stream = apfs_le64(val + 8);
    n->links = apfs_le32(val + offsetof(struct apfs_inode_val, nchildren));
    n->mode = apfs_le16(val + offsetof(struct apfs_inode_val, mode));
    note_id(v, id);
    kind = n->mode >> 12;
    if (kind != 1 && kind != 2 && kind != 4 && kind != 6 && kind != 8 && kind != 10 && kind != 12)
        BAD("inode: invalid mode");
    (void)fields(val + INODE_FIXED, len - INODE_FIXED, FIELD_NAME, &data, &data_len);
    if (data != NULL && !is_string(data, data_len))
        BAD("inode: invalid name");
    if (data != NULL)
        n->name = apfs_crc32c(data, data_len - 1u);
    (void)fields(val + INODE_FIXED, len - INODE_FIXED, FIELD_SPARSE, &data, &data_len);
    if (data != NULL && data_len == 8)
        n->sparse = apfs_le64(data);
    (void)fields(val + INODE_FIXED, len - INODE_FIXED, FIELD_DSTREAM, &data, &data_len);
    if (data == NULL)
        return;
    if (data_len != DSTREAM_BYTES)
        BAD("inode: invalid data stream");
    n->has_stream = 1;
    n->size = apfs_le64(data);
    n->allocated = apfs_le64(data + 8);
}

static void name_record(struct check *c, struct volume *v, uint64_t id, const uint8_t *key,
                        uint32_t key_len, const uint8_t *val, uint32_t len)
{
    const uint8_t *data;
    uint32_t data_len;
    uint32_t hash;
    struct name *n;

    if (key_len < 14 || (apfs_le32(key + 8) & APFS_DREC_LEN_MASK) != key_len - 12u ||
        !is_string(key + 12, key_len - 12u))
        BAD("drec: invalid name");
    if (apfs_name_hash_utf8(key + 12, key_len - 13u, v->fold, &hash) != APFS_ERR_OK)
        BAD("drec: the name is not UTF-8");
    if ((apfs_le32(key + 8) & APFS_DREC_HASH_MASK) != hash << APFS_DREC_HASH_SHIFT)
        check_repairable(c, "(oid 0x%llx) apfs_root: drec: invalid name hash",
                         (unsigned long long)id);
    if (len < DREC_FIXED ||
        !fields(val + DREC_FIXED, len - DREC_FIXED, FIELD_SIBLING, &data, &data_len) ||
        (data != NULL && data_len != 8))
        BAD("drec: invalid extended fields");
    n = ADD(c, v->names);
    n->parent = id;
    n->file = apfs_le64(val);
    n->type = apfs_le16(val + 16) & 15u;
    n->sibling = data != NULL ? apfs_le64(data) : 0;
    n->hash = apfs_crc32c(key + 12, key_len - 13u);
}

static void attribute_record(struct check *c, struct volume *v, uint64_t id, const uint8_t *key,
                             uint32_t key_len, const uint8_t *val, uint32_t len)
{
    struct fork *f;
    uint32_t flags;

    if (key_len < 12 || apfs_le16(key + 8) != key_len - 10u || !is_string(key + 10, key_len - 10u))
        BAD("xattr: invalid name");
    if (len < 4 || apfs_le16(val + 2) != len - 4u)
        BAD("xattr: invalid length");
    flags = apfs_le16(val);
    if (((flags & XATTR_STREAM) != 0) == ((flags & XATTR_EMBEDDED) != 0))
        BAD("xattr: invalid flags");
    if ((flags & XATTR_STREAM) == 0)
        return;
    if (len != 4u + 8u + DSTREAM_BYTES)
        BAD("xattr: invalid data stream");
    f = ADD(c, v->forks);
    f->file = id;
    f->stream = apfs_le64(val + 4);
    f->size = apfs_le64(val + 12);
    f->allocated = apfs_le64(val + 20);
}

static struct stream *stream_of(struct check *c, struct volume *v, uint64_t id)
{
    struct stream *s;

    if (v->streams.n > 0 && v->streams.e[v->streams.n - 1].id == id)
        return &v->streams.e[v->streams.n - 1];
    note_id(v, id);
    s = ADD(c, v->streams);
    s->id = id;
    return s;
}

static void extent_record(struct check *c, struct volume *v, uint64_t id, const uint8_t *key,
                          uint32_t key_len, const uint8_t *val, uint32_t len)
{
    struct stream *s;
    struct run *r;
    uint64_t bytes;
    uint64_t paddr;

    if (key_len != 16 || len != 24)
        BAD("file extent: invalid record");
    bytes = apfs_le64(val) & EXTENT_LENGTH;
    paddr = apfs_le64(val + 8);
    s = stream_of(c, v, id);
    if (bytes == 0 || bytes % c->bs != 0 || bytes > INT64_MAX - s->end)
        BAD("file extent: invalid length");
    if (apfs_le64(key + 8) != s->end)
        BAD(apfs_le64(key + 8) < s->end ? "file extent: overlaps the one before"
                                        : "file extent: a gap before it");
    s->end += bytes;
    if (paddr == 0) {
        s->holes += bytes;
        return;
    }
    if (paddr >= c->blocks || bytes / c->bs > c->blocks - paddr)
        BAD("file extent: outside the container");
    r = ADD(c, v->runs);
    r->paddr = paddr;
    r->count = bytes / c->bs;
}

static void fs_record(struct check *c, void *arg, const uint8_t *key, uint32_t key_len,
                      const uint8_t *val, uint32_t len)
{
    struct volume *v = arg;
    struct sibling *s;
    uint64_t id;

    if (key_len < 8 || val == NULL) {
        check_error(c, "apfs_root: invalid record");
        return;
    }
    id = apfs_jkey_id(apfs_le64(key));
    switch (apfs_jkey_type(apfs_le64(key))) {
    case APFS_INODE:
        inode_record(c, v, id, val, len);
        break;
    case APFS_DIR_REC:
        name_record(c, v, id, key, key_len, val, len);
        break;
    case APFS_XATTR:
        attribute_record(c, v, id, key, key_len, val, len);
        break;
    case APFS_FILE_EXTENT:
        extent_record(c, v, id, key, key_len, val, len);
        break;
    case APFS_DSTREAM_ID:
        if (key_len != 8 || len != 4 || apfs_le32(val) == 0)
            BAD("dstream id: invalid record");
        stream_of(c, v, id)->count = apfs_le32(val);
        break;
    case APFS_SIBLING_LINK:
        if (key_len != 16 || len < 12 || apfs_le16(val + 8) != len - 10u ||
            !is_string(val + 10, len - 10u))
            BAD("sibling link: invalid record");
        s = ADD(c, v->links);
        s->file = id;
        s->id = apfs_le64(key + 8);
        s->parent = apfs_le64(val);
        s->hash = apfs_crc32c(val + 10, len - 11u);
        note_id(v, s->id);
        break;
    case APFS_SIBLING_MAP:
        if (key_len != 8 || len != 8)
            BAD("sibling map: invalid record");
        s = ADD(c, v->maps);
        s->id = id;
        s->file = apfs_le64(val);
        note_id(v, id);
        break;
    case APFS_CRYPTO_STATE:
    case APFS_DIR_STATS:
        note_id(v, id);
        break;
    default:
        BAD("a record of an unknown type");
    }
}

static int fs_node(struct check *c, void *arg, uint64_t oid, uint64_t *paddr)
{
    struct volume *v = arg;
    struct mapping *m = check_mapping(&v->map, oid, c->xid);

    if (m == NULL || m->size != c->bs || m->used)
        return 0; /* a node has one parent */
    m->used = 1;
    *paddr = m->paddr;
    return 1;
}

/* ---- what the records say of each other ---- */

static void check_names(struct check *c, struct volume *v)
{
    size_t i;

    for (i = 0; i < v->names.n; i++) {
        const struct name *n = &v->names.e[i];
        struct inode *file;
        struct inode *parent;
        struct sibling *m;

        FIND(v->inodes, id, n->file, file);
        FIND(v->inodes, id, n->parent, parent);
        if (file == NULL) {
            check_error(c, "(oid 0x%llx) apfs_root: drec: its inode 0x%llx does not exist",
                        (unsigned long long)n->parent, (unsigned long long)n->file);
            continue;
        }
        if (n->type != file->mode >> 12)
            check_error(c, "(oid 0x%llx) apfs_root: drec: type %u of inode 0x%llx, which has %u",
                        (unsigned long long)n->parent, n->type, (unsigned long long)n->file,
                        file->mode >> 12);
        if (parent != NULL)
            parent->entries++;
        else if (n->parent != ROOT_PARENT)
            check_error(c, "(oid 0x%llx) apfs_root: drec: its directory does not exist",
                        (unsigned long long)n->parent);
        if (n->parent == PRIVATE_INODE)
            file->kept = 1;
        else
            file->names++;
        if (n->parent == file->parent && n->hash == file->name)
            file->named = 1;
        if (n->sibling == 0)
            continue;
        FIND(v->maps, id, n->sibling, m);
        if (m == NULL || m->file != n->file || m->used) {
            check_error(c, "(oid 0x%llx) apfs_root: sibling map: invalid for a name of 0x%llx",
                        (unsigned long long)n->sibling, (unsigned long long)n->file);
            continue;
        }
        m->used = 1;
        m->parent = n->parent;
        m->hash = n->hash;
    }
}

static void check_siblings(struct check *c, struct volume *v)
{
    size_t i;

    for (i = 0; i < v->links.n; i++) {
        const struct sibling *l = &v->links.e[i];
        struct sibling *m;

        FIND(v->maps, id, l->id, m);
        if (m == NULL || !m->used || m->used == 2 || m->file != l->file || m->parent != l->parent ||
            m->hash != l->hash)
            check_error(c, "(oid 0x%llx) apfs_root: sibling link 0x%llx: no such name",
                        (unsigned long long)l->file, (unsigned long long)l->id);
        else
            m->used = 2;
    }
    for (i = 0; i < v->maps.n; i++) {
        if (v->maps.e[i].used != 2)
            check_error(c, "(oid 0x%llx) apfs_root: sibling map: without a name or a link",
                        (unsigned long long)v->maps.e[i].id);
    }
}

static void check_stream(struct check *c, uint64_t id, const char *what, const struct stream *s,
                         uint64_t size, uint64_t allocated)
{
    const uint64_t end = s != NULL ? s->end : 0;

    if (size > end)
        check_error(c, "(oid 0x%llx) apfs_root: %s: %llu bytes, but extents for %llu",
                    (unsigned long long)id, what, (unsigned long long)size,
                    (unsigned long long)end);
    else if (allocated != end)
        check_error(c, "(oid 0x%llx) apfs_root: %s: invalid alloced_size (%llu, expected %llu)",
                    (unsigned long long)id, what, (unsigned long long)allocated,
                    (unsigned long long)end);
}

static void check_streams(struct check *c, struct volume *v)
{
    struct stream *s;
    size_t i;

    for (i = 0; i < v->inodes.n; i++) {
        const struct inode *n = &v->inodes.e[i];

        if (!n->has_stream)
            continue;
        FIND(v->streams, id, n->stream, s);
        check_stream(c, n->id, "inode", s, n->size, n->allocated);
        if (s != NULL) {
            s->users++;
            if (s->holes != n->sparse)
                check_error(c,
                            "(oid 0x%llx) apfs_root: inode: invalid sparse bytes (%llu, expected "
                            "%llu)",
                            (unsigned long long)n->id, (unsigned long long)n->sparse,
                            (unsigned long long)s->holes);
        }
    }
    for (i = 0; i < v->forks.n; i++) {
        const struct fork *f = &v->forks.e[i];

        FIND(v->streams, id, f->stream, s);
        check_stream(c, f->file, "xattr", s, f->size, f->allocated);
        if (s != NULL)
            s->forks++;
    }
    for (i = 0; i < v->streams.n; i++) {
        s = &v->streams.e[i];
        if (s->users + s->forks == 0)
            check_error(c, "(oid 0x%llx) apfs_root: dstream: nothing uses it",
                        (unsigned long long)s->id);
        else if (s->users != s->count || s->forks > 1 || (s->forks != 0 && s->users != 0))
            (s->forks == 0 && s->users < s->count ? check_repairable : check_error)(
                c, "(oid 0x%llx) apfs_root: dstream id: invalid refcnt (%u, expected %u)",
                (unsigned long long)s->id, s->count, s->users);
    }
}

/* Whether the way up from every directory ends at the root: a ring of directories has names, but no
   path leads there. The parent of a directory is the one that its inode says, held to its name. */
static void check_reach(struct check *c, struct volume *v)
{
    enum { UNSEEN, ON_THE_WAY, DONE };
    size_t i;

    for (i = 0; i < v->inodes.n; i++) {
        struct inode *n = &v->inodes.e[i];
        struct inode *at = n;

        if (n->mode >> 12 != TYPE_DIRECTORY)
            continue;
        while (at != NULL && at->walk == UNSEEN) {
            const uint64_t up = at->parent;

            at->walk = ON_THE_WAY;
            FIND(v->inodes, id, up, at);
        }
        if (at != NULL && at->walk == ON_THE_WAY)
            check_error(c, "(oid 0x%llx) apfs_root: inode: a directory in a ring of them",
                        (unsigned long long)at->id);
        for (at = n; at != NULL && at->walk == ON_THE_WAY;) {
            const uint64_t up = at->parent;

            at->walk = DONE;
            FIND(v->inodes, id, up, at);
        }
    }
}

static void check_counter(struct check *c, const struct volume *v, size_t at, const char *name,
                          uint64_t found)
{
    if (apfs_le64(v->sb + at) != found)
        check_warning(c, "apfs: invalid %s (%llu, expected %llu)", name,
                      (unsigned long long)apfs_le64(v->sb + at), (unsigned long long)found);
}

static void check_inodes(struct check *c, struct volume *v)
{
    uint64_t counts[4] = {0, 0, 0, 0}; /* files, directories, symbolic links, others */
    size_t i;

    for (i = 0; i < v->inodes.n; i++) {
        const struct inode *n = &v->inodes.e[i];
        const uint32_t kind = n->mode >> 12;
        const uint32_t found = kind == TYPE_DIRECTORY ? n->entries : n->names;

        if (n->id > PRIVATE_INODE)
            counts[kind == TYPE_FILE ? 0 : kind == TYPE_DIRECTORY ? 1 : kind == 10 ? 2 : 3]++;
        if (n->names == 0 && !n->kept)
            check_error(c, "(oid 0x%llx) apfs_root: inode: no name leads to it",
                        (unsigned long long)n->id);
        if (n->names != 0 && !n->named)
            check_error(c, "(oid 0x%llx) apfs_root: inode: it has not the name or parent it says",
                        (unsigned long long)n->id);
        if (kind == TYPE_DIRECTORY && n->names > 1)
            check_error(c, "(oid 0x%llx) apfs_root: inode: a directory with %u names",
                        (unsigned long long)n->id, n->names);
        if (n->links != found)
            check_error(c, "(oid 0x%llx) apfs_root: inode: invalid %s (%u, expected %u)",
                        (unsigned long long)n->id, kind == TYPE_DIRECTORY ? "nchildren" : "nlink",
                        n->links, found);
        if (kind != TYPE_DIRECTORY && n->entries != 0)
            check_error(c, "(oid 0x%llx) apfs_root: inode: not a directory, but it has entries",
                        (unsigned long long)n->id);
    }
    c->result->files += v->inodes.n;
    check_counter(c, v, FS(apfs_num_files), "apfs_num_files", counts[0]);
    check_counter(c, v, FS(apfs_num_directories), "apfs_num_directories", counts[1]);
    check_counter(c, v, FS(apfs_num_symlinks), "apfs_num_symlinks", counts[2]);
    check_counter(c, v, FS(apfs_num_other_fsobjects), "apfs_num_other_fsobjects", counts[3]);
    if (apfs_le64(v->sb + FS(apfs_next_obj_id)) <= v->most_id)
        check_error(c, "apfs: invalid apfs_next_obj_id (0x%llx, but 0x%llx is in use)",
                    (unsigned long long)apfs_le64(v->sb + FS(apfs_next_obj_id)),
                    (unsigned long long)v->most_id);
}

/* ---- the extent-reference tree ---- */

static int by_edge(const void *a, const void *b)
{
    const struct edge *x = a;
    const struct edge *y = b;

    if (x->at != y->at)
        return x->at < y->at ? -1 : 1;
    return x->change - y->change;
}

static void sort_runs(struct check *c, struct volume *v)
{
    size_t i;

    v->edge = check_alloc(c, 2 * v->runs.n * sizeof(*v->edge));
    for (i = 0; i < v->runs.n; i++) {
        const struct run *r = &v->runs.e[i];

        v->edge[2 * i] = (struct edge){r->paddr, 1};
        v->edge[2 * i + 1] = (struct edge){r->paddr + r->count, -1};
    }
    v->edges = 2 * v->runs.n;
    qsort(v->edge, v->edges, sizeof(*v->edge), by_edge);
}

/* The blocks from where the last call stopped up to `to` have this many users, all of them. */
static void sweep(struct check *c, struct volume *v, uint64_t to, int64_t expected)
{
    while (v->swept < to) {
        uint64_t next = to;

        while (v->edge_at < v->edges && v->edge[v->edge_at].at <= v->swept)
            v->depth += v->edge[v->edge_at++].change;
        if (v->edge_at < v->edges && v->edge[v->edge_at].at < to)
            next = v->edge[v->edge_at].at;
        if (v->depth != expected) {
            if (expected == 0)
                check_error(c, "extentref tree: block 0x%llx is in a file, but not in the tree",
                            (unsigned long long)v->swept);
            else
                (v->depth != 0 && v->depth < expected ? check_repairable : check_error)(
                    c, "extentref tree: block 0x%llx: invalid refcnt (%lld, expected %lld)",
                    (unsigned long long)v->swept, (long long)expected, (long long)v->depth);
        }
        v->swept = next;
    }
}

static int compare_id(const uint8_t *a, uint32_t a_len, const uint8_t *b, uint32_t b_len)
{
    if (a_len < 8 || b_len < 8)
        return a_len < b_len ? -1 : a_len > b_len;
    return compare_fs(a, a_len, b, b_len);
}

static void reference_record(struct check *c, void *arg, const uint8_t *key, uint32_t key_len,
                             const uint8_t *val, uint32_t len)
{
    struct volume *v = arg;
    uint64_t paddr;
    uint64_t count;

    if (key_len != 8 || val == NULL || len != 20 || apfs_jkey_type(apfs_le64(key)) != APFS_EXTENT) {
        check_error(c, "extentref tree: invalid record");
        return;
    }
    paddr = apfs_jkey_id(apfs_le64(key));
    count = apfs_jkey_id(apfs_le64(val));
    if (paddr < v->end) {
        check_error(c, "extentref tree: the extent at 0x%llx overlaps the one before",
                    (unsigned long long)paddr);
        return;
    }
    if (apfs_jkey_type(apfs_le64(val)) == KIND_UPDATE)
        return; /* it belongs to a snapshot's tree */
    c->usage.now = &c->usage.data;
    paddr = check_claim(c, "extentref tree", paddr, count) ? paddr : UINT64_MAX;
    c->usage.now = &c->usage.extents_tree;
    if (paddr == UINT64_MAX)
        return;
    v->end = paddr + count;
    if (v->edge == NULL)
        return;
    sweep(c, v, paddr, 0);
    sweep(c, v, paddr + count, (int32_t)apfs_le32(val + 16));
}

static void snapshot_record(struct check *c, void *arg, const uint8_t *key, uint32_t key_len,
                            const uint8_t *val, uint32_t len)
{
    (void)arg;
    (void)key;
    (void)key_len;
    (void)val;
    (void)len;
    /* No image with a snapshot was ever seen (probes G), so nothing is known to compare with. */
    c->unavailable = 1;
}

/* ---- a volume ---- */

/* A name with a version behind it: "newfs_apfs (2632.80.1.0.1)". */
static void tool_name(char out[APFS_MODIFIED_NAMELEN + 1], const uint8_t *from)
{
    memcpy(out, from, APFS_MODIFIED_NAMELEN);
    out[APFS_MODIFIED_NAMELEN] = '\0';
}

static int check_mapped(struct check *c, struct volume *v)
{
    size_t i;
    int ok = 1;

    for (i = 0; i < v->map.n; i++)
        ok &= check_claim(c, "om", v->map.m[i].paddr, v->map.m[i].size / c->bs);
    return ok;
}

static void free_volume(struct volume *v)
{
    free(v->map.m);
    free(v->inodes.e);
    free(v->names.e);
    free(v->streams.e);
    free(v->links.e);
    free(v->maps.e);
    free(v->forks.e);
    free(v->runs.e);
    free(v->edge);
}

void check_volume(struct check *c, const uint8_t *sb, uint32_t number)
{
    const uint64_t features = apfs_le64(sb + FS(apfs_incompatible_features));
    const int locked = (apfs_le64(sb + FS(apfs_fs_flags)) & APFS_FS_UNENCRYPTED) == 0;
    const uint32_t errors = c->result->errors;
    const uint32_t repairs = c->result->repairs;
    const uint8_t *id = sb + FS(apfs_vol_uuid);
    char formatted[APFS_MODIFIED_NAMELEN + 1];
    char modified[APFS_MODIFIED_NAMELEN + 1];
    char volume_name[sizeof(((struct apfs_apfs_superblock *)0)->apfs_volname) + 1];
    char uuid[37];
    struct volume v = {.sb = sb, .fold = (features & APFS_INCOMPAT_CASE_INSENSITIVE) != 0};
    struct check_tree snaps = {.what = "snap_meta_tree",
                               .storage = APFS_OBJ_PHYSICAL,
                               .subtype = APFS_TYPE_SNAPMETATREE,
                               .claim = 1,
                               .compare = compare_fs,
                               .record = snapshot_record};
    struct check_tree files = {.what = "apfs_root",
                               .storage = APFS_OBJ_VIRTUAL,
                               .subtype = APFS_TYPE_FSTREE,
                               .find = fs_node,
                               .compare = compare_fs,
                               .record = fs_record,
                               .arg = &v};
    struct check_tree extents = {.what = "extentref tree",
                                 .storage = APFS_OBJ_PHYSICAL,
                                 .subtype = APFS_TYPE_BLOCKREFTREE,
                                 .claim = 1,
                                 .compare = compare_id,
                                 .record = reference_record,
                                 .arg = &v};
    char name[256];
    uint32_t snapshots = 0;
    size_t i;
    int mapped;

    snprintf(name, sizeof(name), "%s%u", c->options->volumes, number);
    snprintf(uuid, sizeof(uuid),
             "%02X%02X%02X%02X-%02X%02X-%02X%02X-%02X%02X-%02X%02X%02X%02X%02X%02X", id[0], id[1],
             id[2], id[3], id[4], id[5], id[6], id[7], id[8], id[9], id[10], id[11], id[12], id[13],
             id[14], id[15]);
    tool_name(formatted, sb + FS(apfs_formatted_by));
    tool_name(modified, sb + FS(apfs_modified_by));
    memcpy(volume_name, sb + FS(apfs_volname), sizeof(volume_name) - 1);
    volume_name[sizeof(volume_name) - 1] = '\0';

    check_say(c, SAY_VOLUME, name);
    check_say(c, SAY_VOLUME_SUPERBLOCK);
    check_say(c, SAY_VOLUME_MADE_BY, volume_name, formatted, modified);
    if (apfs_le32(sb + FS(apfs_fs_index)) != number - 1u)
        check_error(c, "apfs: invalid apfs_fs_index (%u, expected %u)",
                    apfs_le32(sb + FS(apfs_fs_index)), number - 1u);
    if (apfs_le32(sb + FS(apfs_root_tree_type)) != (APFS_OBJ_VIRTUAL | APFS_TYPE_BTREE) ||
        (features & ~(uint64_t)(APFS_INCOMPAT_READABLE | APFS_INCOMPAT_ENC_ROLLED)) != 0) {
        check_error(c, "apfs: incompatible features 0x%llx are not supported",
                    (unsigned long long)features);
        c->unavailable = 1;
        check_say(c, SAY_VOLUME_INCOMPLETE, name, uuid);
        return;
    }
    if (c->options->quick)
        return;
    if (apfs_le64(sb + FS(apfs_er_state_oid)) != 0 || apfs_le64(sb + FS(apfs_num_snapshots)) != 0)
        c->unavailable = 1;

    c->encrypted |= locked;
    check_say(c, SAY_OMAP);
    c->usage.now = &c->usage.omap;
    mapped = check_omap(c, "om", apfs_le64(sb + FS(apfs_omap_oid)), &v.map, &snapshots);
    c->usage.now = &c->usage.files_tree;
    mapped &= check_mapped(c, &v);
    if (!mapped)
        check_say(c, SAY_BAD_OMAP);
    check_say(c, SAY_SNAPSHOT_TREE);
    c->usage.now = &c->usage.volume;
    if (!check_tree(c, &snaps, apfs_le64(sb + FS(apfs_snap_meta_tree_oid))))
        check_say(c, SAY_BAD_SNAPSHOT_TREE);
    check_say(c, SAY_SNAPSHOTS);
    if (locked && c->options->metadata_only) {
        check_say(c, SAY_FILES);
    }
    else if (locked) {
        check_error(c, "failed to enable crypto I/O mode for container %s", c->options->device);
        c->locked = 1;
    }
    else {
        check_say(c, SAY_FILES);
        if (!check_tree(c, &files, apfs_le64(sb + FS(apfs_root_tree_oid)))) {
            check_say(c, SAY_BAD_FILES);
            v.damaged = 1;
        }
        else {
            check_names(c, &v);
            check_siblings(c, &v);
            check_streams(c, &v);
            check_inodes(c, &v);
            check_reach(c, &v);
        }
    }
    check_say(c, SAY_EXTENTS);
    c->usage.now = &c->usage.extents_tree;
    if (!locked && !v.damaged && snapshots == 0)
        sort_runs(c, &v);
    if (!check_tree(c, &extents, apfs_le64(sb + FS(apfs_extentref_tree_oid))))
        check_say(c, SAY_BAD_EXTENTS);
    else if (v.edge != NULL)
        sweep(c, &v, c->blocks, 0);
    check_say(c, SAY_VOLUME_SPACE);
    for (i = 0; !locked && !v.damaged && snapshots == 0 && i < v.map.n; i++) {
        if (!v.map.m[i].used)
            check_error(c, "om: nothing uses the object 0x%llx",
                        (unsigned long long)v.map.m[i].oid);
    }
    free_volume(&v);
    if (c->result->errors != errors)
        check_say(c, SAY_VOLUME_CORRUPT, name, uuid);
    else if (c->result->repairs != repairs)
        check_say(c, SAY_VOLUME_REPAIR, name, uuid);
    else
        check_say(c, SAY_VOLUME_OK, name, uuid);
}
