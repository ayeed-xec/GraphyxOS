/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include <apfs/apfs.h>
#include <apfs/btree.h>

#include "mem.h"

#define BTREE_HDR_SIZE 56u
#define BTREE_INFO_SIZE 40u
#define BTREE_MAX_LEVEL 16u
#define BTREE_MIN_BLOCK_SIZE 4096u
#define BTREE_MAX_BLOCK_SIZE 65536u
#define BTREE_NODE_FLAGS_MASK 0x1fu
#define BTREE_INFO_FLAGS_MASK 0x1ffu

static int pow2_in_range(uint32_t v, uint32_t lo, uint32_t hi)
{
    return v >= lo && v <= hi && (v & (v - 1)) == 0;
}

struct node_view {
    const uint8_t *buf;
    uint32_t node_size;
    uint32_t key_base;
    uint32_t toc_off;
    uint32_t ent_size;
    uint32_t nkeys;
    uint16_t flags;
    uint16_t level;
};

static int node_entry(const struct apfs_btree *tree, const struct node_view *v, uint32_t idx,
                      const uint8_t **key, uint32_t *key_len, const uint8_t **val,
                      uint32_t *val_len)
{
    uint32_t koff;
    uint32_t voff;
    uint32_t klen;
    uint32_t vlen;
    uint32_t val_end;
    uint32_t kpos;
    uint32_t vpos;
    uint32_t span;

    if (idx >= v->nkeys)
        return APFS_ERR_BOUNDS;
    val_end = v->node_size - ((v->flags & APFS_BTNODE_ROOT) ? BTREE_INFO_SIZE : 0u);
    if (v->flags & APFS_BTNODE_FIXED_KV_SIZE) {
        const uint8_t *e = v->buf + v->toc_off + (size_t)idx * 4u;
        koff = apfs_le16(e);
        voff = apfs_le16(e + 2);
        klen = tree->key_size;
        vlen = v->level > 0 ? 8u : tree->val_size;
    }
    else {
        const uint8_t *e = v->buf + v->toc_off + (size_t)idx * 8u;
        koff = apfs_le16(e);
        klen = apfs_le16(e + 2);
        voff = apfs_le16(e + 4);
        vlen = apfs_le16(e + 6);
    }
    if (v->key_base > val_end)
        return APFS_ERR_BOUNDS;
    span = val_end - v->key_base;
    if (klen == 0 || koff > span || klen > span - koff)
        return APFS_ERR_BOUNDS;
    /* A ghost record has no value and no bytes in the value area. */
    if (voff == 0xffffu && v->level == 0 && (tree->flags & APFS_BTREE_ALLOW_GHOSTS) &&
        ((v->flags & APFS_BTNODE_FIXED_KV_SIZE) != 0 || vlen == 0)) {
        *key = v->buf + v->key_base + koff;
        *key_len = klen;
        *val = NULL;
        *val_len = 0;
        return APFS_ERR_OK;
    }
    /* A value starts this far before the end, and ends there or earlier. */
    if (voff > val_end || vlen > voff)
        return APFS_ERR_BOUNDS;
    kpos = v->key_base + koff;
    vpos = val_end - voff;
    if (kpos < v->key_base || kpos + klen > val_end || kpos + klen < kpos)
        return APFS_ERR_BOUNDS;
    if (vpos < v->key_base)
        return APFS_ERR_BOUNDS;
    *key = v->buf + kpos;
    *key_len = klen;
    *val = v->buf + vpos;
    *val_len = vlen;
    return APFS_ERR_OK;
}

static int children_virtual(const struct apfs_btree *tree)
{
    return !(tree->flags & APFS_BTREE_PHYSICAL) && tree->resolve != NULL;
}

static int child_paddr(const struct apfs_btree *tree, uint64_t oid, uint64_t *paddr)
{
    if (!children_virtual(tree)) {
        *paddr = oid;
        return APFS_ERR_OK;
    }
    return tree->resolve(tree, oid, paddr);
}

static int node_setup(const struct apfs_btree *tree, const uint8_t *buf, uint64_t paddr,
                      int want_root, uint16_t want_level, int check_level, struct node_view *v)
{
    uint32_t type;
    uint16_t flags;
    uint16_t level;
    uint32_t nkeys;
    uint32_t toc_rel;
    uint32_t toc_len;
    uint32_t toc_off;
    uint32_t key_base;
    uint32_t ent_size;
    uint32_t want_type;
    uint64_t want_oid;
    uint32_t want_storage;
    int err;

    want_oid = want_root ? tree->root_oid : paddr;
    if (want_root)
        want_storage = tree->root_ephemeral ? APFS_OBJ_EPHEMERAL
                       : tree->root_virtual ? APFS_OBJ_VIRTUAL
                                            : APFS_OBJ_PHYSICAL;
    else
        want_storage = tree->root_ephemeral     ? APFS_OBJ_EPHEMERAL
                       : children_virtual(tree) ? APFS_OBJ_VIRTUAL
                                                : APFS_OBJ_PHYSICAL;
    if (apfs_le64(buf + 8) != want_oid)
        return APFS_ERR_TYPE;
    type = apfs_le32(buf + 24);
    if ((type & APFS_OBJ_STORAGETYPE_MASK) != want_storage || (type & APFS_OBJ_NOHEADER))
        return APFS_ERR_TYPE;
    want_type = want_root ? APFS_TYPE_BTREE : APFS_TYPE_BTREE_NODE;
    if ((type & APFS_OBJ_TYPE_MASK) != want_type)
        return APFS_ERR_TYPE;
    if (apfs_le32(buf + 28) != tree->subtype)
        return APFS_ERR_TYPE;
    flags = apfs_le16(buf + 32);
    level = apfs_le16(buf + 34);
    nkeys = apfs_le32(buf + 36);
    if ((flags & BTREE_NODE_FLAGS_MASK) != flags || (flags & APFS_BTNODE_NOHEADER))
        return APFS_ERR_UNSUPPORTED;
    if (((flags & APFS_BTNODE_ROOT) != 0) != (want_root != 0))
        return APFS_ERR_TYPE;
    if (((flags & APFS_BTNODE_LEAF) != 0) != (level == 0))
        return APFS_ERR_CORRUPT;
    if ((int)((flags & APFS_BTNODE_FIXED_KV_SIZE) != 0) != tree->fixed)
        return APFS_ERR_TYPE;
    if (level > BTREE_MAX_LEVEL)
        return APFS_ERR_CORRUPT;
    if (check_level && level != want_level)
        return APFS_ERR_CORRUPT;
    toc_rel = apfs_le16(buf + 40);
    toc_len = apfs_le16(buf + 42);
    toc_off = BTREE_HDR_SIZE + toc_rel;
    if (toc_off > tree->node_size || toc_len > tree->node_size - toc_off)
        return APFS_ERR_BOUNDS;
    if (want_root && toc_off + toc_len > tree->node_size - BTREE_INFO_SIZE)
        return APFS_ERR_BOUNDS;
    key_base = toc_off + toc_len;
    ent_size = tree->fixed ? 4u : 8u;
    if ((uint64_t)nkeys * ent_size > toc_len)
        return APFS_ERR_BOUNDS;
    if (nkeys > (tree->node_size - BTREE_HDR_SIZE) / ent_size)
        return APFS_ERR_BOUNDS;
    v->buf = buf;
    v->node_size = tree->node_size;
    v->key_base = key_base;
    v->toc_off = toc_off;
    v->ent_size = ent_size;
    v->nkeys = nkeys;
    v->flags = flags;
    v->level = level;
    if (nkeys > 0) {
        const uint8_t *k;
        const uint8_t *val;
        uint32_t kl;
        uint32_t vl;
        err = node_entry(tree, v, nkeys - 1, &k, &kl, &val, &vl);
        if (err != APFS_ERR_OK)
            return err;
    }
    return APFS_ERR_OK;
}

struct btree_cache_slot {
    uint64_t paddr;
    uint64_t oid;
    uint64_t xid;
    int used;
};

struct apfs_btree_cache {
    struct apfs_host *host;
    uint32_t slots;
    uint32_t next;
    uint32_t node_size;
    uint64_t max_xid;
    struct btree_cache_slot *slot;
    uint8_t *data;
};

static size_t btree_cache_bytes(uint32_t slots, uint32_t node_size)
{
    return sizeof(struct apfs_btree_cache) + (size_t)slots * sizeof(struct btree_cache_slot) +
           (size_t)slots * node_size;
}

int apfs_btree_cache_init(struct apfs_btree *tree, uint32_t slots, uint64_t max_xid)
{
    struct apfs_btree_cache *c;
    uint32_t i;

    if (tree == NULL || tree->host == NULL || tree->node_size == 0 || slots == 0 || slots > 1024 ||
        tree->cache != NULL)
        return APFS_ERR_INVAL;
    c = tree->host->alloc(btree_cache_bytes(slots, tree->node_size));
    if (c == NULL)
        return APFS_ERR_NOMEM;
    c->host = tree->host;
    c->slots = slots;
    c->next = 0;
    c->node_size = tree->node_size;
    c->max_xid = max_xid;
    c->slot = (struct btree_cache_slot *)(void *)(c + 1);
    c->data = (uint8_t *)(c->slot + slots);
    for (i = 0; i < slots; i++)
        c->slot[i].used = 0;
    tree->cache = c;
    return APFS_ERR_OK;
}

void apfs_btree_cache_free(struct apfs_btree *tree)
{
    struct apfs_btree_cache *c;

    if (tree == NULL || tree->cache == NULL)
        return;
    c = tree->cache;
    tree->cache = NULL;
    c->host->free(c, btree_cache_bytes(c->slots, c->node_size));
}

static const uint8_t *btree_cached(const struct apfs_btree *tree, uint64_t paddr, uint64_t oid)
{
    const struct apfs_btree_cache *c = tree->cache;
    uint32_t i;

    if (c == NULL || c->node_size != tree->node_size)
        return NULL;
    for (i = 0; i < c->slots; i++)
        if (c->slot[i].used && c->slot[i].paddr == paddr && c->slot[i].oid == oid &&
            c->slot[i].xid <= c->max_xid)
            return c->data + (size_t)i * c->node_size;
    return NULL;
}

/* A node in the memory of the host's cache, valid until the next call on the host. */
static int btree_borrow(const struct apfs_btree *tree, uint64_t paddr, const uint8_t **node)
{
    int rc = tree->host->borrow(tree->host->dev, paddr, node);

    if (rc == APFS_ERR_OK && tree->max_xid != 0 && apfs_le64(*node + 16) > tree->max_xid)
        rc = APFS_ERR_CORRUPT;
    return rc;
}

static int can_borrow(const struct apfs_btree *tree)
{
    return tree->host->borrow != NULL && tree->node_size == tree->block_size;
}

static int btree_read(const struct apfs_btree *tree, uint64_t paddr, uint64_t oid, uint8_t *buf)
{
    struct apfs_btree_cache *c = tree->cache;
    const uint8_t *hit;
    uint64_t xid;
    uint32_t i;
    int rc;

    if (paddr == 0 || paddr > UINT64_MAX / tree->block_size)
        return APFS_ERR_BOUNDS;
    if (can_borrow(tree)) {
        rc = btree_borrow(tree, paddr, &hit);
        if (rc == APFS_ERR_OK)
            apfs_copy(buf, hit, tree->node_size);
        return rc;
    }
    hit = btree_cached(tree, paddr, oid);
    if (hit != NULL) {
        apfs_copy(buf, hit, tree->node_size);
        return APFS_ERR_OK;
    }
    rc = tree->host->read_blocks(tree->host->dev, paddr, tree->node_size / tree->block_size, buf);
    if (rc != 0)
        return APFS_ERR_IO;
    rc = apfs_obj_verify(buf, tree->node_size);
    if (rc != APFS_ERR_OK)
        return rc;
    xid = apfs_le64(buf + 16);
    if (tree->max_xid != 0 && xid > tree->max_xid)
        return APFS_ERR_CORRUPT;
    if (c == NULL || c->node_size != tree->node_size)
        return APFS_ERR_OK;
    if (apfs_le64(buf + 8) != oid || xid > c->max_xid)
        return rc;
    i = c->next;
    c->next = (c->next + 1) % c->slots;
    c->slot[i].paddr = paddr;
    c->slot[i].oid = oid;
    c->slot[i].xid = xid;
    c->slot[i].used = 1;
    apfs_copy(c->data + (size_t)i * c->node_size, buf, c->node_size);
    return APFS_ERR_OK;
}

int apfs_btree_open(struct apfs_host *host, uint32_t block_size, uint64_t blocks, uint64_t root_oid,
                    uint32_t subtype, struct apfs_btree *tree)
{
    return apfs_btree_open_at(host, block_size, blocks, root_oid, root_oid, subtype, tree);
}

int apfs_btree_open_at(struct apfs_host *host, uint32_t block_size, uint64_t blocks,
                       uint64_t root_oid, uint64_t root_paddr, uint32_t subtype,
                       struct apfs_btree *tree)
{
    uint8_t *buf;
    uint32_t type;
    uint32_t storage;
    uint16_t flags;
    uint16_t level;
    uint32_t info_flags;
    uint32_t node_size;
    uint32_t key_size;
    uint32_t val_size;
    uint64_t info_off;
    struct node_view v;
    int err;
    int rc;

    if (tree == NULL)
        return APFS_ERR_INVAL;
    rc = apfs_host_check(host, 1);
    if (rc != APFS_ERR_OK)
        return rc;
    if (!pow2_in_range(block_size, BTREE_MIN_BLOCK_SIZE, BTREE_MAX_BLOCK_SIZE) || root_oid == 0 ||
        root_paddr == 0)
        return APFS_ERR_INVAL;
    buf = host->alloc(block_size);
    if (buf == NULL)
        return APFS_ERR_NOMEM;
    rc = host->read_blocks(host->dev, root_paddr, 1, buf);
    if (rc != 0) {
        host->free(buf, block_size);
        return APFS_ERR_IO;
    }
    err = apfs_obj_verify(buf, block_size);
    if (err != APFS_ERR_OK) {
        host->free(buf, block_size);
        return err;
    }
    if (apfs_le64(buf + 8) != root_oid) {
        host->free(buf, block_size);
        return APFS_ERR_TYPE;
    }
    type = apfs_le32(buf + 24);
    storage = type & APFS_OBJ_STORAGETYPE_MASK;
    if ((type & APFS_OBJ_TYPE_MASK) != APFS_TYPE_BTREE ||
        (storage != APFS_OBJ_PHYSICAL && storage != APFS_OBJ_VIRTUAL &&
         storage != APFS_OBJ_EPHEMERAL) ||
        (type & APFS_OBJ_NOHEADER) || apfs_le32(buf + 28) != subtype ||
        (storage == APFS_OBJ_PHYSICAL && root_oid != root_paddr)) {
        host->free(buf, block_size);
        return APFS_ERR_TYPE;
    }
    flags = apfs_le16(buf + 32);
    level = apfs_le16(buf + 34);
    if ((flags & BTREE_NODE_FLAGS_MASK) != flags || (flags & APFS_BTNODE_NOHEADER) ||
        !(flags & APFS_BTNODE_ROOT)) {
        host->free(buf, block_size);
        return APFS_ERR_TYPE;
    }
    info_off = (uint64_t)block_size - BTREE_INFO_SIZE;
    info_flags = apfs_le32(buf + info_off);
    node_size = apfs_le32(buf + info_off + 4);
    key_size = apfs_le32(buf + info_off + 8);
    val_size = apfs_le32(buf + info_off + 12);
    if (node_size != block_size) {
        host->free(buf, block_size);
        return APFS_ERR_UNSUPPORTED;
    }
    if ((info_flags & ~BTREE_INFO_FLAGS_MASK) != 0 || (info_flags & APFS_BTREE_NOHEADER)) {
        host->free(buf, block_size);
        return APFS_ERR_UNSUPPORTED;
    }
    if (key_size > block_size || val_size > block_size) {
        host->free(buf, block_size);
        return APFS_ERR_BOUNDS;
    }
    tree->host = host;
    tree->resolve = NULL;
    tree->resolve_ctx = NULL;
    tree->max_xid = 0;
    tree->damaged = 0;
    tree->cache = NULL;
    tree->block_size = block_size;
    tree->node_size = node_size;
    tree->key_size = key_size;
    tree->val_size = val_size;
    tree->flags = info_flags;
    tree->subtype = subtype;
    tree->root_oid = root_oid;
    tree->root_paddr = root_paddr;
    tree->root_level = level;
    tree->root_virtual = storage == APFS_OBJ_VIRTUAL;
    tree->root_ephemeral = storage == APFS_OBJ_EPHEMERAL;
    tree->fixed = (flags & APFS_BTNODE_FIXED_KV_SIZE) != 0;
    tree->longest_key = apfs_le32(buf + info_off + 16);
    tree->longest_val = apfs_le32(buf + info_off + 20);
    tree->key_count = apfs_le64(buf + info_off + 24);
    tree->node_count = apfs_le64(buf + info_off + 32);
    /* Each node is a block of its own, the root among them. */
    if (tree->node_count == 0 || tree->node_count > blocks) {
        host->free(buf, block_size);
        return APFS_ERR_CORRUPT;
    }
    if (tree->fixed) {
        if (key_size == 0 || key_size > BTREE_MAX_BLOCK_SIZE || val_size < 8 ||
            val_size > BTREE_MAX_BLOCK_SIZE) {
            host->free(buf, block_size);
            return APFS_ERR_BOUNDS;
        }
    }
    err = node_setup(tree, buf, root_paddr, 1, level, 1, &v);
    host->free(buf, block_size);
    return err;
}

int apfs_btree_find_le(const struct apfs_btree *tree, apfs_btree_cmp cmp, const void *target,
                       uint32_t target_len, struct apfs_btree_match *m)
{
    const int borrow = tree != NULL && tree->host != NULL && can_borrow(tree);
    uint8_t *buf = NULL;
    const uint8_t *node;
    uint64_t paddr;
    uint64_t oid;
    uint16_t level;
    int is_root;
    uint32_t depth;
    int err;
    uint32_t lo;
    uint32_t hi;
    uint32_t idx;
    const uint8_t *k;
    const uint8_t *val;
    uint32_t kl;
    uint32_t vl;
    struct node_view v;

    if (tree == NULL || tree->host == NULL || cmp == NULL || m == NULL || target == NULL ||
        target_len == 0)
        return APFS_ERR_INVAL;
    if (tree->node_size == 0 || tree->block_size == 0)
        return APFS_ERR_INVAL;
    if ((m->key != NULL && m->key_cap == 0) || (m->val != NULL && m->val_cap == 0))
        return APFS_ERR_INVAL;
    if (!borrow) {
        buf = tree->host->alloc(tree->node_size);
        if (buf == NULL)
            return APFS_ERR_NOMEM;
    }
    paddr = tree->root_paddr;
    oid = paddr;
    level = tree->root_level;
    is_root = 1;
    depth = 0;
    err = APFS_ERR_NOTFOUND;
    for (;;) {
        node = NULL;
        if (borrow) {
            err = paddr == 0 || paddr > UINT64_MAX / tree->block_size
                      ? APFS_ERR_BOUNDS
                      : btree_borrow(tree, paddr, &node);
            if (err != APFS_ERR_OK)
                break;
        }
        else if (paddr != 0 && paddr <= UINT64_MAX / tree->block_size) {
            node = btree_cached(tree, paddr, is_root ? tree->root_oid : oid);
        }
        if (node == NULL) {
            err = btree_read(tree, paddr, is_root ? tree->root_oid : oid, buf);
            if (err != APFS_ERR_OK)
                break;
            node = buf;
        }
        err = node_setup(tree, node, oid, is_root, level, 1, &v);
        if (err != APFS_ERR_OK)
            break;
        lo = 0;
        hi = v.nkeys;
        while (lo < hi) {
            uint32_t mid = lo + (hi - lo) / 2;
            int c;
            err = node_entry(tree, &v, mid, &k, &kl, &val, &vl);
            if (err != APFS_ERR_OK)
                break;
            c = cmp(k, kl, target, target_len);
            if (c <= 0)
                lo = mid + 1;
            else
                hi = mid;
        }
        if (err != APFS_ERR_OK)
            break;
        if (lo == 0) {
            err = APFS_ERR_NOTFOUND;
            break;
        }
        idx = lo - 1;
        err = node_entry(tree, &v, idx, &k, &kl, &val, &vl);
        if (err != APFS_ERR_OK)
            break;
        if (level == 0) {
            if (m->key != NULL) {
                if (kl > m->key_cap) {
                    err = APFS_ERR_OVERFLOW;
                    break;
                }
                apfs_copy(m->key, k, kl);
                m->key_len = kl;
            }
            else {
                m->key_len = kl;
            }
            if (m->val != NULL) {
                if (vl > m->val_cap) {
                    err = APFS_ERR_OVERFLOW;
                    break;
                }
                apfs_copy(m->val, val, vl);
                m->val_len = vl;
            }
            else {
                m->val_len = vl;
            }
            err = APFS_ERR_OK;
            break;
        }
        if (vl < 8) {
            err = APFS_ERR_CORRUPT;
            break;
        }
        oid = apfs_le64(val);
        err = child_paddr(tree, oid, &paddr);
        if (err != APFS_ERR_OK)
            break;
        if (paddr == 0 || paddr > UINT64_MAX / tree->block_size) {
            err = APFS_ERR_BOUNDS;
            break;
        }
        level--;
        is_root = 0;
        if (++depth > BTREE_MAX_LEVEL) {
            err = APFS_ERR_CORRUPT;
            break;
        }
    }
    if (buf != NULL)
        tree->host->free(buf, tree->node_size);
    return err;
}

/*
 * The entries from the first one that is not below the target, in key order. Only the first node
 * of each level is searched; every node after it lies wholly in range. A null comparison starts
 * at the first entry of the tree.
 */
struct walk_from {
    apfs_btree_cmp cmp;
    const void *target;
    uint32_t target_len;
    apfs_btree_walk_cb cb;
    void *arg;
};

static int walk_start(const struct apfs_btree *tree, const struct node_view *v,
                      const struct walk_from *w, uint32_t *start)
{
    uint32_t lo = 0;
    uint32_t hi = v->nkeys;

    while (lo < hi) {
        uint32_t mid = lo + (hi - lo) / 2;
        const uint8_t *k;
        const uint8_t *val;
        uint32_t kl;
        uint32_t vl;
        int err = node_entry(tree, v, mid, &k, &kl, &val, &vl);

        if (err != APFS_ERR_OK)
            return err;
        if (w->cmp(k, kl, w->target, w->target_len) < 0)
            lo = mid + 1;
        else
            hi = mid;
    }
    /* An index entry holds the lowest key below it: the target may lie in the child before. */
    *start = v->level > 0 && lo > 0 ? lo - 1 : lo;
    return APFS_ERR_OK;
}

/*
 * `left` is how many nodes the walk may still read. A tree reaches each of its nodes once, so a
 * walk that wants more than the tree has is in one where a node is named twice: without the count,
 * a few blocks that name each other a thousand times each keep it busy for years.
 */
static int walk_node(const struct apfs_btree *tree, uint64_t oid, uint64_t paddr, int is_root,
                     uint16_t level, const struct walk_from *w, int bounded, uint64_t *left)
{
    uint8_t *buf;
    struct node_view v;
    uint32_t first = 0;
    uint32_t i;
    int err;

    if (*left == 0)
        return APFS_ERR_CORRUPT;
    --*left;
    buf = tree->host->alloc(tree->node_size);
    if (buf == NULL)
        return APFS_ERR_NOMEM;
    err = btree_read(tree, paddr, is_root ? tree->root_oid : oid, buf);
    if (err == APFS_ERR_OK)
        err = node_setup(tree, buf, oid, is_root, level, 1, &v);
    if (err == APFS_ERR_OK && bounded)
        err = walk_start(tree, &v, w, &first);
    for (i = first; err == APFS_ERR_OK && i < v.nkeys; i++) {
        struct apfs_btree_entry e;
        uint64_t child;
        uint64_t child_pa;

        err = node_entry(tree, &v, i, &e.key, &e.key_len, &e.val, &e.val_len);
        if (err != APFS_ERR_OK)
            break;
        if (level == 0) {
            err = w->cb(&e, w->arg);
            continue;
        }
        if (e.val_len < 8) {
            err = APFS_ERR_CORRUPT;
            break;
        }
        child = apfs_le64(e.val);
        err = child_paddr(tree, child, &child_pa);
        if (err != APFS_ERR_OK)
            break;
        if (child_pa == 0 || child_pa > UINT64_MAX / tree->block_size) {
            err = APFS_ERR_BOUNDS;
            break;
        }
        /* node_setup holds the level to what the parent says, so this ends at the leaves. */
        err = walk_node(tree, child, child_pa, 0, (uint16_t)(level - 1), w, bounded && i == first,
                        left);
    }
    tree->host->free(buf, tree->node_size);
    return err;
}

int apfs_btree_walk_from(const struct apfs_btree *tree, apfs_btree_cmp cmp, const void *target,
                         uint32_t target_len, apfs_btree_walk_cb cb, void *arg)
{
    struct walk_from w;
    uint64_t left;

    if (tree == NULL || tree->host == NULL || cb == NULL)
        return APFS_ERR_INVAL;
    if (cmp != NULL && (target == NULL || target_len == 0))
        return APFS_ERR_INVAL;
    if (tree->root_oid == 0 || tree->root_paddr == 0 || tree->block_size == 0 ||
        tree->node_size == 0 || tree->root_level > BTREE_MAX_LEVEL)
        return APFS_ERR_INVAL;
    w.cmp = cmp;
    w.target = target;
    w.target_len = target_len;
    w.cb = cb;
    w.arg = arg;
    left = tree->node_count;
    return walk_node(tree, tree->root_paddr, tree->root_paddr, 1, tree->root_level, &w, cmp != NULL,
                     &left);
}

int apfs_btree_walk(const struct apfs_btree *tree, apfs_btree_walk_cb cb, void *arg)
{
    return apfs_btree_walk_from(tree, NULL, NULL, 0, cb, arg);
}

int apfs_btree_node_walk(const struct apfs_btree *tree, const uint8_t *node, uint64_t oid,
                         apfs_btree_walk_cb cb, void *arg)
{
    struct apfs_btree_entry e;
    struct node_view v;
    uint32_t i;
    int rc = node_setup(tree, node, oid, oid == tree->root_oid, 0, 0, &v);

    if (rc == APFS_ERR_OK && tree->max_xid != 0 && apfs_le64(node + 16) > tree->max_xid)
        rc = APFS_ERR_CORRUPT;
    for (i = 0; rc == APFS_ERR_OK && i < v.nkeys; i++) {
        rc = node_entry(tree, &v, i, &e.key, &e.key_len, &e.val, &e.val_len);
        if (rc == APFS_ERR_OK && v.level == 0)
            rc = cb(&e, arg);
    }
    return rc;
}

/* ---- copy-on-write updates ---- */

#define WR_BTOFF_INVALID 0xffffu
#define WR_PARTS 3u
#define WR_MAX_NODES ((BTREE_MAX_LEVEL + 2u) * WR_PARTS + 1u)

struct wr_ent {
    const uint8_t *key;
    uint32_t klen;
    const uint8_t *val; /* NULL for a ghost, or when the value is the child oid */
    uint32_t vlen;
    uint64_t oid; /* child oid of an index entry */
    int ghost;
};

/* A node in memory, with its entries. */
struct wr_node {
    uint64_t oid;
    uint64_t paddr;
    uint8_t *buf;
    struct wr_ent *e;
    uint32_t n;
    uint32_t cap;
    uint16_t level;
};

struct wr_frame {
    struct wr_node node;
    struct wr_node near; /* the neighbour that records moved from or to: its keys are in use */
    uint32_t pos;        /* the entry that the operation follows */
    int dirty;
};

/* A node of the new tree, built and not yet written. */
struct wr_new {
    uint64_t oid;
    uint64_t paddr;
    uint64_t old_paddr; /* the block it replaces, 0 for a new node; the same one when this
                           transaction allocated it */
    uint8_t *buf;       /* NULL when the node was given up again */
};

struct wr_gone {
    uint64_t oid;
    uint64_t paddr;
};

/*
 * An update builds every node it changes in memory, up to the root, and only then writes them. An
 * error before the first write leaves the tree as it was.
 */
struct wr_state {
    const struct apfs_btree_txn *txn;
    struct wr_frame path[BTREE_MAX_LEVEL + 1u];
    uint32_t depth;
    struct wr_new made[WR_MAX_NODES];
    uint32_t nmade;
    struct wr_gone gone[WR_MAX_NODES];
    uint32_t ngone;
    struct wr_node top; /* the child that a root with one child took over */
    uint32_t longest_key;
    uint32_t longest_val;
    uint64_t key_count;
    uint64_t node_count;
    int del;
};

static uint32_t wr_pad(const struct apfs_btree *tree, uint32_t len)
{
    if (tree->flags & APFS_BTREE_KV_NONALIGNED)
        return len;
    return (len + 7u) & ~7u;
}

static uint32_t wr_round8(uint32_t n)
{
    return (n + 7u) & ~7u;
}

/* Returns 1 and the table space size when n entries fit in a node at this level. */
static int wr_node_fits(const struct apfs_btree *tree, uint16_t level, int is_root,
                        const struct wr_ent *e, uint32_t n, uint32_t *toc_out)
{
    uint32_t end = tree->node_size - (is_root ? BTREE_INFO_SIZE : 0u);
    uint32_t toc;
    uint32_t used;
    uint32_t i;

    if (n > (tree->node_size - BTREE_HDR_SIZE) / 4u)
        return 0;
    if (tree->fixed) {
        uint32_t klen = tree->key_size;
        uint32_t vlen = level > 0 ? 8u : tree->val_size;
        uint32_t room = end - BTREE_HDR_SIZE;
        /* The table is as long as a node without a tree's description could need, in whole
           8 bytes, as macOS has it with every block size (probes Q.4). */
        uint32_t toc_bytes = ((tree->node_size - BTREE_HDR_SIZE) / (4u + klen + vlen) * 4u) & ~7u;
        /* Ghosts take less room than the table expects, so its length is a limit of its own. */
        if (toc_bytes > room || n > toc_bytes / 4u)
            return 0;
        used = 0;
        for (i = 0; i < n; i++) {
            if (e[i].klen != klen || (level > 0 && e[i].ghost) ||
                (!e[i].ghost && e[i].vlen != vlen))
                return 0;
            if (used > room - toc_bytes)
                return 0;
            used += klen;
            if (!e[i].ghost) {
                if (used > room - toc_bytes)
                    return 0;
                used += vlen;
            }
        }
        if (used > room - toc_bytes)
            return 0;
        *toc_out = toc_bytes;
        return 1;
    }
    toc = wr_round8(n != 0 ? n : 1u) * 8u;
    if (BTREE_HDR_SIZE + toc > end)
        return 0;
    used = 0;
    for (i = 0; i < n; i++) {
        uint32_t kp;
        uint32_t vp;
        if (e[i].klen == 0 || e[i].klen > tree->node_size || e[i].vlen > tree->node_size)
            return 0;
        kp = wr_pad(tree, e[i].klen);
        vp = e[i].ghost ? 0u : wr_pad(tree, e[i].vlen);
        if (kp > end - BTREE_HDR_SIZE - toc - used)
            return 0;
        used += kp;
        if (vp > end - BTREE_HDR_SIZE - toc - used)
            return 0;
        used += vp;
    }
    *toc_out = toc;
    return 1;
}

/*
 * Divides entries that are too many for one node; at[i] is the end of part i. macOS moves only the
 * last record to the new node, which is tried first; more move when the new record is larger than
 * the one moved. A large record between two halves of a full node needs three parts.
 */
static int wr_split(const struct apfs_btree *tree, uint16_t level, const struct wr_ent *e,
                    uint32_t n, uint32_t at[WR_PARTS], uint32_t *parts)
{
    uint32_t from = 0;
    uint32_t toc;
    uint32_t ln;
    uint32_t i;

    for (ln = n; ln-- > 1u;) {
        if (!wr_node_fits(tree, level, 0, &e[ln], n - ln, &toc))
            break;
        if (wr_node_fits(tree, level, 0, e, ln, &toc)) {
            at[0] = ln;
            at[1] = n;
            *parts = 2;
            return APFS_ERR_OK;
        }
    }
    for (i = 0; i < WR_PARTS; i++) {
        uint32_t len = 0;

        while (from + len < n && wr_node_fits(tree, level, 0, &e[from], len + 1u, &toc))
            len++;
        if (len == 0)
            return APFS_ERR_NOSPACE;
        from += len;
        at[i] = from;
        if (from == n) {
            *parts = i + 1u;
            return APFS_ERR_OK;
        }
    }
    return APFS_ERR_CORRUPT; /* no node on disk held these entries without overlaps */
}

/*
 * Divides them in the middle. Records that go into a full node which is the last one below its
 * parent have no right neighbour to move on to, and the node that the last record went to may be
 * below the next parent, out of reach: each would leave another node with a single one behind.
 */
static int wr_halve(const struct apfs_btree *tree, uint16_t level, const struct wr_ent *e,
                    uint32_t n, uint32_t at[WR_PARTS], uint32_t *parts)
{
    uint32_t all = 0;
    uint32_t left = 0;
    uint32_t toc;
    uint32_t ln = 0;
    uint32_t i;

    for (i = 0; i < n; i++)
        all += e[i].klen + e[i].vlen + 8u;
    while (ln + 1u < n && (left < all / 2u || ln == 0)) {
        left += e[ln].klen + e[ln].vlen + 8u;
        ln++;
    }
    if (!wr_node_fits(tree, level, 0, e, ln, &toc) ||
        !wr_node_fits(tree, level, 0, &e[ln], n - ln, &toc))
        return wr_split(tree, level, e, n, at, parts);
    at[0] = ln;
    at[1] = n;
    *parts = 2;
    return APFS_ERR_OK;
}

static void wr_build(const struct apfs_btree *tree, uint8_t *buf, uint16_t level, int is_root,
                     uint64_t oid, uint64_t xid, const struct wr_ent *e, uint32_t n, uint32_t toc,
                     uint64_t key_count, uint64_t node_count, uint32_t lk, uint32_t lv)
{
    uint32_t end = tree->node_size - (is_root ? BTREE_INFO_SIZE : 0u);
    uint32_t key_base = BTREE_HDR_SIZE + toc;
    uint32_t kpos = 0;
    uint32_t vpos = 0;
    uint32_t i;
    uint32_t storage = tree->root_ephemeral ? APFS_OBJ_EPHEMERAL
                       : tree->root_virtual ? APFS_OBJ_VIRTUAL
                                            : APFS_OBJ_PHYSICAL;
    uint16_t flags =
        (uint16_t)((is_root ? APFS_BTNODE_ROOT : 0u) | (level == 0 ? APFS_BTNODE_LEAF : 0u) |
                   (tree->fixed ? APFS_BTNODE_FIXED_KV_SIZE : 0u));

    apfs_zero(buf, tree->node_size);
    apfs_put_le64(buf + 8, oid);
    apfs_put_le64(buf + 16, xid);
    apfs_put_le32(buf + 24, storage | (is_root ? APFS_TYPE_BTREE : APFS_TYPE_BTREE_NODE));
    apfs_put_le32(buf + 28, tree->subtype);
    apfs_put_le16(buf + 32, flags);
    apfs_put_le16(buf + 34, level);
    apfs_put_le32(buf + 36, n);
    apfs_put_le16(buf + 40, 0);
    apfs_put_le16(buf + 42, (uint16_t)toc);
    apfs_put_le16(buf + 48, WR_BTOFF_INVALID);
    apfs_put_le16(buf + 50, 0);
    apfs_put_le16(buf + 52, WR_BTOFF_INVALID);
    apfs_put_le16(buf + 54, 0);

    for (i = 0; i < n; i++) {
        uint32_t kp = tree->fixed ? e[i].klen : wr_pad(tree, e[i].klen);
        uint32_t vp = e[i].ghost ? 0u : (tree->fixed ? e[i].vlen : wr_pad(tree, e[i].vlen));
        uint16_t voff = e[i].ghost ? WR_BTOFF_INVALID : (uint16_t)(vpos + vp);
        apfs_copy(buf + key_base + kpos, e[i].key, e[i].klen);
        if (!e[i].ghost && e[i].vlen != 0) {
            if (level > 0) {
                uint8_t ob[8];
                apfs_put_le64(ob, e[i].oid);
                apfs_copy(buf + end - vpos - vp, ob, 8);
            }
            else {
                apfs_copy(buf + end - vpos - vp, e[i].val, e[i].vlen);
            }
        }
        if (tree->fixed) {
            uint8_t *t = buf + BTREE_HDR_SIZE + (size_t)i * 4u;
            apfs_put_le16(t, (uint16_t)kpos);
            apfs_put_le16(t + 2, voff);
        }
        else {
            uint8_t *t = buf + BTREE_HDR_SIZE + (size_t)i * 8u;
            apfs_put_le16(t, (uint16_t)kpos);
            apfs_put_le16(t + 2, (uint16_t)e[i].klen);
            apfs_put_le16(t + 4, voff);
            apfs_put_le16(t + 6, (uint16_t)(e[i].ghost ? 0u : e[i].vlen));
        }
        kpos += kp;
        vpos += vp;
    }
    apfs_put_le16(buf + 44, (uint16_t)kpos);
    apfs_put_le16(buf + 46, (uint16_t)(end - vpos - key_base - kpos));
    if (is_root) {
        uint8_t *inf = buf + end;
        apfs_put_le32(inf, tree->flags);
        apfs_put_le32(inf + 4, tree->node_size);
        apfs_put_le32(inf + 8, tree->key_size);
        apfs_put_le32(inf + 12, tree->val_size);
        apfs_put_le32(inf + 16, lk);
        apfs_put_le32(inf + 20, lv);
        apfs_put_le64(inf + 24, key_count);
        apfs_put_le64(inf + 32, node_count);
    }
    apfs_put_le64(buf, apfs_fletcher64(buf, tree->node_size));
}

/* Checks the arguments of a new tree and describes it, without a node. */
static int tree_init(struct apfs_host *host, uint32_t block_size, uint32_t storage,
                     uint32_t subtype, uint32_t flags, uint32_t key_size, uint32_t val_size,
                     uint64_t root_oid, const struct apfs_btree_txn *txn, struct apfs_btree *tree)
{
    uint32_t toc;
    int rc;

    if (tree == NULL || txn == NULL || txn->alloc_node == NULL || txn->free_node == NULL)
        return APFS_ERR_INVAL;
    rc = apfs_host_check(host, 0);
    if (rc != APFS_ERR_OK)
        return rc;
    if (!pow2_in_range(block_size, BTREE_MIN_BLOCK_SIZE, BTREE_MAX_BLOCK_SIZE))
        return APFS_ERR_INVAL;
    if (storage != APFS_OBJ_PHYSICAL && storage != APFS_OBJ_VIRTUAL &&
        storage != APFS_OBJ_EPHEMERAL)
        return APFS_ERR_INVAL;
    if (storage != APFS_OBJ_PHYSICAL && root_oid == 0)
        return APFS_ERR_INVAL;
    if ((flags & ~BTREE_INFO_FLAGS_MASK) != 0 || (flags & APFS_BTREE_NOHEADER))
        return APFS_ERR_UNSUPPORTED;
    if ((flags & APFS_BTREE_PHYSICAL) != 0 && storage != APFS_OBJ_PHYSICAL)
        return APFS_ERR_INVAL;
    if ((flags & APFS_BTREE_EPHEMERAL) != 0 && storage != APFS_OBJ_EPHEMERAL)
        return APFS_ERR_INVAL;
    if (key_size > block_size || val_size > block_size || (key_size != 0 && val_size < 8))
        return APFS_ERR_BOUNDS;
    apfs_zero(tree, sizeof(*tree));
    tree->host = host;
    tree->block_size = block_size;
    tree->node_size = block_size;
    tree->key_size = key_size;
    tree->val_size = key_size == 0 ? 0 : val_size;
    tree->flags = flags;
    tree->subtype = subtype;
    tree->root_virtual = storage == APFS_OBJ_VIRTUAL;
    tree->root_ephemeral = storage == APFS_OBJ_EPHEMERAL;
    tree->fixed = key_size != 0;
    return wr_node_fits(tree, 0, 1, NULL, 0, &toc) ? APFS_ERR_OK : APFS_ERR_BOUNDS;
}

int apfs_btree_create(struct apfs_host *host, uint32_t block_size, uint32_t storage,
                      uint32_t subtype, uint32_t flags, uint32_t key_size, uint32_t val_size,
                      uint64_t root_oid, const struct apfs_btree_txn *txn, struct apfs_btree *tree)
{
    uint8_t *buf;
    uint64_t oid;
    uint64_t paddr = 0;
    uint32_t toc = 0;
    int rc = tree_init(host, block_size, storage, subtype, flags, key_size, val_size, root_oid, txn,
                       tree);

    if (rc != APFS_ERR_OK)
        return rc;
    buf = host->alloc(block_size);
    if (buf == NULL)
        return APFS_ERR_NOMEM;
    oid = storage == APFS_OBJ_PHYSICAL ? 0 : root_oid;
    rc = txn->alloc_node(txn->ctx, &oid, &paddr);
    if (rc == APFS_ERR_OK) {
        if (storage == APFS_OBJ_PHYSICAL)
            oid = paddr;
        (void)wr_node_fits(tree, 0, 1, NULL, 0, &toc);
        wr_build(tree, buf, 0, 1, oid, txn->xid, NULL, 0, toc, 0, 1, 0, 0);
        if (oid == 0 || paddr == 0)
            rc = APFS_ERR_BOUNDS;
        else if (host->write_blocks(host->dev, paddr, 1, buf) != 0)
            rc = APFS_ERR_IO;
        else if (storage != APFS_OBJ_PHYSICAL && txn->map_node != NULL)
            rc = txn->map_node(txn->ctx, oid, 0, paddr);
        if (rc != APFS_ERR_OK)
            txn->free_node(txn->ctx, oid, paddr);
    }
    host->free(buf, block_size);
    if (rc != APFS_ERR_OK)
        return rc;
    tree->root_oid = oid;
    tree->root_paddr = paddr;
    tree->node_count = 1;
    return APFS_ERR_OK;
}

static void wr_node_free(const struct apfs_btree *tree, struct wr_node *r)
{
    if (r->buf != NULL)
        tree->host->free(r->buf, tree->node_size);
    if (r->e != NULL)
        tree->host->free(r->e, (size_t)r->cap * sizeof(*r->e));
    apfs_zero(r, sizeof(*r));
}

static int wr_entries(const struct apfs_btree *tree, const struct node_view *v, struct wr_ent *e)
{
    uint32_t i;

    for (i = 0; i < v->nkeys; i++) {
        int err = node_entry(tree, v, i, &e[i].key, &e[i].klen, &e[i].val, &e[i].vlen);

        if (err != APFS_ERR_OK)
            return err;
        e[i].oid = 0;
        e[i].ghost = e[i].val == NULL;
        if (v->level > 0) {
            if (e[i].ghost || e[i].vlen != 8)
                return APFS_ERR_CORRUPT;
            e[i].oid = apfs_le64(e[i].val);
            e[i].val = NULL;
            if (e[i].oid == 0)
                return APFS_ERR_CORRUPT;
        }
    }
    return APFS_ERR_OK;
}

/* Loads a node: one that this operation built, or the one on disk. */
static int wr_load(const struct wr_state *s, const struct apfs_btree *tree, uint64_t oid,
                   int is_root, uint16_t level, struct wr_node *r)
{
    const struct wr_new *made = NULL;
    struct node_view v;
    uint32_t i;
    int err = APFS_ERR_OK;

    apfs_zero(r, sizeof(*r));
    for (i = 0; i < s->nmade; i++) {
        if (s->made[i].buf != NULL && s->made[i].oid == oid)
            made = &s->made[i];
    }
    r->oid = oid;
    r->level = level;
    if (made != NULL)
        r->paddr = made->paddr;
    else if (is_root)
        r->paddr = tree->root_paddr;
    else
        err = child_paddr(tree, oid, &r->paddr);
    if (err != APFS_ERR_OK)
        return err;
    r->buf = tree->host->alloc(tree->node_size);
    if (r->buf == NULL)
        return APFS_ERR_NOMEM;
    if (made != NULL)
        apfs_copy(r->buf, made->buf, tree->node_size);
    else
        err = btree_read(tree, r->paddr, oid, r->buf);
    if (err == APFS_ERR_OK)
        err = node_setup(tree, r->buf, oid, is_root, level, 1, &v);
    /* A copy keeps the known flags only: a tree with others, as encrypted ones have, stays. */
    if (err == APFS_ERR_OK &&
        ((apfs_le32(r->buf + 24) & ~(APFS_OBJ_STORAGETYPE_MASK | APFS_OBJ_TYPE_MASK)) != 0 ||
         (v.flags & ~(APFS_BTNODE_ROOT | APFS_BTNODE_LEAF | APFS_BTNODE_FIXED_KV_SIZE)) != 0))
        err = APFS_ERR_UNSUPPORTED;
    if (err == APFS_ERR_OK) {
        r->cap = v.nkeys + WR_PARTS; /* one entry can become as many as a node has parts */
        r->n = v.nkeys;
        r->e = tree->host->alloc((size_t)r->cap * sizeof(*r->e));
        err = r->e == NULL ? APFS_ERR_NOMEM : wr_entries(tree, &v, r->e);
    }
    if (err != APFS_ERR_OK)
        wr_node_free(tree, r);
    return err;
}

static int is_mapped(const struct apfs_btree *tree)
{
    return tree->root_virtual || tree->root_ephemeral;
}

/* Builds a node for these entries. It replaces the one at old_paddr, or is new when that is 0;
 *oid is the object id it replaces and then the one it has. */
static int wr_make(struct wr_state *s, const struct apfs_btree *tree, uint16_t level, int is_root,
                   const struct wr_ent *e, uint32_t n, uint32_t toc, uint64_t *oid,
                   uint64_t old_paddr)
{
    const struct apfs_btree_txn *txn = s->txn;
    struct wr_new *m = &s->made[s->nmade];
    uint32_t i;
    int rc;

    if (s->nmade == WR_MAX_NODES)
        return APFS_ERR_OVERFLOW;
    m->buf = tree->host->alloc(tree->node_size);
    if (m->buf == NULL)
        return APFS_ERR_NOMEM;
    m->oid = is_mapped(tree) ? *oid : 0;
    m->paddr = 0;
    m->old_paddr = old_paddr;
    if (old_paddr != 0 && txn->owns_node != NULL && txn->owns_node(txn->ctx, old_paddr)) {
        m->paddr = old_paddr;
    }
    else {
        rc = txn->alloc_node(txn->ctx, &m->oid, &m->paddr);
        if (rc != APFS_ERR_OK) {
            tree->host->free(m->buf, tree->node_size);
            m->buf = NULL;
            return rc;
        }
    }
    if (!is_mapped(tree))
        m->oid = m->paddr;
    s->nmade++;
    if (m->oid == 0 || m->paddr == 0 || m->paddr > UINT64_MAX / tree->block_size)
        return APFS_ERR_BOUNDS;
    for (i = 0; i < n; i++) {
        if (e[i].klen > s->longest_key)
            s->longest_key = e[i].klen;
        if (!e[i].ghost && e[i].vlen > s->longest_val)
            s->longest_val = e[i].vlen;
    }
    if (old_paddr == 0)
        s->node_count++;
    wr_build(tree, m->buf, level, is_root, m->oid, txn->xid, e, n, toc, s->key_count, s->node_count,
             s->longest_key, s->longest_val);
    *oid = m->oid;
    return APFS_ERR_OK;
}

/* Drops a node that the tree no longer reaches, which this operation may have built itself. */
static int wr_drop(struct wr_state *s, const struct apfs_btree *tree, const struct wr_node *r)
{
    uint64_t paddr = r->paddr;
    uint32_t i;

    for (i = 0; i < s->nmade; i++) {
        struct wr_new *m = &s->made[i];

        if (m->buf == NULL || m->oid != r->oid)
            continue;
        tree->host->free(m->buf, tree->node_size);
        m->buf = NULL;
        if (m->paddr != m->old_paddr)
            s->txn->free_node(s->txn->ctx, m->oid, m->paddr);
        paddr = m->old_paddr;
    }
    if (s->node_count == 0)
        return APFS_ERR_CORRUPT;
    s->node_count--;
    if (paddr == 0)
        return APFS_ERR_OK;
    if (s->ngone == WR_MAX_NODES)
        return APFS_ERR_OVERFLOW;
    s->gone[s->ngone].oid = is_mapped(tree) ? r->oid : paddr;
    s->gone[s->ngone].paddr = paddr;
    s->ngone++;
    return APFS_ERR_OK;
}

static void wr_ent_insert(struct wr_node *f, uint32_t at, const struct wr_ent *ent)
{
    uint32_t i;

    for (i = f->n; i > at; i--)
        f->e[i] = f->e[i - 1u];
    f->e[at] = *ent;
    f->n++;
}

static void wr_ent_remove(struct wr_node *f, uint32_t at)
{
    uint32_t i;

    for (i = at; i + 1u < f->n; i++)
        f->e[i] = f->e[i + 1u];
    f->n--;
}

static int same_bytes(const uint8_t *a, const uint8_t *b, uint32_t n)
{
    uint32_t i;

    for (i = 0; i < n; i++) {
        if (a[i] != b[i])
            return 0;
    }
    return 1;
}

/* Joins a node that a delete made smaller with its left neighbour when both fit in one. */
static int wr_merge_left(struct wr_state *s, const struct apfs_btree *tree, uint32_t idx,
                         int *merged)
{
    struct wr_frame *f = &s->path[idx];
    struct wr_frame *p = &s->path[idx - 1u];
    struct wr_node *l = &f->near;
    const uint16_t level = f->node.level;
    struct wr_ent *both;
    uint32_t total;
    uint32_t toc = 0;
    uint32_t i;
    uint64_t oid;
    int err = wr_load(s, tree, p->node.e[p->pos - 1u].oid, 0, level, l);

    *merged = 0;
    if (err != APFS_ERR_OK)
        return err;
    if (l->oid == f->node.oid || l->n == 0)
        return APFS_ERR_CORRUPT;
    total = l->n + f->node.n;
    both = tree->host->alloc((size_t)total * sizeof(*both));
    if (both == NULL)
        return APFS_ERR_NOMEM;
    for (i = 0; i < total; i++)
        both[i] = i < l->n ? l->e[i] : f->node.e[i - l->n];
    /* The last two children of the root stay two unless the root can take the entries itself. */
    if (wr_node_fits(tree, level, 0, both, total, &toc) &&
        (idx != 1u || p->node.n != 2u || wr_node_fits(tree, level, 1, both, total, &toc))) {
        (void)wr_node_fits(tree, level, 0, both, total, &toc);
        oid = l->oid;
        err = wr_make(s, tree, level, 0, both, total, toc, &oid, l->paddr);
        if (err == APFS_ERR_OK)
            err = wr_drop(s, tree, &f->node);
        if (err == APFS_ERR_OK) {
            p->node.e[p->pos - 1u].oid = oid;
            wr_ent_remove(&p->node, p->pos);
            p->dirty = 1;
            *merged = 1;
        }
    }
    tree->host->free(both, (size_t)total * sizeof(*both));
    return err;
}

/*
 * Moves the last records of a node that is too full to its right neighbour, as few as do. macOS
 * does this before it makes a new node, which gets the last record alone: without it every record
 * that goes into a full node would leave another node with a single one behind.
 */
static int wr_shift_right(struct wr_state *s, const struct apfs_btree *tree, uint32_t idx)
{
    struct wr_frame *f = &s->path[idx];
    struct wr_frame *p = &s->path[idx - 1u];
    struct wr_node *r = &f->near;
    struct wr_ent *entry = &p->node.e[p->pos + 1u];
    const uint16_t level = f->node.level;
    const uint32_t n = f->node.n;
    struct wr_ent *both;
    struct wr_ent ent;
    uint32_t total;
    uint32_t toc = 0;
    uint32_t keep;
    uint32_t i;
    int err = wr_load(s, tree, entry->oid, 0, level, r);

    if (err != APFS_ERR_OK)
        return err;
    if (r->oid == f->node.oid || r->n == 0)
        return APFS_ERR_CORRUPT;
    total = n + r->n;
    both = tree->host->alloc((size_t)total * sizeof(*both));
    if (both == NULL)
        return APFS_ERR_NOMEM;
    for (i = 0; i < total; i++)
        both[i] = i < n ? f->node.e[i] : r->e[i - n];
    for (keep = n - 1u; keep > 0; keep--) {
        if (!wr_node_fits(tree, level, 0, &both[keep], total - keep, &toc)) {
            keep = 0;
            break;
        }
        if (wr_node_fits(tree, level, 0, both, keep, &toc))
            break;
    }
    if (keep > 0) {
        ent = (struct wr_ent){both[keep].key, both[keep].klen, NULL, 8, r->oid, 0};
        (void)wr_node_fits(tree, level, 0, &both[keep], total - keep, &toc);
        err = wr_make(s, tree, level, 0, &both[keep], total - keep, toc, &ent.oid, r->paddr);
        if (err == APFS_ERR_OK) {
            *entry = ent;
            p->dirty = 1;
            f->node.n = keep;
        }
    }
    tree->host->free(both, (size_t)total * sizeof(*both));
    return err;
}

/* Whether a node on the path is the last of its level. */
static int wr_is_last(const struct wr_state *s, uint32_t idx)
{
    uint32_t i;

    for (i = 0; i < idx; i++) {
        if (s->path[i].pos + 1u < s->path[i].node.n)
            return 0;
    }
    return 1;
}

/* Builds what became of a changed node below the root and enters it in its parent. */
static int wr_finish_node(struct wr_state *s, const struct apfs_btree *tree, uint32_t idx)
{
    struct wr_frame *f = &s->path[idx];
    struct wr_frame *p = &s->path[idx - 1u];
    const uint16_t level = f->node.level;
    uint32_t at[WR_PARTS];
    uint32_t parts = 1;
    uint32_t from = 0;
    uint32_t toc = 0;
    uint32_t i;
    int err;

    if (!f->dirty)
        return APFS_ERR_OK;
    if (f->node.n == 0) {
        wr_ent_remove(&p->node, p->pos);
        p->dirty = 1;
        return wr_drop(s, tree, &f->node);
    }
    if (s->del && p->pos > 0) {
        int merged;

        err = wr_merge_left(s, tree, idx, &merged);
        if (err != APFS_ERR_OK || merged)
            return err;
    }
    if (!s->del && p->pos + 1u < p->node.n &&
        !wr_node_fits(tree, level, 0, f->node.e, f->node.n, &toc)) {
        err = wr_shift_right(s, tree, idx);
        if (err != APFS_ERR_OK)
            return err;
    }
    at[0] = f->node.n;
    if (!wr_node_fits(tree, level, 0, f->node.e, f->node.n, &toc)) {
        err = p->pos + 1u == p->node.n && !wr_is_last(s, idx)
                  ? wr_halve(tree, level, f->node.e, f->node.n, at, &parts)
                  : wr_split(tree, level, f->node.e, f->node.n, at, &parts);
        if (err != APFS_ERR_OK)
            return err;
    }
    for (i = 0; i < parts; i++) {
        const struct wr_ent *e = &f->node.e[from];
        struct wr_ent ent = {e->key, e->klen, NULL, 8, i == 0 ? f->node.oid : 0, 0};
        struct wr_ent *old = &p->node.e[p->pos];

        if (!wr_node_fits(tree, level, 0, e, at[i] - from, &toc))
            return APFS_ERR_CORRUPT;
        err =
            wr_make(s, tree, level, 0, e, at[i] - from, toc, &ent.oid, i == 0 ? f->node.paddr : 0);
        if (err != APFS_ERR_OK)
            return err;
        from = at[i];
        if (i > 0) {
            wr_ent_insert(&p->node, p->pos + i, &ent);
            p->dirty = 1;
        }
        else if (old->oid != ent.oid || old->klen != ent.klen ||
                 !same_bytes(old->key, ent.key, ent.klen)) {
            *old = ent;
            p->dirty = 1;
        }
    }
    return APFS_ERR_OK;
}

static int wr_finish_root(struct wr_state *s, struct apfs_btree *tree, uint16_t *level_out,
                          uint64_t *oid_out)
{
    struct wr_node *r = &s->path[0].node;
    const uint64_t old_paddr = r->paddr;
    struct wr_ent top[WR_PARTS];
    const struct wr_ent *e;
    uint16_t level = r->level;
    uint32_t toc = 0;
    uint32_t n;
    int err;

    *level_out = level;
    *oid_out = tree->root_oid;
    if (!s->path[0].dirty && s->key_count == tree->key_count && s->node_count == tree->node_count &&
        s->longest_key == tree->longest_key && s->longest_val == tree->longest_val)
        return APFS_ERR_OK;
    e = r->e;
    n = r->n;
    /* A root with one child takes over what the child holds, if there is room for it. */
    while (s->del && level > 0 && n == 1) {
        struct wr_node c;

        err = wr_load(s, tree, e[0].oid, 0, (uint16_t)(level - 1u), &c);
        if (err != APFS_ERR_OK)
            return err;
        if (!wr_node_fits(tree, c.level, 1, c.e, c.n, &toc)) {
            wr_node_free(tree, &c);
            break;
        }
        wr_node_free(tree, &s->top);
        s->top = c;
        err = wr_drop(s, tree, &c);
        if (err != APFS_ERR_OK)
            return err;
        level--;
        e = c.e;
        n = c.n;
    }
    if (n == 0)
        level = 0;
    if (!wr_node_fits(tree, level, 1, e, n, &toc)) {
        uint32_t at[WR_PARTS] = {n, 0, 0};
        uint32_t parts = 1;
        uint32_t from = 0;
        uint32_t i;

        if (level >= BTREE_MAX_LEVEL)
            return APFS_ERR_OVERFLOW;
        err = n < 2u ? APFS_ERR_NOSPACE : wr_split(tree, level, e, n, at, &parts);
        for (i = 0; err == APFS_ERR_OK && i < parts; i++) {
            const struct wr_ent ent = {e[from].key, e[from].klen, NULL, 8, 0, 0};

            top[i] = ent;
            if (!wr_node_fits(tree, level, 0, &e[from], at[i] - from, &toc))
                return APFS_ERR_CORRUPT;
            err = wr_make(s, tree, level, 0, &e[from], at[i] - from, toc, &top[i].oid, 0);
            from = at[i];
        }
        if (err != APFS_ERR_OK)
            return err;
        level++;
        e = top;
        n = parts;
        if (!wr_node_fits(tree, level, 1, e, n, &toc))
            return APFS_ERR_NOSPACE;
    }
    *level_out = level;
    return wr_make(s, tree, level, 1, e, n, toc, oid_out, old_paddr);
}

/* Writes the new nodes, those that go over a block of this transaction last: until then the tree
   on disk and in memory is the old one. */
static int wr_write(struct wr_state *s, struct apfs_btree *tree)
{
    const struct apfs_btree_txn *txn = s->txn;
    uint32_t i;
    int over;
    int rc;

    for (over = 0; over < 2; over++) {
        for (i = 0; i < s->nmade; i++) {
            const struct wr_new *m = &s->made[i];

            if (m->buf == NULL || (m->paddr == m->old_paddr) != over)
                continue;
            tree->damaged |= over;
            if (tree->host->write_blocks(tree->host->dev, m->paddr, 1, m->buf) != 0)
                return APFS_ERR_IO;
        }
    }
    tree->damaged = 1;
    for (i = 0; i < s->nmade; i++) {
        const struct wr_new *m = &s->made[i];

        if (m->buf == NULL || m->paddr == m->old_paddr)
            continue;
        if (is_mapped(tree)) {
            rc = txn->map_node(txn->ctx, m->oid, m->old_paddr, m->paddr);
            if (rc != APFS_ERR_OK)
                return rc;
        }
        else if (m->old_paddr != 0) {
            txn->free_node(txn->ctx, m->old_paddr, m->old_paddr);
        }
    }
    for (i = 0; i < s->ngone; i++) {
        if (is_mapped(tree)) {
            rc = txn->map_node(txn->ctx, s->gone[i].oid, s->gone[i].paddr, 0);
            if (rc != APFS_ERR_OK)
                return rc;
        }
        else {
            txn->free_node(txn->ctx, s->gone[i].oid, s->gone[i].paddr);
        }
    }
    tree->damaged = 0;
    return APFS_ERR_OK;
}

/* Finds the leaf for a key; *at is the first record that is not below it. */
static int wr_descend(struct wr_state *s, const struct apfs_btree *tree, apfs_btree_cmp cmp,
                      const void *key, uint32_t key_len, uint32_t *at)
{
    uint64_t oid = tree->root_oid;
    uint16_t level = tree->root_level;

    for (;;) {
        struct wr_frame *f = &s->path[s->depth];
        uint32_t lo = 0;
        uint32_t hi;
        int err = wr_load(s, tree, oid, s->depth == 0, level, &f->node);

        if (err != APFS_ERR_OK)
            return err;
        s->depth++;
        hi = f->node.n;
        while (lo < hi) {
            const uint32_t mid = lo + (hi - lo) / 2u;
            const int c = cmp(f->node.e[mid].key, f->node.e[mid].klen, key, key_len);

            if (level > 0 ? c <= 0 : c < 0)
                lo = mid + 1u;
            else
                hi = mid;
        }
        if (level == 0) {
            *at = lo;
            return APFS_ERR_OK;
        }
        if (f->node.n == 0)
            return APFS_ERR_CORRUPT;
        f->pos = lo == 0 ? 0u : lo - 1u;
        oid = f->node.e[f->pos].oid;
        level--;
    }
}

static int wr_change(struct wr_state *s, const struct wr_ent *ent, uint32_t at, int found,
                     uint32_t flags)
{
    struct wr_frame *f = &s->path[s->depth - 1u];

    f->dirty = 1;
    if (s->del) {
        if (!found)
            return APFS_ERR_NOTFOUND;
        if (s->key_count == 0)
            return APFS_ERR_CORRUPT;
        wr_ent_remove(&f->node, at);
        s->key_count--;
    }
    else if (found) {
        if ((flags & APFS_BTREE_INSERT_REPLACE) == 0)
            return APFS_ERR_KEYORDER;
        f->node.e[at].val = ent->val;
        f->node.e[at].vlen = ent->vlen;
        f->node.e[at].ghost = ent->ghost;
    }
    else {
        wr_ent_insert(&f->node, at, ent);
        s->key_count++;
    }
    return APFS_ERR_OK;
}

static int wr_check(const struct apfs_btree *tree, const struct apfs_btree_txn *txn)
{
    if (tree == NULL || tree->host == NULL || txn == NULL || txn->alloc_node == NULL ||
        txn->free_node == NULL || tree->host->write_blocks == NULL)
        return APFS_ERR_INVAL;
    if ((tree->flags & (APFS_BTREE_HASHED | APFS_BTREE_NOHEADER)) != 0)
        return APFS_ERR_UNSUPPORTED;
    if (is_mapped(tree) && (tree->resolve == NULL || txn->map_node == NULL))
        return APFS_ERR_INVAL;
    if (tree->node_size == 0 || tree->root_level > BTREE_MAX_LEVEL ||
        tree->node_size != tree->block_size)
        return APFS_ERR_CORRUPT;
    return tree->damaged ? APFS_ERR_IO : APFS_ERR_OK;
}

static int wr_run(struct apfs_btree *tree, const struct apfs_btree_txn *txn, apfs_btree_cmp cmp,
                  const struct wr_ent *ent, uint32_t flags, int del)
{
    struct apfs_host *host;
    struct wr_state *s;
    uint64_t root_oid = 0;
    uint64_t root_paddr;
    uint16_t root_level = 0;
    uint32_t at = 0;
    uint32_t i;
    int err = wr_check(tree, txn);

    if (err != APFS_ERR_OK)
        return err;
    host = tree->host;
    s = host->alloc(sizeof(*s));
    if (s == NULL)
        return APFS_ERR_NOMEM;
    apfs_zero(s, sizeof(*s));
    s->txn = txn;
    s->del = del;
    s->longest_key = tree->longest_key;
    s->longest_val = tree->longest_val;
    s->key_count = tree->key_count;
    s->node_count = tree->node_count;
    err = wr_descend(s, tree, cmp, ent->key, ent->klen, &at);
    if (err == APFS_ERR_OK) {
        const struct wr_node *leaf = &s->path[s->depth - 1u].node;
        const int found =
            at < leaf->n && cmp(leaf->e[at].key, leaf->e[at].klen, ent->key, ent->klen) == 0;

        err = wr_change(s, ent, at, found, flags);
    }
    for (i = s->depth; err == APFS_ERR_OK && i-- > 1u;)
        err = wr_finish_node(s, tree, i);
    if (err == APFS_ERR_OK)
        err = wr_finish_root(s, tree, &root_level, &root_oid);
    if (err == APFS_ERR_OK) {
        err = wr_write(s, tree);
        if (tree->cache != NULL) {
            for (i = 0; i < tree->cache->slots; i++)
                tree->cache->slot[i].used = 0;
        }
    }
    root_paddr = tree->root_paddr;
    for (i = 0; i < s->nmade; i++) {
        const struct wr_new *m = &s->made[i];

        if (m->buf == NULL)
            continue;
        if (err == APFS_ERR_OK && m->oid == root_oid)
            root_paddr = m->paddr;
        if (err != APFS_ERR_OK && !tree->damaged && m->paddr != m->old_paddr)
            txn->free_node(txn->ctx, m->oid, m->paddr);
        host->free(m->buf, tree->node_size);
    }
    if (err == APFS_ERR_OK) {
        tree->root_oid = root_oid;
        tree->root_paddr = root_paddr;
        tree->root_level = root_level;
        tree->key_count = s->key_count;
        tree->node_count = s->node_count;
        tree->longest_key = s->longest_key;
        tree->longest_val = s->longest_val;
        if (tree->max_xid != 0 && tree->max_xid < txn->xid)
            tree->max_xid = txn->xid;
    }
    for (i = 0; i <= BTREE_MAX_LEVEL; i++) {
        wr_node_free(tree, &s->path[i].node);
        wr_node_free(tree, &s->path[i].near);
    }
    wr_node_free(tree, &s->top);
    host->free(s, sizeof(*s));
    return err;
}

int apfs_btree_insert(struct apfs_btree *tree, const struct apfs_btree_txn *txn, apfs_btree_cmp cmp,
                      const void *key, uint32_t key_len, const void *val, uint32_t val_len,
                      uint32_t flags)
{
    const struct wr_ent ent = {key, key_len, val, val_len, 0, val == NULL};
    struct wr_ent index[WR_PARTS + 1u];
    uint32_t toc;
    uint32_t i;

    if (tree == NULL || cmp == NULL || key == NULL || key_len == 0 ||
        (flags & ~APFS_BTREE_INSERT_REPLACE) != 0)
        return APFS_ERR_INVAL;
    if (ent.ghost && (val_len != 0 || !(tree->flags & APFS_BTREE_ALLOW_GHOSTS)))
        return APFS_ERR_INVAL;
    if (tree->fixed && (key_len != tree->key_size || (!ent.ghost && val_len != tree->val_size)))
        return APFS_ERR_INVAL;
    /* The record has to fit a node, and its key a root of the few entries that a split makes. */
    for (i = 0; i <= WR_PARTS; i++) {
        index[i] = ent;
        index[i].vlen = 8;
        index[i].ghost = 0;
    }
    if (!wr_node_fits(tree, 0, 1, &ent, 1, &toc) ||
        !wr_node_fits(tree, 1, 1, index, WR_PARTS + 1u, &toc))
        return APFS_ERR_NOSPACE;
    return wr_run(tree, txn, cmp, &ent, flags, 0);
}

int apfs_btree_delete(struct apfs_btree *tree, const struct apfs_btree_txn *txn, apfs_btree_cmp cmp,
                      const void *key, uint32_t key_len)
{
    const struct wr_ent ent = {key, key_len, NULL, 0, 0, 0};

    if (tree == NULL || cmp == NULL || key == NULL || key_len == 0 ||
        (tree->fixed && key_len != tree->key_size))
        return APFS_ERR_INVAL;
    return wr_run(tree, txn, cmp, &ent, 0, 1);
}

/* ---- a whole tree at once ---- */

/* The first key of a node and its object id: an entry of the level above. */
struct bulk_level {
    uint8_t *key; /* key_size bytes for each node */
    uint64_t *oid;
    uint32_t nodes;
};

static int bulk_node(struct apfs_btree *tree, const struct apfs_btree_txn *txn, uint16_t level,
                     int is_root, const struct wr_ent *e, uint32_t n, uint64_t *oid, uint8_t *buf)
{
    uint64_t paddr = 0;
    uint32_t toc = 0;
    int rc;

    if (!wr_node_fits(tree, level, is_root, e, n, &toc))
        return APFS_ERR_CORRUPT;
    rc = txn->alloc_node(txn->ctx, oid, &paddr);
    if (rc != APFS_ERR_OK)
        return rc;
    if (!is_mapped(tree))
        *oid = paddr;
    wr_build(tree, buf, level, is_root, *oid, txn->xid, e, n, toc, tree->key_count,
             tree->node_count, tree->longest_key, tree->longest_val);
    if (tree->host->write_blocks(tree->host->dev, paddr, 1, buf) != 0)
        return APFS_ERR_IO;
    if (is_root) {
        tree->root_oid = *oid;
        tree->root_paddr = paddr;
        tree->root_level = level;
    }
    return is_mapped(tree) && txn->map_node != NULL ? txn->map_node(txn->ctx, *oid, 0, paddr)
                                                    : APFS_ERR_OK;
}

static uint32_t bulk_nodes(uint64_t records, uint32_t per_root, uint32_t per_node)
{
    const uint64_t nodes = (records + per_node - 1u) / per_node;

    if (records <= per_root)
        return 1;
    return nodes < 2u ? 2u : nodes > 0xffffffffu ? 0xffffffffu : (uint32_t)nodes;
}

int apfs_btree_build(struct apfs_host *host, uint32_t block_size, uint32_t storage,
                     uint32_t subtype, uint32_t flags, uint32_t key_size, uint32_t val_size,
                     uint64_t root_oid, const struct apfs_btree_txn *txn, uint64_t records,
                     apfs_btree_next next, void *arg, struct apfs_btree *tree)
{
    const uint32_t rec = key_size + val_size;
    struct bulk_level below = {NULL, NULL, 0};
    struct wr_ent *e = NULL;
    uint8_t *data = NULL;
    uint8_t *buf = NULL;
    uint32_t per_root;
    uint32_t per_node;
    uint32_t nodes;
    uint32_t cap;
    uint64_t n;
    uint16_t level = 0;
    int rc = tree_init(host, block_size, storage, subtype, flags, key_size, val_size, root_oid, txn,
                       tree);

    if (rc != APFS_ERR_OK)
        return rc;
    if (next == NULL || key_size == 0)
        return APFS_ERR_INVAL;
    per_root = (block_size - BTREE_HDR_SIZE - BTREE_INFO_SIZE) / 4u;
    per_node = (block_size - BTREE_HDR_SIZE) / 4u;
    cap = per_node;
    e = host->alloc((size_t)cap * sizeof(*e));
    if (e == NULL)
        return APFS_ERR_NOMEM;
    apfs_zero(e, (size_t)cap * sizeof(*e));
    /* How many records without ghosts fit; an index entry is never the larger one. */
    for (n = 0; n < cap; n++) {
        e[n].klen = key_size;
        e[n].vlen = val_size;
    }
    while (per_root > 0 && !wr_node_fits(tree, 0, 1, e, per_root, &nodes))
        per_root--;
    while (per_node > 0 && !wr_node_fits(tree, 0, 0, e, per_node, &nodes))
        per_node--;
    if (per_root < 3u) {
        rc = APFS_ERR_BOUNDS;
        goto out;
    }
    tree->key_count = records;
    tree->longest_key = records != 0 ? key_size : 0;
    tree->node_count = 1;
    for (n = records; n > per_root;) {
        n = bulk_nodes(n, per_root, per_node);
        tree->node_count += n;
    }
    nodes = bulk_nodes(records, per_root, per_node);
    data = host->alloc((size_t)per_node * rec);
    buf = host->alloc(block_size);
    below.nodes = nodes;
    below.key = host->alloc((size_t)nodes * key_size);
    below.oid = host->alloc((size_t)nodes * sizeof(*below.oid));
    if (data == NULL || buf == NULL || below.key == NULL || below.oid == NULL) {
        rc = APFS_ERR_NOMEM;
        goto out;
    }
    for (n = records;; n = nodes, nodes = bulk_nodes(n, per_root, per_node), level++) {
        const uint64_t each = n / nodes;
        const uint64_t more = n % nodes;
        uint64_t from = 0;
        uint32_t i;

        for (i = 0; i < nodes; i++) {
            const uint32_t len = (uint32_t)(each + (i < more ? 1u : 0u));
            uint64_t oid = nodes == 1u && is_mapped(tree) ? root_oid : 0;
            uint32_t j;

            for (j = 0; j < len; j++) {
                uint8_t *k = data + (size_t)j * rec;

                e[j].key = k;
                e[j].klen = key_size;
                e[j].ghost = 0;
                e[j].vlen = level == 0 ? val_size : 8u;
                e[j].val = level == 0 ? k + key_size : NULL;
                if (level == 0) {
                    rc = next(arg, k, k + key_size, &e[j].ghost);
                    if (rc != APFS_ERR_OK)
                        goto out;
                    if (!e[j].ghost)
                        tree->longest_val = val_size;
                }
                else {
                    apfs_copy(k, below.key + (size_t)(from + j) * key_size, key_size);
                    e[j].oid = below.oid[from + j];
                    if (tree->longest_val < 8u)
                        tree->longest_val = 8u;
                }
            }
            from += len;
            rc = bulk_node(tree, txn, level, nodes == 1u, e, len, &oid, buf);
            if (rc != APFS_ERR_OK)
                goto out;
            /* Node i of this level takes the place of a node of the level below that was used. */
            if (len != 0)
                apfs_copy(below.key + (size_t)i * key_size, data, key_size);
            below.oid[i] = oid;
        }
        if (nodes == 1u)
            break;
    }
out:
    host->free(e, (size_t)cap * sizeof(*e));
    if (data != NULL)
        host->free(data, (size_t)per_node * rec);
    if (buf != NULL)
        host->free(buf, block_size);
    if (below.key != NULL)
        host->free(below.key, (size_t)below.nodes * key_size);
    if (below.oid != NULL)
        host->free(below.oid, (size_t)below.nodes * sizeof(*below.oid));
    return rc;
}
