/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "inspect.h"

#include <apfs/disk.h>
#include <apfs/fletcher.h>
#include <apfs/types.h>

#include <stdarg.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define BLOCK 4096u
#define HEADER 32u
#define NODE_DATA 56u
#define ROOT_INFO 40u
#define NODE_ROOT 1u
#define NODE_LEAF 2u
#define NODE_FIXED 4u
#define MAX_DEPTH 8u
#define GHOST 0xffffu
#define MAX_MAPPED 64u
#define MAX_CIBS 64u
#define CHECKPOINT_LAST 1u

#define NX(field) offsetof(struct apfs_nx_superblock, field)
#define FS(field) offsetof(struct apfs_apfs_superblock, field)

struct mapped {
    uint64_t oid;
    uint64_t paddr;
    uint32_t type;
    uint32_t subtype;
    uint32_t size;
};

struct inspector {
    const uint8_t *image;
    uint64_t blocks;
    uint8_t *claimed; /* one bit for each block, and one for each block of the pool */
    uint8_t *extents; /* the blocks in the extent-reference trees */
    uint64_t pool_base;
    uint64_t pool_blocks;
    uint8_t *pool_claimed;
    struct mapped map[MAX_MAPPED];
    uint32_t mapped;
    struct inspection *out;
};

struct inspector *inspector_new(uint64_t blocks)
{
    struct inspector *s = calloc(1, sizeof(*s));

    if (s == NULL)
        exit(2);
    s->blocks = blocks;
    s->claimed = malloc(blocks / 8u + 1u);
    s->extents = malloc(blocks / 8u + 1u);
    s->pool_claimed = malloc(blocks / 8u + 1u);
    if (s->claimed == NULL || s->extents == NULL || s->pool_claimed == NULL)
        exit(2);
    return s;
}

void inspector_free(struct inspector *s)
{
    if (s == NULL)
        return;
    free(s->claimed);
    free(s->extents);
    free(s->pool_claimed);
    free(s);
}

static uint16_t get16(const uint8_t *p)
{
    return (uint16_t)(p[0] | p[1] << 8);
}

static uint32_t get32(const uint8_t *p)
{
    return get16(p) | (uint32_t)get16(p + 2) << 16;
}

static uint64_t get64(const uint8_t *p)
{
    return get32(p) | (uint64_t)get32(p + 4) << 32;
}

/* Remembers the first problem; always 0, for the caller to return. */
__attribute__((format(printf, 2, 3))) static int wrong(struct inspector *s, const char *format, ...)
{
    va_list args;

    if (s->out->problem[0] == '\0') {
        va_start(args, format);
        vsnprintf(s->out->problem, sizeof(s->out->problem), format, args);
        va_end(args);
    }
    return 0;
}

static uint64_t mix(uint64_t h, const uint8_t *p, size_t n)
{
    for (; n >= 8; n -= 8, p += 8)
        h = ((h ^ get64(p)) * 0x9e3779b97f4a7c15u) ^ h >> 29;
    for (; n > 0; n--, p++)
        h = ((h ^ *p) * 0x9e3779b97f4a7c15u) ^ h >> 29;
    return h;
}

static void digest(struct inspector *s, const uint8_t *p, size_t n)
{
    s->out->digest = mix(s->out->digest, p, n);
    s->out->metadata = mix(s->out->metadata, p, n);
}

static int bit(const uint8_t *bits, uint64_t i)
{
    return bits[i / 8u] >> (i % 8u) & 1;
}

static int claim(struct inspector *s, uint64_t paddr, uint64_t count, const char *what)
{
    uint64_t i;

    if (count == 0 || paddr >= s->blocks || count > s->blocks - paddr)
        return wrong(s, "%s: blocks %llu+%llu are not in the container", what,
                     (unsigned long long)paddr, (unsigned long long)count);
    for (i = paddr; i < paddr + count; i++) {
        if (bit(s->claimed, i))
            return wrong(s, "%s: block %llu has another use", what, (unsigned long long)i);
        s->claimed[i / 8u] |= (uint8_t)(1u << (i % 8u));
    }
    return 1;
}

static int claim_pool(struct inspector *s, uint64_t paddr, uint64_t count, const char *what)
{
    uint64_t i;

    if (count == 0 || paddr < s->pool_base || paddr - s->pool_base >= s->pool_blocks ||
        count > s->pool_blocks - (paddr - s->pool_base))
        return wrong(s, "%s: block %llu is not in the pool", what, (unsigned long long)paddr);
    for (i = paddr - s->pool_base; count > 0; i++, count--) {
        if (bit(s->pool_claimed, i))
            return wrong(s, "%s: pool block %llu has another use", what, (unsigned long long)i);
        s->pool_claimed[i / 8u] |= (uint8_t)(1u << (i % 8u));
    }
    return 1;
}

/* An object with the right checksum, id, type and an xid that the checkpoint can know. */
static const uint8_t *object(struct inspector *s, uint64_t paddr, uint32_t size, uint64_t oid,
                             uint32_t type, const char *what)
{
    const uint8_t *b;

    if (paddr >= s->blocks || size / BLOCK > s->blocks - paddr) {
        wrong(s, "%s: block %llu is not in the container", what, (unsigned long long)paddr);
        return NULL;
    }
    b = s->image + paddr * BLOCK;
    if (get64(b) != apfs_fletcher64(b, size))
        wrong(s, "%s: block %llu: checksum", what, (unsigned long long)paddr);
    else if (get64(b + 8) != oid)
        wrong(s, "%s: block %llu: object id", what, (unsigned long long)paddr);
    else if ((get32(b + 24) & APFS_OBJ_TYPE_MASK) != type)
        wrong(s, "%s: block %llu: type 0x%x", what, (unsigned long long)paddr, get32(b + 24));
    else if (get64(b + 16) == 0 || get64(b + 16) > s->out->xid)
        wrong(s, "%s: block %llu: xid %llu", what, (unsigned long long)paddr,
              (unsigned long long)get64(b + 16));
    else {
        digest(s, b, size);
        return b;
    }
    return NULL;
}

/* ---- trees ---- */

struct tree {
    const char *what;
    uint32_t subtype;
    uint32_t key; /* of fixed-size records */
    uint32_t val;
    /* Where a child is; NULL when its id is its address. */
    int (*find)(struct inspector *s, const struct tree *t, uint64_t oid, uint64_t *paddr);
    uint64_t find_root; /* the object map's tree, for find */
    int (*record)(struct inspector *s, const struct tree *t, const uint8_t *key, uint32_t key_len,
                  const uint8_t *val, uint32_t val_len, void *arg);
    void *arg;
    int not_content; /* its nodes are in the checkpoint's data area */
    uint64_t nodes;
    uint64_t records;
};

static int node_record(struct inspector *s, const struct tree *t, const uint8_t *b, uint32_t i,
                       const uint8_t **key, uint32_t *key_len, const uint8_t **val,
                       uint32_t *val_len)
{
    const uint16_t flags = get16(b + 32);
    const uint32_t end = BLOCK - ((flags & NODE_ROOT) != 0 ? ROOT_INFO : 0u);
    const uint32_t toc = NODE_DATA + get16(b + 40);
    const uint32_t keys = toc + get16(b + 42);
    const uint32_t entry = (flags & NODE_FIXED) != 0 ? 4u : 8u;
    const uint8_t *e = b + toc + i * entry;
    uint32_t at;
    uint32_t back;

    if (toc + (i + 1u) * entry > keys || keys > end)
        return wrong(s, "%s: table of contents", t->what);
    at = get16(e);
    if (entry == 4u) {
        back = get16(e + 2);
        *key_len = t->key;
        *val_len = (flags & NODE_LEAF) != 0 ? t->val : 8u;
    }
    else {
        *key_len = get16(e + 2);
        back = get16(e + 4);
        *val_len = get16(e + 6);
    }
    if (*key_len == 0 || keys + at + *key_len > end)
        return wrong(s, "%s: key %u", t->what, i);
    *key = b + keys + at;
    if (back == GHOST) {
        *val = NULL;
        *val_len = 0;
        return 1;
    }
    if (back > end - keys || *val_len > back)
        return wrong(s, "%s: value %u", t->what, i);
    *val = b + end - back;
    return 1;
}

static int walk(struct inspector *s, struct tree *t, uint64_t oid, uint64_t paddr, int level)
{
    const uint8_t *b;
    uint32_t count;
    uint32_t i;
    const int root = level < 0;

    if (!t->not_content && !claim(s, paddr, 1, t->what))
        return 0;
    b = object(s, paddr, BLOCK, oid, root ? APFS_TYPE_BTREE : APFS_TYPE_BTREE_NODE, t->what);
    if (b == NULL)
        return 0;
    t->nodes++;
    if (get32(b + 28) != t->subtype || ((get16(b + 32) & NODE_ROOT) != 0) != root ||
        (!root && get16(b + 34) != level) || get16(b + 34) >= MAX_DEPTH ||
        ((get16(b + 32) & NODE_LEAF) != 0) != (get16(b + 34) == 0))
        return wrong(s, "%s: node %llu has flags 0x%x, level %u", t->what,
                     (unsigned long long)paddr, get16(b + 32), get16(b + 34));
    level = get16(b + 34);
    count = get32(b + 36);
    if (count == 0 && !root)
        return wrong(s, "%s: node %llu is empty", t->what, (unsigned long long)paddr);
    for (i = 0; i < count; i++) {
        const uint8_t *key;
        const uint8_t *val;
        uint32_t key_len;
        uint32_t val_len;
        uint64_t child;
        uint64_t at;

        if (!node_record(s, t, b, i, &key, &key_len, &val, &val_len))
            return 0;
        if (level == 0) {
            t->records++;
            if (!t->record(s, t, key, key_len, val, val_len, t->arg))
                return wrong(s, "%s: record %u of node %llu", t->what, i,
                             (unsigned long long)paddr);
            continue;
        }
        if (val_len != 8)
            return wrong(s, "%s: child %u", t->what, i);
        child = get64(val);
        at = child;
        if (t->find != NULL && !t->find(s, t, child, &at))
            return wrong(s, "%s: node id %llu is not mapped", t->what, (unsigned long long)child);
        if (!walk(s, t, child, at, level - 1))
            return 0;
    }
    if (root && (get64(b + BLOCK - 16u) != t->records || get64(b + BLOCK - 8u) != t->nodes))
        return wrong(s, "%s: the root counts %llu records in %llu nodes, not %llu in %llu", t->what,
                     (unsigned long long)get64(b + BLOCK - 16u),
                     (unsigned long long)get64(b + BLOCK - 8u), (unsigned long long)t->records,
                     (unsigned long long)t->nodes);
    return 1;
}

/* ---- object maps ---- */

struct mapping {
    uint64_t oid;
    uint64_t paddr;
    uint32_t size;
    int used;
};

struct mappings {
    struct mapping *m;
    uint32_t n;
    uint32_t cap;
};

static int omap_record(struct inspector *s, const struct tree *t, const uint8_t *key,
                       uint32_t key_len, const uint8_t *val, uint32_t val_len, void *arg)
{
    struct mappings *all = arg;
    struct mapping *m;

    if (key_len != 16 || val == NULL || val_len != 16)
        return 0;
    /* Without snapshots an object has one mapping. */
    if (get64(key + 8) > s->out->xid || get32(val) != 0 || get32(val + 4) == 0 ||
        get32(val + 4) % BLOCK != 0 || (all->n > 0 && all->m[all->n - 1u].oid >= get64(key)))
        return wrong(s, "%s: mapping of %llu", t->what, (unsigned long long)get64(key));
    if (all->n == all->cap) {
        all->cap = all->cap == 0 ? 64 : all->cap * 2;
        all->m = realloc(all->m, all->cap * sizeof(*all->m));
        if (all->m == NULL)
            exit(2);
    }
    m = &all->m[all->n++];
    m->oid = get64(key);
    m->size = get32(val + 4);
    m->paddr = get64(val + 8);
    m->used = 0;
    return 1;
}

static int read_omap(struct inspector *s, uint64_t paddr, const char *what, struct mappings *all)
{
    struct tree t = {.what = what,
                     .subtype = APFS_TYPE_OMAP,
                     .key = 16,
                     .val = 16,
                     .record = omap_record,
                     .arg = all};
    const uint8_t *b;

    if (!claim(s, paddr, 1, what))
        return 0;
    b = object(s, paddr, BLOCK, paddr, APFS_TYPE_OMAP, what);
    if (b == NULL)
        return 0;
    if (get32(b + 36) != 0)
        return wrong(s, "%s: snapshots", what);
    return walk(s, &t, get64(b + 48), get64(b + 48), -1);
}

static struct mapping *find_mapping(const struct mappings *all, uint64_t oid)
{
    uint32_t from = 0;
    uint32_t n = all->n;

    while (n > 0) {
        const uint32_t half = n / 2u;

        if (all->m[from + half].oid == oid) {
            all->m[from + half].used = 1;
            return &all->m[from + half];
        }
        if (all->m[from + half].oid < oid) {
            from += half + 1u;
            n -= half + 1u;
        }
        else {
            n = half;
        }
    }
    return NULL;
}

/* ---- volumes ---- */

struct fs_state {
    const struct mappings *map;
    uint64_t last; /* object id and type of the record before */
    uint32_t last_type;
};

static int find_virtual(struct inspector *s, const struct tree *t, uint64_t oid, uint64_t *paddr)
{
    const struct fs_state *fs = t->arg;
    const struct mapping *m = find_mapping(fs->map, oid);

    (void)s;
    if (m == NULL || m->size != BLOCK)
        return 0;
    *paddr = m->paddr;
    return 1;
}

static int fs_record(struct inspector *s, const struct tree *t, const uint8_t *key,
                     uint32_t key_len, const uint8_t *val, uint32_t val_len, void *arg)
{
    struct fs_state *fs = arg;
    uint64_t id;
    uint32_t type;
    uint64_t i;

    (void)t;
    if (key_len < 8 || val == NULL)
        return 0;
    id = get64(key) & 0x0fffffffffffffffu;
    type = (uint32_t)(get64(key) >> 60);
    if (id < fs->last || (id == fs->last && type < fs->last_type))
        return wrong(s, "file-system tree: object %llu is out of order", (unsigned long long)id);
    fs->last = id;
    fs->last_type = type;
    if (type == APFS_FILE_EXTENT) {
        const uint64_t paddr = val_len >= 16 ? get64(val + 8) : 0;
        const uint64_t bytes = val_len >= 16 ? get64(val) & 0x00ffffffffffffffu : 0;

        if (bytes == 0 || bytes % BLOCK != 0)
            return 0;
        if (paddr == 0)
            return 1; /* a hole */
        if (paddr >= s->blocks || bytes / BLOCK > s->blocks - paddr)
            return 0;
        for (i = paddr; i < paddr + bytes / BLOCK; i++) {
            if (!bit(s->extents, i))
                return wrong(s, "object %llu: block %llu is not in the extent-reference tree",
                             (unsigned long long)id, (unsigned long long)i);
        }
        s->out->digest = mix(s->out->digest, s->image + paddr * BLOCK, bytes);
    }
    return 1;
}

static int extent_record(struct inspector *s, const struct tree *t, const uint8_t *key,
                         uint32_t key_len, const uint8_t *val, uint32_t val_len, void *arg)
{
    uint64_t paddr;
    uint64_t count;
    uint64_t i;

    (void)arg;
    if (key_len != 8 || val == NULL || val_len != 20 || get64(key) >> 60 != 2u)
        return 0;
    paddr = get64(key) & 0x0fffffffffffffffu;
    count = get64(val) & 0x0fffffffffffffffu;
    if (get32(val + 16) == 0 || !claim(s, paddr, count, t->what))
        return 0;
    for (i = paddr; i < paddr + count; i++)
        s->extents[i / 8u] |= (uint8_t)(1u << (i % 8u));
    return 1;
}

static int no_record(struct inspector *s, const struct tree *t, const uint8_t *key,
                     uint32_t key_len, const uint8_t *val, uint32_t val_len, void *arg)
{
    (void)key;
    (void)key_len;
    (void)val;
    (void)val_len;
    (void)arg;
    return wrong(s, "%s: not empty", t->what);
}

static int read_volume(struct inspector *s, const struct mapping *at)
{
    struct mappings map = {0};
    struct fs_state fs = {.map = &map};
    struct tree extents = {.what = "extent-reference tree",
                           .subtype = APFS_TYPE_BLOCKREFTREE,
                           .record = extent_record};
    struct tree snaps = {
        .what = "snapshot tree", .subtype = APFS_TYPE_SNAPMETATREE, .record = no_record};
    struct tree files = {.what = "file-system tree",
                         .subtype = APFS_TYPE_FSTREE,
                         .find = find_virtual,
                         .record = fs_record,
                         .arg = &fs};
    const uint8_t *b;
    uint64_t root;
    uint64_t paddr;
    uint32_t i;
    int ok;

    if (at->size != BLOCK || !claim(s, at->paddr, 1, "volume superblock"))
        return wrong(s, "volume superblock: size");
    b = object(s, at->paddr, BLOCK, at->oid, APFS_TYPE_FS, "volume superblock");
    if (b == NULL)
        return 0;
    if (get64(b + FS(apfs_num_snapshots)) != 0 || get64(b + FS(apfs_integrity_meta_oid)) != 0)
        return wrong(s, "volume superblock: snapshots or a seal");
    root = get64(b + FS(apfs_root_tree_oid));
    paddr = get64(b + FS(apfs_extentref_tree_oid));
    ok = read_omap(s, get64(b + FS(apfs_omap_oid)), "volume object map", &map) &&
         walk(s, &extents, paddr, paddr, -1);
    paddr = get64(b + FS(apfs_snap_meta_tree_oid));
    ok = ok && walk(s, &snaps, paddr, paddr, -1);
    ok = ok && (find_virtual(s, &files, root, &paddr) || wrong(s, "file-system tree: no root")) &&
         walk(s, &files, root, paddr, -1);
    for (i = 0; ok && i < map.n; i++) {
        if (!map.m[i].used)
            ok = wrong(s, "volume object map: nothing uses %llu", (unsigned long long)map.m[i].oid);
    }
    free(map.m);
    return ok;
}

/* ---- the space manager ---- */

static const struct mapped *in_checkpoint(const struct inspector *s, uint64_t oid)
{
    uint32_t i;

    for (i = 0; i < s->mapped; i++) {
        if (s->map[i].oid == oid)
            return &s->map[i];
    }
    return NULL;
}

static int find_ephemeral(struct inspector *s, const struct tree *t, uint64_t oid, uint64_t *paddr)
{
    const struct mapped *m = in_checkpoint(s, oid);

    (void)t;
    if (m == NULL)
        return 0;
    *paddr = m->paddr;
    return 1;
}

struct queue {
    int pool;
    uint64_t blocks;
    uint64_t oldest;
};

static int queue_record(struct inspector *s, const struct tree *t, const uint8_t *key,
                        uint32_t key_len, const uint8_t *val, uint32_t val_len, void *arg)
{
    struct queue *q = arg;
    const uint64_t count = val == NULL ? 1u : get64(val);

    (void)val_len;
    if (key_len != 16 || get64(key) == 0 || get64(key) > s->out->xid || get64(key) < q->oldest)
        return 0;
    if (q->blocks == 0)
        q->oldest = get64(key);
    q->blocks += count;
    return q->pool ? claim_pool(s, get64(key + 8), count, t->what)
                   : claim(s, get64(key + 8), count, t->what);
}

static int read_queue(struct inspector *s, const uint8_t *q, int pool)
{
    struct queue state = {.pool = pool};
    struct tree t = {.what = pool ? "pool queue" : "main queue",
                     .subtype = APFS_TYPE_SPACEMAN_FREE_QUEUE,
                     .key = 16,
                     .val = 8,
                     .find = find_ephemeral,
                     .record = queue_record,
                     .arg = &state,
                     .not_content = 1};
    const uint64_t oid = get64(q + 8);
    uint64_t paddr;

    if (oid != 0) {
        if (!find_ephemeral(s, &t, oid, &paddr))
            return wrong(s, "%s: its tree is not in the checkpoint", t.what);
        if (!walk(s, &t, oid, paddr, -1))
            return 0;
    }
    if (state.blocks != get64(q) || state.oldest != get64(q + 16))
        return wrong(s, "%s: %llu blocks since %llu, but the space manager has %llu since %llu",
                     t.what, (unsigned long long)state.blocks, (unsigned long long)state.oldest,
                     (unsigned long long)get64(q), (unsigned long long)get64(q + 16));
    return 1;
}

/* The bits of the pool and of every chunk are the blocks that have a use. */
static int read_space(struct inspector *s, uint64_t oid)
{
    const struct mapped *m = in_checkpoint(s, oid);
    const uint8_t *sm;
    const uint8_t *bits;
    uint64_t free_blocks = 0;
    uint64_t block = 0;
    uint64_t slot;
    uint64_t i;
    uint32_t cibs;
    uint32_t c;

    if (m == NULL)
        return wrong(s, "no space manager");
    sm = object(s, m->paddr, m->size, oid, APFS_TYPE_SPACEMAN, "space manager");
    if (sm == NULL)
        return 0;
    cibs = get32(sm + 64);
    if (get32(sm + 32) != BLOCK || get64(sm + 48) != s->blocks || get32(sm + 68) != 0 ||
        cibs == 0 || cibs > MAX_CIBS || get32(sm + 160) != 1 ||
        get32(sm + 80) + 8u * cibs > m->size)
        return wrong(s, "space manager: a layout this check does not know");
    s->pool_base = get64(sm + 176);
    s->pool_blocks = get64(sm + 152);
    if (!claim(s, get64(sm + 168), get32(sm + 164), "pool bitmaps") ||
        !claim(s, s->pool_base, s->pool_blocks, "pool"))
        return 0;
    memset(s->pool_claimed, 0, s->pool_blocks / 8u + 1u);
    if (!read_queue(s, sm + 200, 1) || !read_queue(s, sm + 240, 0))
        return 0;
    for (c = 0; c < cibs; c++) {
        const uint64_t paddr = get64(sm + get32(sm + 80) + 8u * c);
        const uint8_t *cib;
        uint32_t k;

        if (!claim_pool(s, paddr, 1, "chunk list"))
            return 0;
        cib = object(s, paddr, BLOCK, paddr, APFS_TYPE_SPACEMAN_CIB, "chunk list");
        if (cib == NULL)
            return 0;
        if (get32(cib + 32) != c || get32(cib + 36) > (BLOCK - 40u) / 32u)
            return wrong(s, "chunk list %u: header", c);
        for (k = 0; k < get32(cib + 36); k++) {
            const uint8_t *ci = cib + 40 + 32u * k;
            const uint32_t count = get32(ci + 16);
            const uint64_t at = get64(ci + 24);
            uint32_t unused = 0;

            if (get64(ci + 8) != block || count > 8u * BLOCK || count > s->blocks - block)
                return wrong(s, "chunk at %llu: header", (unsigned long long)block);
            if (at != 0 && !claim_pool(s, at, 1, "chunk bitmap"))
                return 0;
            bits = at != 0 ? s->image + at * BLOCK : NULL;
            for (i = 0; i < count; i++) {
                const int set = bits != NULL && bit(bits, i);

                if (set != bit(s->claimed, block + i))
                    return wrong(s, "block %llu is %s", (unsigned long long)(block + i),
                                 set ? "allocated, but nothing refers to it"
                                     : "in use, but not allocated");
                unused += !set;
            }
            if (unused != get32(ci + 20))
                return wrong(s, "chunk at %llu: %u blocks are free, not %u",
                             (unsigned long long)block, unused, get32(ci + 20));
            free_blocks += unused;
            block += count;
        }
    }
    if (block != s->blocks || free_blocks != get64(sm + 72))
        return wrong(s, "space manager: %llu blocks are free, not %llu",
                     (unsigned long long)free_blocks, (unsigned long long)get64(sm + 72));
    slot = get16(sm + get32(sm + 328));
    if (slot >= get32(sm + 164))
        return wrong(s, "pool bitmap: slot %llu", (unsigned long long)slot);
    bits = s->image + (get64(sm + 168) + slot) * BLOCK;
    for (i = 0; i < s->pool_blocks; i++) {
        if (bit(bits, i) != bit(s->pool_claimed, i))
            return wrong(s, "pool block %llu is %s", (unsigned long long)i,
                         bit(bits, i) ? "allocated, but nothing refers to it"
                                      : "in use, but not allocated");
    }
    s->out->blocks = s->blocks - free_blocks;
    return 1;
}

/* ---- the checkpoint ---- */

static const uint8_t *newest_superblock(struct inspector *s)
{
    const uint64_t base = get64(s->image + NX(nx_xp_desc_base));
    const uint32_t n = get32(s->image + NX(nx_xp_desc_blocks));
    const uint8_t *best = NULL;
    uint32_t i;

    if (base >= s->blocks || n > s->blocks - base)
        return NULL;
    for (i = 0; i < n; i++) {
        const uint8_t *b = s->image + (base + i) * BLOCK;

        if (get32(b + 24) != (APFS_OBJ_EPHEMERAL | APFS_TYPE_NX_SUPERBLOCK) ||
            get64(b) != apfs_fletcher64(b, BLOCK))
            continue;
        if (best == NULL || get64(b + 16) > get64(best + 16))
            best = b;
    }
    return best;
}

static int read_map(struct inspector *s, const uint8_t *nx)
{
    const uint64_t base = get64(nx + NX(nx_xp_desc_base));
    const uint32_t blocks = get32(nx + NX(nx_xp_desc_blocks));
    const uint64_t data = get64(nx + NX(nx_xp_data_base));
    const uint32_t data_blocks = get32(nx + NX(nx_xp_data_blocks));
    const uint32_t index = get32(nx + NX(nx_xp_desc_index));
    const uint32_t len = get32(nx + NX(nx_xp_desc_len));
    uint32_t used = 0;
    uint32_t i;
    uint32_t k;

    s->mapped = 0;
    if (len < 2 || len > blocks || index >= blocks ||
        base + (index + len - 1u) % blocks != (uint64_t)(nx - s->image) / BLOCK)
        return wrong(s, "superblock: its place in the ring");
    for (i = 0; i + 1u < len; i++) {
        const uint64_t paddr = base + (index + i) % blocks;
        const uint8_t *b =
            object(s, paddr, BLOCK, paddr, APFS_TYPE_CHECKPOINT_MAP, "checkpoint map");

        if (b == NULL)
            return 0;
        if (get64(b + 16) != s->out->xid || get32(b + 32) != (i + 2u == len ? CHECKPOINT_LAST : 0u))
            return wrong(s, "checkpoint map %u: xid or flags", i);
        for (k = 0; k < get32(b + 36); k++) {
            const uint8_t *e = b + 40 + 40u * k;
            struct mapped *m;

            if (s->mapped == MAX_MAPPED || 40u + 40u * (k + 1u) > BLOCK)
                return wrong(s, "checkpoint map: too many objects");
            m = &s->map[s->mapped++];
            m->type = get32(e);
            m->subtype = get32(e + 4);
            m->size = get32(e + 8);
            m->oid = get64(e + 24);
            m->paddr = get64(e + 32);
            if (m->size == 0 || m->size % BLOCK != 0 || m->paddr < data ||
                m->paddr - data + m->size / BLOCK > data_blocks)
                return wrong(s, "checkpoint map: object %llu", (unsigned long long)m->oid);
            used += m->size / BLOCK;
            b = object(s, m->paddr, m->size, m->oid, m->type & APFS_OBJ_TYPE_MASK,
                       "ephemeral object");
            if (b == NULL)
                return 0;
            if (get64(b + 16) != s->out->xid)
                return wrong(s, "ephemeral object %llu: xid", (unsigned long long)m->oid);
            b = s->image + paddr * BLOCK;
        }
    }
    if (used != get32(nx + NX(nx_xp_data_len)))
        return wrong(s, "checkpoint: %u data blocks", used);
    return 1;
}

int inspect(struct inspector *s, const uint8_t *image, struct inspection *out)
{
    struct mappings map = {0};
    const uint8_t *nx;
    uint32_t i;
    int ok;

    memset(out, 0, sizeof(*out));
    s->image = image;
    s->out = out;
    memset(s->claimed, 0, s->blocks / 8u + 1u);
    memset(s->extents, 0, s->blocks / 8u + 1u);
    nx = newest_superblock(s);
    if (nx == NULL)
        return wrong(s, "no superblock");
    out->xid = get64(nx + 16);
    if (get64(nx + NX(nx_block_count)) != s->blocks || get32(nx + NX(nx_block_size)) != BLOCK ||
        get64(nx + NX(nx_next_xid)) != out->xid + 1u)
        return wrong(s, "superblock");
    digest(s, nx, BLOCK);
    ok = claim(s, 0, 1, "block 0") &&
         claim(s, get64(nx + NX(nx_xp_desc_base)), get32(nx + NX(nx_xp_desc_blocks)), "ring") &&
         claim(s, get64(nx + NX(nx_xp_data_base)), get32(nx + NX(nx_xp_data_blocks)), "ring");
    if (ok && get64(nx + NX(nx_efi_jumpstart)) != 0)
        ok = claim(s, get64(nx + NX(nx_efi_jumpstart)), 1, "boot loader");
    if (ok && get64(nx + NX(nx_keylocker) + 8) != 0)
        ok = claim(s, get64(nx + NX(nx_keylocker)), get64(nx + NX(nx_keylocker) + 8), "key locker");
    ok = ok && read_map(s, nx) &&
         read_omap(s, get64(nx + NX(nx_omap_oid)), "container object map", &map);
    for (i = 0; ok && i < get32(nx + NX(nx_max_file_systems)); i++) {
        const uint64_t oid = get64(nx + NX(nx_fs_oid) + 8u * i);
        const struct mapping *m = oid != 0 ? find_mapping(&map, oid) : NULL;

        if (oid != 0)
            ok = m != NULL ? read_volume(s, m) : wrong(s, "volume %u is not mapped", i);
    }
    /* What is left in the map are objects of the tests: plain bytes. */
    for (i = 0; ok && i < map.n; i++) {
        if (map.m[i].used)
            continue;
        ok = claim(s, map.m[i].paddr, map.m[i].size / BLOCK, "object");
        if (ok)
            digest(s, image + map.m[i].paddr * BLOCK, map.m[i].size);
    }
    ok = ok && read_space(s, get64(nx + NX(nx_spaceman_oid)));
    free(map.m);
    return ok;
}
