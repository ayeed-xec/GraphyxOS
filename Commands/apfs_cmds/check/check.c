/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* The container: its checkpoints, object map and space manager. */

#include "internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PIECE_BITS (8u * 65536u)
#define NODE_HEADER 56u
#define NODE_INFO 40u
#define MAX_LEVEL 16u
#define MAX_RING 65536u
#define MAX_OBJECT (1u << 20)
#define SPACEMAN_HEAD 344u
#define CIB_ENTRIES 40u
#define CIB_ENTRY 32u
/* Those of a tree whose nodes have headers and no hashes, less how it is stored. */
#define TREE_FLAGS                                                                                 \
    (APFS_BTREE_UINT64_KEYS | APFS_BTREE_SEQUENTIAL_INSERT | APFS_BTREE_ALLOW_GHOSTS |             \
     APFS_BTREE_NONPERSISTENT | APFS_BTREE_KV_NONALIGNED)
#define OMAP_CRYPTO                                                                                \
    0x1eu /* a container that is being encrypted, or decrypted, or gets new keys                   \
           */

/* ---- memory ---- */

void *check_alloc(struct check *c, size_t size)
{
    void *p = calloc(1, size != 0 ? size : 1);

    if (p == NULL)
        longjmp(c->stop, 1);
    return p;
}

void *check_grow(struct check *c, void *array, size_t n, size_t *cap, size_t size)
{
    if (n < *cap)
        return array;
    if (*cap > SIZE_MAX / 2 / size)
        longjmp(c->stop, 1);
    *cap = *cap != 0 ? *cap * 2 : 64;
    array = realloc(array, *cap * size);
    if (array == NULL)
        longjmp(c->stop, 1);
    return array;
}

/* ---- which blocks have a use ---- */

static void bitmap_init(struct check *c, struct bitmap *b, uint64_t bits)
{
    b->pieces = bits / PIECE_BITS + 1u;
    if (b->pieces > SIZE_MAX / sizeof(*b->piece))
        longjmp(c->stop, 1);
    b->piece = check_alloc(c, (size_t)b->pieces * sizeof(*b->piece));
}

void bitmap_free(struct bitmap *b)
{
    uint64_t i;

    for (i = 0; b->piece != NULL && i < b->pieces; i++)
        free(b->piece[i]);
    free(b->piece);
    b->piece = NULL;
    b->pieces = 0;
}

int bitmap_get(const struct bitmap *b, uint64_t at)
{
    const uint64_t i = at / PIECE_BITS;
    const uint32_t bit = (uint32_t)(at % PIECE_BITS);

    return i < b->pieces && b->piece[i] != NULL && (b->piece[i][bit / 8u] >> bit % 8u & 1) != 0;
}

/* Returns the first block that already had a use, or the end of the run. */
static uint64_t bitmap_set(struct check *c, struct bitmap *b, uint64_t at, uint64_t count)
{
    const uint64_t end = at + count;
    uint64_t twice = end;

    while (at < end) {
        uint8_t **piece = &b->piece[at / PIECE_BITS];
        uint32_t bit = (uint32_t)(at % PIECE_BITS);

        if (*piece == NULL)
            *piece = check_alloc(c, PIECE_BITS / 8u);
        for (; bit < PIECE_BITS && at < end; bit++, at++) {
            const uint8_t mask = (uint8_t)(1u << bit % 8u);

            if (bit % 8u == 0 && end - at >= 8 && (*piece)[bit / 8u] == 0) {
                (*piece)[bit / 8u] = 0xff;
                bit += 7u;
                at += 7u;
                continue;
            }
            if (((*piece)[bit / 8u] & mask) != 0 && at < twice)
                twice = at;
            (*piece)[bit / 8u] |= mask;
        }
    }
    return twice;
}

int check_claim(struct check *c, const char *what, uint64_t paddr, uint64_t count)
{
    uint64_t twice;

    if (count == 0 || paddr >= c->blocks || count > c->blocks - paddr) {
        check_error(c, "%s: blocks 0x%llx+%llu are outside the container", what,
                    (unsigned long long)paddr, (unsigned long long)count);
        return 0;
    }
    if (c->usage.now != NULL)
        *c->usage.now += count;
    twice = bitmap_set(c, &c->used, paddr, count);
    if (twice == paddr + count)
        return 1;
    check_error(c, "%s: block 0x%llx has another use", what, (unsigned long long)twice);
    return 0;
}

int check_claim_pool(struct check *c, const char *what, uint64_t paddr, uint64_t count)
{
    uint64_t twice;

    if (count == 0 || paddr < c->pool_base || paddr - c->pool_base >= c->pool_blocks ||
        count > c->pool_blocks - (paddr - c->pool_base)) {
        check_error(c, "%s: block 0x%llx is not in the internal pool", what,
                    (unsigned long long)paddr);
        return 0;
    }
    twice = bitmap_set(c, &c->pool_used, paddr - c->pool_base, count);
    if (twice == paddr - c->pool_base + count)
        return 1;
    check_error(c, "%s: block 0x%llx of the internal pool has another use", what,
                (unsigned long long)(c->pool_base + twice));
    return 0;
}

/* ---- objects ---- */

static int read_blocks(struct check *c, uint64_t paddr, uint32_t count, void *into)
{
    if (paddr >= c->blocks || count > c->blocks - paddr)
        return 0;
    return c->host->read_blocks(c->host->dev, paddr, count, into) == 0;
}

int check_object(struct check *c, const char *what, uint64_t paddr, uint32_t size, uint64_t oid,
                 uint32_t storage, uint32_t type, uint32_t subtype, uint8_t *into)
{
    const unsigned long long id = oid;
    uint64_t sum;
    uint32_t got;

    if (paddr == 0 || paddr >= c->blocks || size / c->bs > c->blocks - paddr) {
        check_error(c, "(oid 0x%llx) %s: address 0x%llx is outside the container", id, what,
                    (unsigned long long)paddr);
        return 0;
    }
    if (!read_blocks(c, paddr, size / c->bs, into)) {
        check_error(c, "(oid 0x%llx) %s: block 0x%llx cannot be read", id, what,
                    (unsigned long long)paddr);
        return 0;
    }
    sum = apfs_fletcher64(into, size);
    if (sum != apfs_le64(into)) {
        check_error(c, "(oid 0x%llx) %s: invalid o_cksum (0x%llx, expected 0x%llx)", id, what,
                    (unsigned long long)apfs_le64(into), (unsigned long long)sum);
        return 0;
    }
    if (apfs_le64(into + 8) != oid) {
        check_error(c, "(oid 0x%llx) %s: invalid o_oid (0x%llx)", id, what,
                    (unsigned long long)apfs_le64(into + 8));
        return 0;
    }
    if (apfs_le64(into + 16) == 0 || apfs_le64(into + 16) > c->xid) {
        check_error(c, "(oid 0x%llx) %s: invalid o_xid (0x%llx, expected at most 0x%llx)", id, what,
                    (unsigned long long)apfs_le64(into + 16), (unsigned long long)c->xid);
        return 0;
    }
    got = apfs_le32(into + 24);
    if ((got & (APFS_OBJ_STORAGETYPE_MASK | APFS_OBJ_TYPE_MASK)) != (storage | type) ||
        (got & APFS_OBJ_NOHEADER) != 0) {
        check_error(c, "(oid 0x%llx) %s: invalid o_type (0x%x, expected 0x%x)", id, what, got,
                    storage | type);
        return 0;
    }
    if (apfs_le32(into + 28) != subtype) {
        check_error(c, "(oid 0x%llx) %s: invalid o_subtype (0x%x, expected 0x%x)", id, what,
                    apfs_le32(into + 28), subtype);
        return 0;
    }
    return 1;
}

/* ---- trees ---- */

struct node {
    const uint8_t *b;
    uint32_t end; /* of the values */
    uint32_t toc;
    uint32_t keys;
    uint32_t count;
    uint32_t level;
    int fixed;
};

static int node_open(struct check *c, const struct check_tree *t, uint64_t oid, int root,
                     const uint8_t *b, struct node *n)
{
    const uint32_t flags = apfs_le16(b + 32);
    const uint32_t entry = t->key != 0 ? 4u : 8u;
    const char *wrong = NULL;
    uint32_t table = 0;

    n->b = b;
    n->level = apfs_le16(b + 34);
    n->count = apfs_le32(b + 36);
    n->fixed = t->key != 0;
    n->end = c->bs - (root ? NODE_INFO : 0u);
    n->toc = NODE_HEADER + apfs_le16(b + 40);
    n->keys = n->toc + apfs_le16(b + 42);
    /* With records of one size macOS takes no table shorter than they could need (probes Q.4). */
    if (n->fixed)
        table = ((c->bs - NODE_HEADER) / (entry + t->key + (n->level == 0 ? t->val : 8u)) * entry) &
                ~7u;
    if ((flags & ~7u) != 0 || ((flags & APFS_BTNODE_ROOT) != 0) != root ||
        ((flags & APFS_BTNODE_FIXED_KV_SIZE) != 0) != n->fixed ||
        ((flags & APFS_BTNODE_LEAF) != 0) != (n->level == 0))
        wrong = "btn_flags";
    else if (n->level > MAX_LEVEL)
        wrong = "btn_level";
    else if (n->keys > n->end || n->keys - n->toc < table)
        wrong = "btn_table_space";
    else if (n->count > (n->keys - n->toc) / entry || (n->count == 0 && (!root || n->level != 0)))
        wrong = "btn_nkeys";
    else if (n->keys + apfs_le16(b + 44) + apfs_le16(b + 46) > n->end)
        wrong = "btn_free_space";
    if (wrong != NULL)
        check_error(c, "(oid 0x%llx) %s: btn: invalid %s", (unsigned long long)oid, t->what, wrong);
    return wrong == NULL;
}

static int node_entry(const struct check_tree *t, const struct node *n, uint32_t i,
                      const uint8_t **key, uint32_t *key_len, const uint8_t **val,
                      uint32_t *val_len)
{
    const uint8_t *e = n->b + n->toc + (size_t)i * (n->fixed ? 4u : 8u);
    const uint32_t at = apfs_le16(e);
    uint32_t back;

    if (n->fixed) {
        back = apfs_le16(e + 2);
        *key_len = t->key;
        *val_len = n->level == 0 ? t->val : 8u;
    }
    else {
        *key_len = apfs_le16(e + 2);
        back = apfs_le16(e + 4);
        *val_len = apfs_le16(e + 6);
    }
    if (*key_len == 0 || at + *key_len > n->end - n->keys)
        return 0;
    *key = n->b + n->keys + at;
    if (back == APFS_BTOFF_INVALID && n->level == 0) {
        *val = NULL;
        *val_len = 0;
        return 1;
    }
    if (back > n->end - n->keys || *val_len > back)
        return 0;
    *val = n->b + n->end - back;
    return 1;
}

/* Records may not lie over each other. The bytes that they take together are few enough. */
static int node_room(const struct check_tree *t, const struct node *n)
{
    uint64_t sum = 0;
    uint32_t i;

    for (i = 0; i < n->count; i++) {
        const uint8_t *key;
        const uint8_t *val;
        uint32_t key_len;
        uint32_t val_len;

        if (!node_entry(t, n, i, &key, &key_len, &val, &val_len))
            return 0;
        sum += key_len + val_len;
    }
    return sum <= n->end - n->keys;
}

static int check_node(struct check *c, struct check_tree *t, uint64_t oid, int level,
                      const uint8_t *least, uint32_t least_len)
{
    const int root = level < 0;
    uint64_t paddr = oid;
    struct node n;
    uint8_t *b;
    uint32_t i;
    int ok = 1;

    if (t->find != NULL && !t->find(c, t->arg, oid, &paddr)) {
        check_error(c, "(oid 0x%llx) %s: no mapping, or a second parent", (unsigned long long)oid,
                    t->what);
        return 0;
    }
    if (t->claim && !check_claim(c, t->what, paddr, 1))
        return 0;
    b = check_alloc(c, c->bs);
    if (!check_object(c, t->what, paddr, c->bs, oid, t->storage,
                      root ? APFS_TYPE_BTREE : APFS_TYPE_BTREE_NODE, t->subtype, b) ||
        !node_open(c, t, oid, root, b, &n)) {
        free(b);
        return 0;
    }
    t->nodes++;
    if (!root && n.level != (uint32_t)level) {
        check_error(c, "(oid 0x%llx) %s: btn: invalid btn_level (%u, expected %d)",
                    (unsigned long long)oid, t->what, n.level, level);
        free(b);
        return 0;
    }
    if (!node_room(t, &n)) {
        check_error(c, "(oid 0x%llx) %s: btn: invalid table of contents", (unsigned long long)oid,
                    t->what);
        free(b);
        return 0;
    }
    for (i = 0; i < n.count; i++) {
        const uint8_t *key;
        const uint8_t *val;
        uint32_t key_len;
        uint32_t val_len;

        (void)node_entry(t, &n, i, &key, &key_len, &val, &val_len);
        /* No key of any tree is near this long, and the last one is kept to compare with. */
        if (key_len > sizeof(t->last)) {
            check_error(c, "(oid 0x%llx) %s: btn: invalid key of entry %u", (unsigned long long)oid,
                        t->what, i);
            ok = 0;
            continue;
        }
        if (i == 0 && least != NULL && t->compare(key, key_len, least, least_len) < 0) {
            check_error(c, "(oid 0x%llx) %s: btn: its first key is below that of its parent",
                        (unsigned long long)oid, t->what);
            ok = 0;
        }
        if (n.level != 0) {
            if (val_len != 8) {
                check_error(c, "(oid 0x%llx) %s: btn: invalid value of entry %u",
                            (unsigned long long)oid, t->what, i);
                ok = 0;
                continue;
            }
            /* What was read before lies below this key. */
            if (t->last_len != 0 && t->compare(t->last, t->last_len, key, key_len) >= 0) {
                check_error(c, "(oid 0x%llx) %s: btn: keys out of order at entry %u",
                            (unsigned long long)oid, t->what, i);
                ok = 0;
            }
            ok &= check_node(c, t, apfs_le64(val), (int)n.level - 1, key, key_len);
            continue;
        }
        if (t->last_len != 0 && t->compare(t->last, t->last_len, key, key_len) >= 0) {
            check_error(c, "(oid 0x%llx) %s: btn: keys out of order at entry %u",
                        (unsigned long long)oid, t->what, i);
            ok = 0;
        }
        memcpy(t->last, key, key_len);
        t->last_len = key_len;
        t->records++;
        if (key_len > t->longest_key)
            t->longest_key = key_len;
        if (val_len > t->longest_val)
            t->longest_val = val_len;
        t->record(c, t->arg, key, key_len, val, val_len);
    }
    if (root && ok) {
        const uint8_t *info = b + n.end;
        const uint32_t stored = t->storage == APFS_OBJ_PHYSICAL    ? APFS_BTREE_PHYSICAL
                                : t->storage == APFS_OBJ_EPHEMERAL ? APFS_BTREE_EPHEMERAL
                                                                   : 0;

        if (apfs_le32(info + 4) != c->bs || apfs_le32(info + 8) != t->key ||
            apfs_le32(info + 12) != t->val) {
            check_error(c, "(oid 0x%llx) %s: bt: invalid node, key or value size",
                        (unsigned long long)oid, t->what);
            ok = 0;
        }
        else if ((apfs_le32(info) & ~TREE_FLAGS) != stored) {
            check_error(c, "(oid 0x%llx) %s: bt: invalid bt_flags (0x%x)", (unsigned long long)oid,
                        t->what, apfs_le32(info));
            ok = 0;
        }
        else if (apfs_le64(info + 24) != t->records) {
            check_error(c, "(oid 0x%llx) %s: bt: invalid bt_key_count (%llu, expected %llu)",
                        (unsigned long long)oid, t->what, (unsigned long long)apfs_le64(info + 24),
                        (unsigned long long)t->records);
            ok = 0;
        }
        else if (apfs_le64(info + 32) != t->nodes) {
            check_error(c, "(oid 0x%llx) %s: bt: invalid bt_node_count (%llu, expected %llu)",
                        (unsigned long long)oid, t->what, (unsigned long long)apfs_le64(info + 32),
                        (unsigned long long)t->nodes);
            ok = 0;
        }
        else if (apfs_le32(info + 16) < t->longest_key || apfs_le32(info + 20) < t->longest_val) {
            check_error(c, "(oid 0x%llx) %s: bt: a record is longer than the longest",
                        (unsigned long long)oid, t->what);
            ok = 0;
        }
    }
    free(b);
    return ok;
}

int check_tree(struct check *c, struct check_tree *t, uint64_t root_oid)
{
    t->nodes = 0;
    t->records = 0;
    t->last_len = 0;
    t->longest_key = 0;
    t->longest_val = 0;
    return check_node(c, t, root_oid, -1, NULL, 0);
}

/* ---- object maps ---- */

static int compare_pair(const uint8_t *a, uint32_t a_len, const uint8_t *b, uint32_t b_len)
{
    uint32_t i;

    (void)a_len;
    (void)b_len;
    for (i = 0; i < 16; i += 8) {
        if (apfs_le64(a + i) != apfs_le64(b + i))
            return apfs_le64(a + i) < apfs_le64(b + i) ? -1 : 1;
    }
    return 0;
}

static void omap_record(struct check *c, void *arg, const uint8_t *key, uint32_t key_len,
                        const uint8_t *val, uint32_t val_len)
{
    struct mappings *all = arg;
    struct mapping *m;

    (void)key_len;
    (void)val_len;
    if (val == NULL || apfs_le64(key + 8) > c->xid ||
        (apfs_le32(val) & ~APFS_OMAP_VAL_VALID_MASK) != 0 || apfs_le32(val + 4) == 0 ||
        apfs_le32(val + 4) % c->bs != 0) {
        check_error(c, "om: invalid mapping (oid 0x%llx, xid 0x%llx)",
                    (unsigned long long)apfs_le64(key), (unsigned long long)apfs_le64(key + 8));
        return;
    }
    all->m = check_grow(c, all->m, all->n, &all->cap, sizeof(*all->m));
    m = &all->m[all->n++];
    m->oid = apfs_le64(key);
    m->xid = apfs_le64(key + 8);
    m->flags = apfs_le32(val);
    m->size = apfs_le32(val + 4);
    m->paddr = apfs_le64(val + 8);
    m->used = 0;
}

int check_omap(struct check *c, const char *what, uint64_t paddr, struct mappings *all,
               uint32_t *snapshots)
{
    struct check_tree t = {.what = what,
                           .storage = APFS_OBJ_PHYSICAL,
                           .subtype = APFS_TYPE_OMAP,
                           .key = 16,
                           .val = 16,
                           .claim = 1,
                           .compare = compare_pair,
                           .record = omap_record,
                           .arg = all};
    uint8_t *b = check_alloc(c, c->bs);
    int ok = check_claim(c, what, paddr, 1) &&
             check_object(c, what, paddr, c->bs, paddr, APFS_OBJ_PHYSICAL, APFS_TYPE_OMAP, 0, b);

    if (ok) {
        *snapshots = apfs_le32(b + OM(om_snap_count));
        if (apfs_le32(b + OM(om_tree_type)) != (APFS_OBJ_PHYSICAL | APFS_TYPE_BTREE) ||
            (*snapshots == 0) != (apfs_le64(b + OM(om_snapshot_tree_oid)) == 0)) {
            check_error(c, "(oid 0x%llx) %s: invalid om_tree_type or om_snap_count",
                        (unsigned long long)paddr, what);
            ok = 0;
        }
        if ((apfs_le32(b + OM(om_flags)) & ~(APFS_OMAP_MANUALLY_MANAGED | OMAP_CRYPTO)) != 0) {
            check_error(c, "(oid 0x%llx) %s: invalid om_flags (0x%x)", (unsigned long long)paddr,
                        what, apfs_le32(b + OM(om_flags)));
            ok = 0;
        }
        else if ((apfs_le32(b + OM(om_flags)) & OMAP_CRYPTO) != 0) {
            c->unavailable = 1;
        }
        ok &= check_tree(c, &t, apfs_le64(b + OM(om_tree_oid)));
        if (*snapshots != 0)
            c->unavailable = 1;
    }
    free(b);
    return ok;
}

struct mapping *check_mapping(const struct mappings *all, uint64_t oid, uint64_t xid)
{
    size_t from = 0;
    size_t n = all->n;

    /* The first mapping past this object and xid; the one before it is the newest it sees. */
    while (n > 0) {
        const size_t half = n / 2;
        const struct mapping *m = &all->m[from + half];

        if (m->oid < oid || (m->oid == oid && m->xid <= xid)) {
            from += half + 1;
            n -= half + 1;
        }
        else {
            n = half;
        }
    }
    if (from == 0 || all->m[from - 1].oid != oid ||
        (all->m[from - 1].flags & APFS_OMAP_VAL_DELETED) != 0)
        return NULL;
    return &all->m[from - 1];
}

/* ---- the space manager ---- */

static struct ephemeral *find_ephemeral(const struct check *c, uint64_t oid)
{
    size_t i;

    for (i = 0; i < c->eph_n; i++) {
        if (c->eph[i].oid == oid)
            return &c->eph[i];
    }
    return NULL;
}

struct queue {
    int pool;
    const char *what;
    uint64_t blocks;
    uint64_t oldest;
};

static int queue_node(struct check *c, void *arg, uint64_t oid, uint64_t *paddr)
{
    struct ephemeral *e = find_ephemeral(c, oid);

    (void)arg;
    if (e == NULL || e->size != c->bs || e->subtype != APFS_TYPE_SPACEMAN_FREE_QUEUE || e->used)
        return 0; /* a node has one parent */
    e->used = 1;
    *paddr = e->paddr;
    return 1;
}

static void queue_record(struct check *c, void *arg, const uint8_t *key, uint32_t key_len,
                         const uint8_t *val, uint32_t val_len)
{
    struct queue *q = arg;
    const uint64_t count = val == NULL ? 1u : apfs_le64(val);

    (void)key_len;
    (void)val_len;
    if (apfs_le64(key) == 0 || apfs_le64(key) > c->xid) {
        check_error(c, "%s: invalid xid 0x%llx", q->what, (unsigned long long)apfs_le64(key));
        return;
    }
    if (q->oldest == 0)
        q->oldest = apfs_le64(key);
    q->blocks += count;
    if (q->pool)
        check_claim_pool(c, q->what, apfs_le64(key + 8), count);
    else
        check_claim(c, q->what, apfs_le64(key + 8), count);
}

static void check_queue(struct check *c, const uint8_t *q, int pool)
{
    struct queue state = {.pool = pool, .what = pool ? "sm: ip free queue" : "sm: main free queue"};
    struct check_tree t = {.what = state.what,
                           .storage = APFS_OBJ_EPHEMERAL,
                           .subtype = APFS_TYPE_SPACEMAN_FREE_QUEUE,
                           .key = 16,
                           .val = 8,
                           .find = queue_node,
                           .compare = compare_pair,
                           .record = queue_record,
                           .arg = &state};
    const uint64_t oid = apfs_le64(q + 8);

    c->usage.now = &c->usage.spaceman;
    if (oid != 0 && !check_tree(c, &t, oid)) {
        check_error(c, "%s tree is invalid", state.what);
        return;
    }
    /* Apple's tool puts the count of this queue right, and passes the container. */
    if (!pool && state.oldest == apfs_le64(q + 16) && state.blocks != apfs_le64(q))
        check_warning(c, "%s: %llu blocks, but the space manager has %llu", state.what,
                      (unsigned long long)state.blocks, (unsigned long long)apfs_le64(q));
    else if (state.blocks != apfs_le64(q) || state.oldest != apfs_le64(q + 16))
        check_error(c, "%s: %llu blocks since xid %llu, but the space manager has %llu since %llu",
                    state.what, (unsigned long long)state.blocks, (unsigned long long)state.oldest,
                    (unsigned long long)apfs_le64(q), (unsigned long long)apfs_le64(q + 16));
}

/* Reads the space manager and the queues. The chunks come last, when every use is known. */
/* Whether a table of `bytes`, whose offset the space manager has at `at`, lies in it behind its
 * head. */
static int within(const uint8_t *sm, size_t at, uint64_t bytes, uint64_t size)
{
    const uint64_t offset = apfs_le32(sm + at);

    return offset >= SPACEMAN_HEAD && offset <= size && bytes <= size - offset;
}

static uint8_t *check_spaceman(struct check *c, uint32_t *size)
{
    struct ephemeral *e = find_ephemeral(c, apfs_le64(c->nx + NX(nx_spaceman_oid)));
    struct apfs_sm_geom *g = &c->geom;
    uint8_t *sm;

    if (e == NULL || e->type != (APFS_OBJ_EPHEMERAL | APFS_TYPE_SPACEMAN)) {
        check_error(c, "the checkpoint has no space manager");
        return NULL;
    }
    e->used = 1;
    *size = e->size;
    sm = check_alloc(c, e->size);
    if (!check_object(c, "sm", e->paddr, e->size, e->oid, APFS_OBJ_EPHEMERAL, APFS_TYPE_SPACEMAN, 0,
                      sm)) {
        free(sm);
        return NULL;
    }
    if (apfs_sm_geometry(c->bs, c->blocks, g) != APFS_ERR_OK || apfs_le32(sm + 32) != c->bs ||
        apfs_le32(sm + 36) != g->blocks_per_chunk || apfs_le32(sm + 40) != g->chunks_per_cib ||
        apfs_le32(sm + 44) != g->cibs_per_cab || apfs_le64(sm + 48) != g->blocks ||
        apfs_le64(sm + 56) != g->chunks || apfs_le32(sm + 64) != g->cibs ||
        apfs_le32(sm + 68) != g->cabs) {
        check_error(c, "sm: invalid geometry");
        free(sm);
        return NULL;
    }
    if (apfs_le64(sm + 96) != 0) {
        c->unavailable = 1;
        check_error(c, "sm: a second device is not supported");
        free(sm);
        return NULL;
    }
    c->pool_blocks = apfs_le64(sm + 152);
    c->pool_base = apfs_le64(sm + 176);
    if (c->pool_blocks < g->pool_blocks || apfs_le32(sm + 160) == 0 ||
        c->pool_blocks > (uint64_t)apfs_le32(sm + 160) * c->bs * 8u ||
        apfs_le32(sm + 160) > e->size / 10u ||
        !within(sm, 324, 8u * (uint64_t)apfs_le32(sm + 160), e->size) ||
        !within(sm, 328, 2u * (uint64_t)apfs_le32(sm + 160), e->size) ||
        !within(sm, 80, 8u * (uint64_t)(g->cabs != 0 ? g->cabs : g->cibs), e->size)) {
        check_error(c, "sm: invalid internal pool");
        free(sm);
        return NULL;
    }
    c->usage.now = &c->usage.spaceman;
    if (!check_claim(c, "sm: ip bitmap ring", apfs_le64(sm + 168), apfs_le32(sm + 164)) ||
        !check_claim(c, "sm: ip", c->pool_base, c->pool_blocks)) {
        free(sm);
        return NULL;
    }
    bitmap_init(c, &c->pool_used, c->pool_blocks);
    return sm;
}

struct chunks {
    uint64_t block;       /* where the next chunk has to begin */
    uint64_t free_blocks; /* by the bitmaps */
    uint64_t over;        /* allocated, but nothing refers to them */
    uint64_t under;       /* in use, but free in the bitmap */
    uint64_t first_over;
    uint64_t first_under;
    uint8_t *bits;
};

static void check_chunk(struct check *c, struct chunks *s, const uint8_t *ci)
{
    const uint64_t first = s->block;
    const uint64_t left = c->blocks - first;
    const uint32_t blocks = left < 8u * c->bs ? (uint32_t)left : 8u * c->bs;
    const uint64_t at = apfs_le64(ci + 24);
    uint32_t unused = 0;
    uint32_t i;

    s->block += blocks;
    c->usage.spaceman += at != 0;
    if (apfs_le64(ci + 8) != first || apfs_le32(ci + 16) != blocks || apfs_le64(ci) > c->xid) {
        check_error(c, "sm: ci: invalid chunk at block 0x%llx", (unsigned long long)first);
        return;
    }
    memset(s->bits, 0, c->bs);
    if (at != 0 && check_claim_pool(c, "sm: chunk bitmap", at, 1) &&
        !read_blocks(c, at, 1, s->bits)) {
        check_error(c, "sm: chunk bitmap: block 0x%llx cannot be read", (unsigned long long)at);
        return;
    }
    for (i = 0; i < blocks; i++) {
        const int set = s->bits[i / 8u] >> i % 8u & 1;
        const int used = bitmap_get(&c->used, first + i);

        if (set && !used && s->over++ == 0)
            s->first_over = first + i;
        if (!set && used && s->under++ == 0)
            s->first_under = first + i;
        unused += !set;
    }
    if (unused != apfs_le32(ci + 20))
        check_error(c, "sm: ci: chunk at block 0x%llx has %u free blocks, and says %u",
                    (unsigned long long)first, unused, apfs_le32(ci + 20));
    s->free_blocks += unused;
}

static int check_cib(struct check *c, struct chunks *s, uint64_t paddr, uint32_t index)
{
    uint8_t *cib = check_alloc(c, c->bs);
    const uint64_t left = c->geom.chunks - (uint64_t)index * c->geom.chunks_per_cib;
    const uint32_t count = left < c->geom.chunks_per_cib ? (uint32_t)left : c->geom.chunks_per_cib;
    uint32_t i;
    int ok;

    c->usage.spaceman++;
    ok = check_claim_pool(c, "sm: cib", paddr, 1) &&
         check_object(c, "sm: cib", paddr, c->bs, paddr, APFS_OBJ_PHYSICAL, APFS_TYPE_SPACEMAN_CIB,
                      0, cib);

    if (ok && (apfs_le32(cib + 32) != index || apfs_le32(cib + 36) != count)) {
        check_error(c, "(oid 0x%llx) sm: cib: invalid cib_index or cib_chunk_info_count",
                    (unsigned long long)paddr);
        ok = 0;
    }
    for (i = 0; ok && i < count; i++)
        check_chunk(c, s, cib + CIB_ENTRIES + (size_t)i * CIB_ENTRY);
    free(cib);
    return ok;
}

static int check_cabs(struct check *c, struct chunks *s, const uint8_t *sm)
{
    const uint8_t *list = sm + apfs_le32(sm + 80);
    const uint32_t cibs = apfs_le32(sm + 64);
    const uint32_t cabs = apfs_le32(sm + 68);
    uint8_t *cab = check_alloc(c, c->bs);
    uint32_t i;
    uint32_t k;
    int ok = 1;

    for (i = 0; cabs == 0 && ok && i < cibs; i++)
        ok = check_cib(c, s, apfs_le64(list + 8u * i), i);
    for (i = 0; ok && i < cabs; i++) {
        const uint64_t paddr = apfs_le64(list + 8u * i);
        const uint32_t left = cibs - i * c->geom.cibs_per_cab;
        const uint32_t count = left < c->geom.cibs_per_cab ? left : c->geom.cibs_per_cab;

        c->usage.spaceman++;
        ok = check_claim_pool(c, "sm: cab", paddr, 1) &&
             check_object(c, "sm: cab", paddr, c->bs, paddr, APFS_OBJ_PHYSICAL,
                          APFS_TYPE_SPACEMAN_CAB, 0, cab);
        if (ok && (apfs_le32(cab + 32) != i || apfs_le32(cab + 36) != count)) {
            check_error(c, "(oid 0x%llx) sm: cab: invalid cab_index or cab_cib_count",
                        (unsigned long long)paddr);
            ok = 0;
        }
        for (k = 0; ok && k < count; k++)
            ok = check_cib(c, s, apfs_le64(cab + 40 + 8u * k), i * c->geom.cibs_per_cab + k);
    }
    free(cab);
    return ok;
}

static void check_pool(struct check *c, const uint8_t *sm)
{
    const uint32_t blocks = apfs_le32(sm + 160);
    const uint32_t slots = apfs_le32(sm + 164);
    uint8_t *bits = check_alloc(c, c->bs);
    uint32_t k;

    for (k = 0; k < blocks; k++) {
        const uint32_t slot = apfs_le16(sm + apfs_le32(sm + 328) + 2u * k);
        const uint64_t first = (uint64_t)k * c->bs * 8u;
        uint32_t i;

        if (slot >= slots || !read_blocks(c, apfs_le64(sm + 168) + slot, 1, bits)) {
            check_error(c, "sm: ip bitmap %u cannot be read", k);
            break;
        }
        for (i = 0; i < c->bs * 8u && first + i < c->pool_blocks; i++) {
            const int set = bits[i / 8u] >> i % 8u & 1;

            if (set == bitmap_get(&c->pool_used, first + i))
                continue;
            check_error(c, "sm: block 0x%llx of the internal pool is %s",
                        (unsigned long long)(c->pool_base + first + i),
                        set ? "allocated, but nothing refers to it" : "in use, but not allocated");
            free(bits);
            return;
        }
    }
    free(bits);
}

/*
 * The table of Apple's option -s. The blocks inside the internal pool that are in use count twice,
 * once with the whole pool, which is why its first total is the larger one.
 */
static void print_usage(struct check *c, const struct chunks *s)
{
    const struct usage *u = &c->usage;
    const struct {
        const char *name;
        uint64_t blocks;
    } row[] = {{"container", u->container},
               {"spaceman", u->spaceman},
               {"omap", u->omap},
               {"fs root tree", u->files_tree},
               {"extent ref tree", u->extents_tree},
               {"volume metadata", u->volume},
               {"file data", u->data}};
    uint64_t all = 0;
    size_t i;

    check_line(c, "%s", "");
    check_line(c, "Space allocation summary:");
    check_line(c, "%s", "");
    check_line(c, "%-20s%-15s", "category", "block count");
    check_line(c, "%-20s%-15s", "--------", "-----------");
    for (i = 0; i < sizeof(row) / sizeof(row[0]); i++) {
        all += row[i].blocks;
        if (row[i].blocks != 0)
            check_line(c, "%-20s%-15llu", row[i].name, (unsigned long long)row[i].blocks);
    }
    check_line(c, "%s", "");
    check_line(c, "Total blocks marked by fsck: %llu", (unsigned long long)all);
    check_line(c, "Total blocks allocated by spaceman: %llu",
               (unsigned long long)(c->blocks - s->free_blocks));
    check_line(c, "%s", "");
}

static void check_space(struct check *c, const uint8_t *sm)
{
    struct chunks s = {0};

    s.bits = check_alloc(c, c->bs);
    if (check_cabs(c, &s, sm)) {
        if (s.under != 0)
            check_error(c, "underallocation detected: %llu blocks, first at 0x%llx",
                        (unsigned long long)s.under, (unsigned long long)s.first_under);
        /* Without its keys nobody can say where an encrypted volume keeps its key bag. */
        if (s.over != 0 && !c->encrypted)
            check_error(c, "overallocation detected: %llu blocks, first at 0x%llx",
                        (unsigned long long)s.over, (unsigned long long)s.first_over);
        if (s.free_blocks != apfs_le64(sm + 72))
            check_error(c, "sm: invalid sm_free_count (%llu, expected %llu)",
                        (unsigned long long)apfs_le64(sm + 72), (unsigned long long)s.free_blocks);
        check_pool(c, sm);
        if (c->options->summary)
            print_usage(c, &s);
    }
    free(s.bits);
}

/* ---- choosing the checkpoint ---- */

struct candidate {
    uint32_t index; /* in the descriptor ring */
    uint64_t xid;
};

static uint64_t ring_block(const struct check *c, const uint8_t *nx, uint32_t index)
{
    (void)c;
    return apfs_le64(nx + NX(nx_xp_desc_base)) + index % apfs_le32(nx + NX(nx_xp_desc_blocks));
}

/* What has to be true of a superblock before anything in it is used. */
static int superblock_sound(struct check *c, const uint8_t *b)
{
    return apfs_le32(b + NX(nx_magic)) == APFS_NX_MAGIC_DISK &&
           apfs_le32(b + NX(nx_block_size)) == c->bs &&
           apfs_le32(b + 24) == (APFS_OBJ_EPHEMERAL | APFS_TYPE_NX_SUPERBLOCK) &&
           apfs_le32(b + 28) == 0 && apfs_le64(b + 8) == APFS_OID_NX_SUPERBLOCK;
}

static int read_map(struct check *c, const uint8_t *nx, uint32_t at)
{
    const uint32_t ring = apfs_le32(nx + NX(nx_xp_desc_blocks));
    const uint32_t first = apfs_le32(nx + NX(nx_xp_desc_index));
    const uint32_t len = apfs_le32(nx + NX(nx_xp_desc_len));
    const uint64_t data = apfs_le64(nx + NX(nx_xp_data_base));
    const uint32_t data_blocks = apfs_le32(nx + NX(nx_xp_data_blocks));
    const uint32_t most = (c->bs - 40u) / (uint32_t)sizeof(struct apfs_checkpoint_mapping);
    uint8_t *b;
    uint32_t i;
    uint32_t k;
    int ok = 1;

    c->eph_n = 0;
    if (len < 2 || len > ring || first >= ring || (first + len - 1u) % ring != at) {
        check_error(c, "nx: invalid nx_xp_desc_index or nx_xp_desc_len");
        return 0;
    }
    b = check_alloc(c, c->bs);
    for (i = 0; ok && i + 1u < len; i++) {
        const uint64_t paddr = ring_block(c, nx, first + i);
        const uint32_t flags = i + 2u == len ? APFS_CHECKPOINT_MAP_LAST : 0u;
        uint32_t count;

        ok = check_object(c, "cpm", paddr, c->bs, paddr, APFS_OBJ_PHYSICAL,
                          APFS_TYPE_CHECKPOINT_MAP, 0, b);
        if (!ok)
            break;
        count = apfs_le32(b + 36);
        if (apfs_le64(b + 16) != c->xid || apfs_le32(b + 32) != flags || count == 0 ||
            count > most) {
            check_error(c, "(oid 0x%llx) cpm: invalid o_xid, cpm_flags or cpm_count",
                        (unsigned long long)paddr);
            ok = 0;
        }
        for (k = 0; ok && k < count; k++) {
            const uint8_t *p = b + 40 + (size_t)k * sizeof(struct apfs_checkpoint_mapping);
            struct ephemeral *e;

            c->eph = check_grow(c, c->eph, c->eph_n, &c->eph_cap, sizeof(*c->eph));
            e = &c->eph[c->eph_n];
            e->type = apfs_le32(p);
            e->subtype = apfs_le32(p + 4);
            e->size = apfs_le32(p + 8);
            e->fs_oid = apfs_le64(p + 16);
            e->oid = apfs_le64(p + 24);
            e->paddr = apfs_le64(p + 32);
            e->used = 0;
            if (e->size == 0 || e->size % c->bs != 0 || e->size > MAX_OBJECT || e->paddr < data ||
                e->paddr - data >= data_blocks ||
                e->size / c->bs > data_blocks - (e->paddr - data) ||
                find_ephemeral(c, e->oid) != NULL) {
                check_error(c, "(oid 0x%llx) cpm: invalid mapping of 0x%llx",
                            (unsigned long long)paddr, (unsigned long long)e->oid);
                ok = 0;
            }
            c->eph_n++;
        }
    }
    free(b);
    return ok;
}

static int read_ephemeral(struct check *c, uint64_t oid, const char *what, uint32_t type)
{
    const struct ephemeral *e = find_ephemeral(c, oid);
    uint8_t *b;
    int ok;

    if (e == NULL) {
        check_error(c, "%s: object 0x%llx is not in the checkpoint", what, (unsigned long long)oid);
        return 0;
    }
    b = check_alloc(c, e->size);
    ok = check_object(c, what, e->paddr, e->size, e->oid, APFS_OBJ_EPHEMERAL, type, 0, b);
    if (ok && (apfs_le64(b + 16) != c->xid || e->type != apfs_le32(b + 24) || e->subtype != 0)) {
        check_error(c, "(oid 0x%llx) %s: invalid o_xid, or not the type that its mapping has",
                    (unsigned long long)oid, what);
        ok = 0;
    }
    free(b);
    return ok;
}

/* The container object map, and the superblocks of the volumes in it. */
static int read_volumes(struct check *c, struct mappings *map, uint8_t *volumes, int *loose)
{
    const uint32_t most = apfs_le32(c->nx + NX(nx_max_file_systems));
    uint32_t snapshots = 0;
    uint32_t i;

    c->usage.now = &c->usage.omap;
    if (!check_omap(c, "om", apfs_le64(c->nx + NX(nx_omap_oid)), map, &snapshots))
        return 0;
    if (most > APFS_NX_MAX_FILE_SYSTEMS) {
        check_error(c, "nx: invalid nx_max_file_systems (%u)", most);
        return 0;
    }
    c->usage.now = &c->usage.volume;
    for (i = 0; i < APFS_NX_MAX_FILE_SYSTEMS; i++) {
        const uint64_t oid = apfs_le64(c->nx + NX(nx_fs_oid) + 8u * i);
        struct mapping *m;

        if (oid == 0)
            continue;
        m = i < most ? check_mapping(map, oid, c->xid) : NULL;
        if (m == NULL || m->size != c->bs) {
            check_error(c, "nx: volume %u (oid 0x%llx) has no mapping", i + 1u,
                        (unsigned long long)oid);
            return 0;
        }
        m->used = 1;
        if (!check_claim(c, "apfs", m->paddr, 1) ||
            !check_object(c, "apfs", m->paddr, c->bs, oid, APFS_OBJ_VIRTUAL, APFS_TYPE_FS, 0,
                          volumes + (size_t)i * c->bs))
            return 0;
        if (apfs_le32(volumes + (size_t)i * c->bs + FS(apfs_magic)) != APFS_FS_MAGIC_DISK) {
            check_error(c, "(oid 0x%llx) apfs: invalid apfs_magic", (unsigned long long)oid);
            return 0;
        }
    }
    /* Apple's tool takes an object that no volume has for one in use, and so its blocks. */
    *loose = 0;
    for (i = 0; i < map->n; i++) {
        if (map->m[i].used)
            continue;
        *loose = 1;
        if (!check_claim(c, "om", map->m[i].paddr, map->m[i].size / c->bs))
            return 0;
    }
    return 1;
}

static void forget_uses(struct check *c)
{
    bitmap_free(&c->used);
    bitmap_init(c, &c->used, c->blocks);
}

static int check_features(struct check *c, const uint8_t *nx)
{
    const uint64_t features = apfs_le64(nx + NX(nx_incompatible_features));

    if (features == APFS_NX_INCOMPAT_VERSION2)
        return 1;
    c->unavailable = 1;
    check_error(c, "nx: incompatible features 0x%llx are not supported",
                (unsigned long long)features);
    return 0;
}

/* The areas of the checkpoints stay where block 0 has them, and the container fits its device. */
static int same_container(struct check *c, const uint8_t *b, const uint8_t *zero)
{
    const uint64_t blocks = apfs_le64(b + NX(nx_block_count));
    const uint64_t desc = apfs_le64(b + NX(nx_xp_desc_base));
    const uint64_t data = apfs_le64(b + NX(nx_xp_data_base));

    if (desc != apfs_le64(zero + NX(nx_xp_desc_base)) ||
        data != apfs_le64(zero + NX(nx_xp_data_base)) ||
        apfs_le32(b + NX(nx_xp_desc_blocks)) != apfs_le32(zero + NX(nx_xp_desc_blocks)) ||
        apfs_le32(b + NX(nx_xp_data_blocks)) != apfs_le32(zero + NX(nx_xp_data_blocks)) ||
        blocks > c->options->bytes / c->bs ||
        blocks < desc + apfs_le32(b + NX(nx_xp_desc_blocks)) ||
        blocks < data + apfs_le32(b + NX(nx_xp_data_blocks))) {
        check_error(c, "nx: its size or its checkpoint areas are not those of the container");
        return 0;
    }
    c->blocks = blocks;
    return 1;
}

/* Whether everything that Apple's tool chooses a checkpoint by is good (probes D.1). */
static int try_checkpoint(struct check *c, const uint8_t *b, const uint8_t *zero,
                          const struct candidate *at, struct mappings *map, uint8_t *volumes,
                          int *loose)
{
    memcpy(c->nx, b, c->bs);
    c->xid = at->xid;
    map->n = 0;
    memset(&c->usage, 0, sizeof(c->usage));
    if (!same_container(c, b, zero))
        return 0;
    forget_uses(c);
    return read_map(c, b, at->index) &&
           read_ephemeral(c, apfs_le64(b + NX(nx_spaceman_oid)), "sm", APFS_TYPE_SPACEMAN) &&
           read_ephemeral(c, apfs_le64(b + NX(nx_reaper_oid)), "nr", APFS_TYPE_REAPER) &&
           read_volumes(c, map, volumes, loose);
}

/*
 * A checkpoint map that has no superblock behind it. When the place still holds an older one, a
 * power cut stopped the commit there, and that checkpoint never came about. When it holds nothing
 * that can be read, this may be all that is left of a checkpoint.
 */
static uint64_t lone_map(struct check *c, const uint8_t *zero, uint32_t index, const uint8_t *map)
{
    uint8_t *b;
    int older;

    if (apfs_le32(map + 32) != APFS_CHECKPOINT_MAP_LAST)
        return 0;
    b = check_alloc(c, c->bs);
    older = read_blocks(c, ring_block(c, zero, index + 1u), 1, b) &&
            apfs_obj_verify(b, c->bs) == APFS_ERR_OK && superblock_sound(c, b);
    free(b);
    return older ? 0 : apfs_le64(map + 16);
}

/* The newest checkpoint that can be used, and the newest that there is a trace of. */
static int choose_checkpoint(struct check *c, const uint8_t *zero, struct mappings *map,
                             uint8_t *volumes, int *loose)
{
    const uint32_t ring = apfs_le32(zero + NX(nx_xp_desc_blocks));
    struct candidate *list = check_alloc(c, (size_t)ring * sizeof(*list));
    uint8_t *b = check_alloc(c, c->bs);
    uint64_t newest = 0;
    char id[24];
    uint32_t n = 0;
    uint32_t i;
    int found = 0;

    for (i = 0; i < ring; i++) {
        const uint64_t paddr = ring_block(c, zero, i);
        uint32_t type;
        int good;

        if (!read_blocks(c, paddr, 1, b)) {
            check_warning(c, "checkpoint %u cannot be read", i);
            continue;
        }
        type = apfs_le32(b + 24) & APFS_OBJ_TYPE_MASK;
        good = apfs_obj_verify(b, c->bs) == APFS_ERR_OK;
        if (type != APFS_TYPE_NX_SUPERBLOCK && apfs_le32(b + NX(nx_magic)) != APFS_NX_MAGIC_DISK) {
            if (good && type == APFS_TYPE_CHECKPOINT_MAP && lone_map(c, zero, i, b) > newest)
                newest = apfs_le64(b + 16);
            continue;
        }
        if (!good) {
            check_spoiled(c, "object (oid 0x1): o_cksum (0x%llx) is invalid for object",
                          (unsigned long long)apfs_le64(b));
            check_warning(c, "checkpoint %u fsck_obj_phys failed", i);
        }
        else if (!superblock_sound(c, b)) {
            check_warning(c, "checkpoint %u: invalid nx_superblock", i);
        }
        else {
            list[n].index = i;
            list[n++].xid = apfs_le64(b + 16);
        }
        if (apfs_le64(b + 16) > newest && apfs_le64(b + 16) < UINT64_MAX / 2)
            newest = apfs_le64(b + 16);
    }
    c->quiet = 1;
    while (!found) {
        uint32_t best = 0;

        for (i = 1; i < n; i++) {
            if (list[i].xid > list[best].xid)
                best = i;
        }
        if (n == 0 || list[best].xid == 0)
            break;
        if (read_blocks(c, ring_block(c, zero, list[best].index), 1, b)) {
            snprintf(id, sizeof(id), "%llu", (unsigned long long)list[best].xid);
            check_say(c, SAY_CHECKPOINT, id);
            /* An older checkpoint must not stand in for one that this code cannot read. */
            c->quiet = 0;
            if (!check_features(c, b))
                break;
            c->quiet = 1;
            found = try_checkpoint(c, b, zero, &list[best], map, volumes, loose);
        }
        if (!found) {
            check_warning(c, "checkpoint %u (xid %llu) failed consistency check", list[best].index,
                          (unsigned long long)list[best].xid);
            list[best].xid = 0;
        }
    }
    c->quiet = 0;
    if (found) {
        c->result->xid = c->xid;
        if (newest > c->xid)
            c->result->lost_xid = newest;
    }
    free(b);
    free(list);
    return found;
}

/* ---- the whole ---- */

static int block0_sound(struct check *c, uint8_t *b)
{
    const uint64_t blocks = apfs_le64(b + NX(nx_block_count));
    const uint64_t desc = apfs_le64(b + NX(nx_xp_desc_base));
    const uint64_t data = apfs_le64(b + NX(nx_xp_data_base));
    const uint32_t desc_n = apfs_le32(b + NX(nx_xp_desc_blocks));
    const uint32_t data_n = apfs_le32(b + NX(nx_xp_data_blocks));

    if (apfs_obj_verify(b, c->bs) != APFS_ERR_OK || !superblock_sound(c, b) || blocks < 16 ||
        blocks > c->options->bytes / c->bs || blocks > UINT64_MAX / c->bs || desc == 0 ||
        desc_n < 2 || desc_n > MAX_RING || desc >= blocks || desc_n > blocks - desc || data == 0 ||
        data_n == 0 || data >= blocks || data_n > blocks - data)
        return 0;
    c->blocks = blocks;
    return 1;
}

/* What the volumes have set aside, and how much of that they use. Apple's tool says it, and passes
   the container. */
static void check_reserve(struct check *c, const uint8_t *sm, const uint8_t *volumes)
{
    uint64_t blocks = 0;
    uint64_t taken = 0;
    uint32_t i;

    for (i = 0; i < APFS_NX_MAX_FILE_SYSTEMS; i++) {
        const uint8_t *sb = volumes + (size_t)i * c->bs;
        const uint64_t reserve = apfs_le64(sb + FS(apfs_fs_reserve_block_count));
        const uint64_t used = apfs_le64(sb + FS(apfs_fs_alloc_count));

        if (apfs_le64(c->nx + NX(nx_fs_oid) + 8u * i) == 0)
            continue;
        blocks += reserve;
        taken += used < reserve ? used : reserve;
    }
    if (blocks != apfs_le64(sm + 184))
        check_warning(c, "sm: invalid sm_fs_reserve_block_count (%llu, expected %llu)",
                      (unsigned long long)apfs_le64(sm + 184), (unsigned long long)blocks);
    if (taken != apfs_le64(sm + 192))
        check_warning(c, "sm: invalid sm_fs_reserve_alloc_count (%llu, expected %llu)",
                      (unsigned long long)apfs_le64(sm + 192), (unsigned long long)taken);
}

static void check_container(struct check *c)
{
    struct mappings map = {0};
    uint8_t *zero = check_alloc(c, 65536);
    uint8_t *volumes = NULL;
    uint8_t *sm = NULL;
    uint32_t sm_size;
    uint32_t errors;
    uint32_t i;
    int loose = 0;

    c->bs = 4096;
    c->blocks = 16;
    c->host->block_size = 4096;
    if (!read_blocks(c, 0, 1, zero) || apfs_le32(zero + NX(nx_magic)) != APFS_NX_MAGIC_DISK) {
        check_error(c, "Device does not contain a valid APFS container.");
        check_say(c, SAY_BAD_CONTAINER_SUPERBLOCK);
        free(zero);
        return;
    }
    check_say(c, SAY_CONTAINER_SUPERBLOCK);
    c->bs = apfs_le32(zero + NX(nx_block_size));
    if (c->bs < 4096 || c->bs > 65536 || (c->bs & (c->bs - 1u)) != 0) {
        check_error(c, "nx: invalid nx_block_size (%u)", c->bs);
        check_say(c, SAY_BAD_CONTAINER_SUPERBLOCK);
        free(zero);
        return;
    }
    c->host->block_size = c->bs;
    if (!read_blocks(c, 0, 1, zero) || !block0_sound(c, zero)) {
        check_error(c, "object (oid 0x1): o_cksum (0x%llx) or a field is invalid in block 0",
                    (unsigned long long)apfs_le64(zero));
        check_say(c, SAY_BAD_CONTAINER_SUPERBLOCK);
        free(zero);
        return;
    }
    if (!check_features(c, zero)) {
        free(zero);
        return;
    }
    c->nx = check_alloc(c, c->bs);
    volumes = check_alloc(c, (size_t)APFS_NX_MAX_FILE_SYSTEMS * c->bs);
    if (!choose_checkpoint(c, zero, &map, volumes, &loose)) {
        if (!c->unavailable) {
            check_error(c, "no checkpoint can be used");
            check_say(c, SAY_BAD_CHECKPOINT);
        }
        goto out;
    }
    if (c->result->lost_xid != 0) {
        char lost[24];
        char kept[24];

        snprintf(lost, sizeof(lost), "%llu", (unsigned long long)c->result->lost_xid);
        snprintf(kept, sizeof(kept), "%llu", (unsigned long long)c->xid);
        check_say(c, SAY_LOST, lost, kept);
    }
    c->usage.now = &c->usage.container;
    check_claim(c, "nx", 0, 1);
    check_claim(c, "nx: descriptor area", apfs_le64(c->nx + NX(nx_xp_desc_base)),
                apfs_le32(c->nx + NX(nx_xp_desc_blocks)));
    check_claim(c, "nx: data area", apfs_le64(c->nx + NX(nx_xp_data_base)),
                apfs_le32(c->nx + NX(nx_xp_data_blocks)));
    if (apfs_le64(c->nx + NX(nx_efi_jumpstart)) != 0)
        check_claim(c, "nx: jumpstart", apfs_le64(c->nx + NX(nx_efi_jumpstart)), 1);
    if (apfs_le64(c->nx + NX(nx_keylocker) + 8) != 0)
        check_claim(c, "nx: keylocker", apfs_le64(c->nx + NX(nx_keylocker)),
                    apfs_le64(c->nx + NX(nx_keylocker) + 8));

    if (!c->options->quick) {
        check_say(c, SAY_SPACEMAN);
        sm = check_spaceman(c, &sm_size);
        if (sm == NULL) {
            check_say(c, SAY_BAD_SPACEMAN);
            goto out;
        }
        check_say(c, SAY_QUEUES);
        check_queue(c, sm + 200, 1);
        check_queue(c, sm + 240, 0);
    }
    check_say(c, SAY_OMAP);
    for (i = 0; loose && i < map.n; i++) {
        if (!map.m[i].used)
            check_warning(c, "om: nothing uses the object 0x%llx",
                          (unsigned long long)map.m[i].oid);
    }
    if (apfs_le64(c->nx + NX(nx_keylocker) + 8) != 0)
        check_say(c, SAY_KEYS);
    for (i = 0; i < APFS_NX_MAX_FILE_SYSTEMS; i++) {
        if (apfs_le64(c->nx + NX(nx_fs_oid) + 8u * i) == 0)
            continue;
        c->result->volumes++;
        if (c->options->only_volume == 0 || c->options->only_volume == i + 1u)
            check_volume(c, volumes + (size_t)i * c->bs, i + 1u);
    }
    /* Only when the uses of every volume are known can one be missing. */
    if (sm != NULL && c->options->only_volume == 0 && !c->unavailable) {
        check_say(c, SAY_SPACE);
        check_reserve(c, sm, volumes);
        errors = c->result->errors;
        check_space(c, sm);
        if (c->result->errors != errors)
            check_say(c, SAY_BAD_SPACE);
    }
    if (c->result->repairs != 0)
        check_say(c, SAY_REPAIRS);
    free(sm);
out:
    free(map.m);
    free(volumes);
    free(zero);
}

int apfs_check(struct apfs_host *host, const struct apfs_check_options *options,
               struct apfs_check_result *result)
{
    struct check c;
    int code;

    memset(result, 0, sizeof(*result));
    memset(&c, 0, sizeof(c));
    c.host = host;
    c.options = options;
    c.result = result;
    if (setjmp(c.stop) != 0)
        return APFS_CHECK_NO_MEMORY; /* what was allocated goes with the process */
    check_container(&c);
    if (options->warnings_fatal && result->warnings != 0)
        result->errors += result->warnings;
    if (c.locked)
        code = APFS_CHECK_LOCKED;
    else if (c.unavailable)
        code = APFS_CHECK_UNAVAILABLE;
    else
        code = result->errors != 0 ? APFS_CHECK_DAMAGED : APFS_CHECK_CLEAN;
    if (options->quick) {
        if (code == APFS_CHECK_DAMAGED)
            code = APFS_CHECK_DIRTY;
        check_say(&c, code == APFS_CHECK_CLEAN ? SAY_QUICK_CLEAN : SAY_QUICK_DIRTY);
    }
    else if (options->only_volume == 0) {
        check_say(&c, code == APFS_CHECK_CLEAN ? SAY_CONTAINER_OK : SAY_CONTAINER_INCOMPLETE,
                  options->device);
    }
    free(c.eph);
    free(c.nx);
    bitmap_free(&c.used);
    bitmap_free(&c.pool_used);
    return code;
}
