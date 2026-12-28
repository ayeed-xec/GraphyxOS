/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include <apfs/apfs.h>
#include <apfs/btree.h>

#define BTREE_HDR_SIZE 56u
#define BTREE_INFO_SIZE 40u
#define BTREE_MAX_LEVEL 16u
#define BTREE_MIN_BLOCK_SIZE 4096u
#define BTREE_MAX_BLOCK_SIZE 65536u
#define BTREE_NODE_FLAGS_MASK 0x1fu
#define BTREE_INFO_FLAGS_MASK 0x1ffu

static void copy_bytes(void *dst, const void *src, uint32_t n)
{
    uint8_t *d = dst;
    const uint8_t *s = src;
    uint32_t i;
    for (i = 0; i < n; i++)
        d[i] = s[i];
}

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

static int btree_read(const struct apfs_btree *tree, uint64_t paddr, uint64_t oid, uint8_t *buf)
{
    struct apfs_btree_cache *c = tree->cache;
    const uint8_t *hit;
    uint64_t xid;
    uint32_t i;
    int rc;

    if (paddr == 0 || paddr > UINT64_MAX / tree->block_size)
        return APFS_ERR_BOUNDS;
    hit = btree_cached(tree, paddr, oid);
    if (hit != NULL) {
        copy_bytes(buf, hit, tree->node_size);
        return APFS_ERR_OK;
    }
    rc = tree->host->read_blocks(tree->host->dev, paddr, tree->node_size / tree->block_size, buf);
    if (rc != 0)
        return APFS_ERR_IO;
    rc = apfs_obj_verify(buf, tree->node_size);
    if (rc != APFS_ERR_OK || c == NULL || c->node_size != tree->node_size)
        return rc;
    xid = apfs_le64(buf + 16);
    if (apfs_le64(buf + 8) != oid || xid > c->max_xid)
        return rc;
    i = c->next;
    c->next = (c->next + 1) % c->slots;
    c->slot[i].paddr = paddr;
    c->slot[i].oid = oid;
    c->slot[i].xid = xid;
    c->slot[i].used = 1;
    copy_bytes(c->data + (size_t)i * c->node_size, buf, c->node_size);
    return APFS_ERR_OK;
}

int apfs_btree_open(struct apfs_host *host, uint32_t block_size, uint64_t root_oid,
                    uint32_t subtype, struct apfs_btree *tree)
{
    return apfs_btree_open_at(host, block_size, root_oid, root_oid, subtype, tree);
}

int apfs_btree_open_at(struct apfs_host *host, uint32_t block_size, uint64_t root_oid,
                       uint64_t root_paddr, uint32_t subtype, struct apfs_btree *tree)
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
    uint8_t *buf;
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
    buf = tree->host->alloc(tree->node_size);
    if (buf == NULL)
        return APFS_ERR_NOMEM;
    paddr = tree->root_paddr;
    oid = paddr;
    level = tree->root_level;
    is_root = 1;
    depth = 0;
    err = APFS_ERR_NOTFOUND;
    for (;;) {
        node = NULL;
        if (paddr != 0 && paddr <= UINT64_MAX / tree->block_size)
            node = btree_cached(tree, paddr, is_root ? tree->root_oid : oid);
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
                copy_bytes(m->key, k, kl);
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
                copy_bytes(m->val, val, vl);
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

static int walk_node(const struct apfs_btree *tree, uint64_t oid, uint64_t paddr, int is_root,
                     uint16_t level, const struct walk_from *w, int bounded)
{
    uint8_t *buf;
    struct node_view v;
    uint32_t first = 0;
    uint32_t i;
    int err;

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
        err = walk_node(tree, child, child_pa, 0, (uint16_t)(level - 1), w, bounded && i == first);
    }
    tree->host->free(buf, tree->node_size);
    return err;
}

int apfs_btree_walk_from(const struct apfs_btree *tree, apfs_btree_cmp cmp, const void *target,
                         uint32_t target_len, apfs_btree_walk_cb cb, void *arg)
{
    struct walk_from w;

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
    return walk_node(tree, tree->root_paddr, tree->root_paddr, 1, tree->root_level, &w,
                     cmp != NULL);
}

int apfs_btree_walk(const struct apfs_btree *tree, apfs_btree_walk_cb cb, void *arg)
{
    return apfs_btree_walk_from(tree, NULL, NULL, 0, cb, arg);
}

/* ---- copy-on-write updates ---- */

#define WR_BTOFF_INVALID 0xffffu
#define WR_MAX_REFS ((BTREE_MAX_LEVEL + 2u) * 3u)

struct wr_ent {
    const uint8_t *key;
    uint32_t klen;
    const uint8_t *val; /* NULL for a ghost, or when the value is the child oid */
    uint32_t vlen;
    uint64_t oid; /* child oid of an index entry */
    int ghost;
};

struct rd_node {
    uint8_t *buf;
    struct wr_ent *e;
    uint32_t n;
    uint32_t cap;
    uint64_t oid;
    uint64_t paddr;
};

struct wr_frame {
    uint64_t oid; /* the node before this operation */
    uint64_t paddr;
    uint8_t *buf;
    struct node_view v;
    struct wr_ent *e;
    uint32_t n;
    uint32_t cap;
    uint32_t pos;        /* the leaf the operation followed */
    struct rd_node keep; /* a sibling adopted and still referenced by entries */
};

struct wr_res {
    uint64_t oid;
    uint64_t paddr;
    int split;
    int merged;       /* merged into the left neighbour: the parent drops entry pos */
    int merged_right; /* took over the right neighbour: the parent drops entry pos + 1 */
    uint64_t r_oid;
    uint64_t r_paddr;
    const uint8_t *sep;
    uint32_t sep_len;
    const uint8_t *first_key;
    uint32_t first_len;
};

struct wr_ref {
    uint64_t oid;
    uint64_t paddr;
};

struct wr_state {
    const struct apfs_btree_txn *txn;
    struct wr_frame path[BTREE_MAX_LEVEL + 2];
    uint32_t depth;
    struct wr_ref freed[WR_MAX_REFS];
    uint32_t nfreed;
    struct wr_ref allocd[WR_MAX_REFS];
    uint32_t nallocd;
    uint32_t longest_key;
    uint32_t longest_val;
    int64_t key_delta;
    int del;
};

static void zero_bytes(void *p, size_t n)
{
    uint8_t *d = p;
    size_t i;
    for (i = 0; i < n; i++)
        d[i] = 0;
}

static void put16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
}

static void put32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

static void put64(uint8_t *p, uint64_t v)
{
    put32(p, (uint32_t)v);
    put32(p + 4, (uint32_t)(v >> 32));
}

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
        uint32_t toc_bytes = wr_round8(room / (4u + klen + vlen)) * 4u;
        if (toc_bytes > room || (toc_bytes == 0 && n != 0))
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

/* Picks the split point for an overfull non-root node: the smallest move of
 * trailing records to the right node that makes both halves fit. macOS moves
 * only the last record, which the loop tries first; more records move only
 * when the inserted record is larger than the one moved. */
static int wr_split_point(const struct apfs_btree *tree, uint16_t level, const struct wr_ent *e,
                          uint32_t n, uint32_t *ln_out, uint32_t *toc_l_out, uint32_t *toc_r_out)
{
    uint32_t ln;
    uint32_t toc_l;
    uint32_t toc_r;

    for (ln = n - 1u; ln >= 1u; ln--) {
        if (!wr_node_fits(tree, level, 0, e, ln, &toc_l))
            continue;
        if (!wr_node_fits(tree, level, 0, &e[ln], n - ln, &toc_r))
            continue;
        *ln_out = ln;
        *toc_l_out = toc_l;
        *toc_r_out = toc_r;
        return APFS_ERR_OK;
    }
    return APFS_ERR_NOSPACE;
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

    zero_bytes(buf, tree->node_size);
    put64(buf + 8, oid);
    put64(buf + 16, xid);
    put32(buf + 24, storage | (is_root ? APFS_TYPE_BTREE : APFS_TYPE_BTREE_NODE));
    put32(buf + 28, tree->subtype);
    put16(buf + 32, flags);
    put16(buf + 34, level);
    put32(buf + 36, n);
    put16(buf + 40, 0);
    put16(buf + 42, (uint16_t)toc);
    put16(buf + 48, WR_BTOFF_INVALID);
    put16(buf + 50, 0);
    put16(buf + 52, WR_BTOFF_INVALID);
    put16(buf + 54, 0);

    for (i = 0; i < n; i++) {
        uint32_t kp = tree->fixed ? e[i].klen : wr_pad(tree, e[i].klen);
        uint32_t vp = e[i].ghost ? 0u : (tree->fixed ? e[i].vlen : wr_pad(tree, e[i].vlen));
        uint16_t voff = e[i].ghost ? WR_BTOFF_INVALID : (uint16_t)(vpos + vp);
        copy_bytes(buf + key_base + kpos, e[i].key, e[i].klen);
        if (!e[i].ghost && e[i].vlen != 0) {
            if (level > 0) {
                uint8_t ob[8];
                put64(ob, e[i].oid);
                copy_bytes(buf + end - vpos - vp, ob, 8);
            }
            else {
                copy_bytes(buf + end - vpos - vp, e[i].val, e[i].vlen);
            }
        }
        if (tree->fixed) {
            uint8_t *t = buf + BTREE_HDR_SIZE + (size_t)i * 4u;
            put16(t, (uint16_t)kpos);
            put16(t + 2, voff);
        }
        else {
            uint8_t *t = buf + BTREE_HDR_SIZE + (size_t)i * 8u;
            put16(t, (uint16_t)kpos);
            put16(t + 2, (uint16_t)e[i].klen);
            put16(t + 4, voff);
            put16(t + 6, (uint16_t)(e[i].ghost ? 0u : e[i].vlen));
        }
        kpos += kp;
        vpos += vp;
    }
    put16(buf + 44, (uint16_t)kpos);
    put16(buf + 46, (uint16_t)(end - vpos - key_base - kpos));
    if (is_root) {
        uint8_t *inf = buf + end;
        put32(inf, tree->flags);
        put32(inf + 4, tree->node_size);
        put32(inf + 8, tree->key_size);
        put32(inf + 12, tree->val_size);
        put32(inf + 16, lk);
        put32(inf + 20, lv);
        put64(inf + 24, key_count);
        put64(inf + 32, node_count);
    }
    put64(buf, apfs_fletcher64(buf, tree->node_size));
}

int apfs_btree_create(struct apfs_host *host, uint32_t block_size, uint32_t storage,
                      uint32_t subtype, uint32_t flags, uint32_t key_size, uint32_t val_size,
                      uint64_t root_oid, const struct apfs_btree_txn *txn, struct apfs_btree *tree)
{
    uint8_t *buf;
    uint64_t oid;
    uint64_t paddr = 0;
    uint32_t toc = 0;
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
    if (key_size > block_size || val_size > block_size)
        return APFS_ERR_BOUNDS;
    if (key_size != 0 &&
        (key_size > BTREE_MAX_BLOCK_SIZE || val_size < 8 || val_size > BTREE_MAX_BLOCK_SIZE))
        return APFS_ERR_BOUNDS;
    zero_bytes(tree, sizeof(*tree));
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
    if (!wr_node_fits(tree, 0, 1, NULL, 0, &toc))
        return APFS_ERR_BOUNDS;
    oid = storage == APFS_OBJ_PHYSICAL ? 0 : root_oid;
    rc = txn->alloc_node(txn->ctx, &oid, &paddr);
    if (rc != APFS_ERR_OK)
        return rc;
    if (storage == APFS_OBJ_PHYSICAL)
        oid = paddr;
    if (oid == 0 || paddr == 0) {
        txn->free_node(txn->ctx, oid, paddr);
        return APFS_ERR_BOUNDS;
    }
    buf = host->alloc(block_size);
    if (buf == NULL) {
        txn->free_node(txn->ctx, oid, paddr);
        return APFS_ERR_NOMEM;
    }
    wr_build(tree, buf, 0, 1, oid, txn->xid, NULL, 0, toc, 0, 1, 0, 0);
    rc = host->write_blocks(host->dev, paddr, 1, buf);
    host->free(buf, block_size);
    if (rc != 0) {
        txn->free_node(txn->ctx, oid, paddr);
        return APFS_ERR_IO;
    }
    tree->root_oid = oid;
    tree->root_paddr = paddr;
    tree->root_level = 0;
    tree->key_count = 0;
    tree->node_count = 1;
    return APFS_ERR_OK;
}

static void wr_rd_free(const struct apfs_btree *tree, struct rd_node *r)
{
    if (r->buf != NULL)
        tree->host->free(r->buf, tree->node_size);
    if (r->e != NULL)
        tree->host->free(r->e, (size_t)r->cap * sizeof(struct wr_ent));
    r->buf = NULL;
    r->e = NULL;
    r->n = 0;
    r->cap = 0;
}

static int wr_load(const struct apfs_btree *tree, const struct node_view *v, struct wr_ent **out,
                   uint32_t cap)
{
    struct wr_ent *e = tree->host->alloc((size_t)cap * sizeof(struct wr_ent));
    uint32_t i;

    if (e == NULL)
        return APFS_ERR_NOMEM;
    for (i = 0; i < v->nkeys; i++) {
        const uint8_t *k;
        const uint8_t *val;
        uint32_t kl;
        uint32_t vl;
        int err = node_entry(tree, v, i, &k, &kl, &val, &vl);
        if (err != APFS_ERR_OK) {
            tree->host->free(e, (size_t)cap * sizeof(struct wr_ent));
            return err;
        }
        e[i].key = k;
        e[i].klen = kl;
        e[i].oid = 0;
        if (v->level > 0) {
            if (val == NULL || vl < 8) {
                tree->host->free(e, (size_t)cap * sizeof(struct wr_ent));
                return APFS_ERR_CORRUPT;
            }
            e[i].oid = apfs_le64(val);
            e[i].val = NULL;
            e[i].vlen = 8;
            e[i].ghost = 0;
        }
        else if (val == NULL) {
            e[i].val = NULL;
            e[i].vlen = 0;
            e[i].ghost = 1;
        }
        else {
            e[i].val = val;
            e[i].vlen = vl;
            e[i].ghost = 0;
        }
    }
    *out = e;
    return APFS_ERR_OK;
}

static int wr_rd_load(const struct apfs_btree *tree, uint64_t oid, uint16_t level,
                      struct rd_node *r)
{
    uint64_t paddr;
    struct node_view v;
    uint32_t cap;
    int err;

    zero_bytes(r, sizeof(*r));
    r->oid = oid;
    err = child_paddr(tree, oid, &paddr);
    if (err != APFS_ERR_OK)
        return err;
    if (paddr == 0 || paddr > UINT64_MAX / tree->block_size)
        return APFS_ERR_BOUNDS;
    r->buf = tree->host->alloc(tree->node_size);
    if (r->buf == NULL)
        return APFS_ERR_NOMEM;
    err = btree_read(tree, paddr, oid, r->buf);
    if (err != APFS_ERR_OK) {
        wr_rd_free(tree, r);
        return err;
    }
    err = node_setup(tree, r->buf, oid, 0, level, 1, &v);
    if (err != APFS_ERR_OK) {
        wr_rd_free(tree, r);
        return err;
    }
    cap = v.nkeys + 1u;
    err = wr_load(tree, &v, &r->e, cap);
    if (err != APFS_ERR_OK) {
        wr_rd_free(tree, r);
        return err;
    }
    r->n = v.nkeys;
    r->cap = cap;
    r->paddr = paddr;
    return APFS_ERR_OK;
}

static int wr_emit(struct wr_state *s, const struct apfs_btree *tree, uint16_t level, int is_root,
                   uint32_t toc, const struct wr_ent *e, uint32_t n, uint64_t key_count,
                   uint64_t node_count, uint64_t *oid_out, uint64_t *paddr_out)
{
    struct apfs_host *host = tree->host;
    const struct apfs_btree_txn *txn = s->txn;
    uint8_t *buf;
    uint64_t oid = is_root && (tree->root_virtual || tree->root_ephemeral) ? tree->root_oid : 0;
    uint64_t paddr = 0;
    uint32_t i;
    int rc;

    if (s->nallocd >= WR_MAX_REFS)
        return APFS_ERR_OVERFLOW;
    buf = host->alloc(tree->node_size);
    if (buf == NULL)
        return APFS_ERR_NOMEM;
    rc = txn->alloc_node(txn->ctx, &oid, &paddr);
    if (rc != APFS_ERR_OK) {
        host->free(buf, tree->node_size);
        return rc;
    }
    if (!tree->root_virtual && !tree->root_ephemeral)
        oid = paddr;
    if (paddr == 0 || paddr > UINT64_MAX / tree->block_size) {
        txn->free_node(txn->ctx, oid, paddr);
        host->free(buf, tree->node_size);
        return APFS_ERR_BOUNDS;
    }
    for (i = 0; i < n; i++) {
        if (e[i].klen > s->longest_key)
            s->longest_key = e[i].klen;
        if (!e[i].ghost && e[i].vlen > s->longest_val)
            s->longest_val = e[i].vlen;
    }
    wr_build(tree, buf, level, is_root, oid, txn->xid, e, n, toc, key_count, node_count,
             s->longest_key, s->longest_val);
    rc = host->write_blocks(host->dev, paddr, tree->node_size / tree->block_size, buf);
    host->free(buf, tree->node_size);
    if (rc != 0) {
        txn->free_node(txn->ctx, oid, paddr);
        return APFS_ERR_IO;
    }
    s->allocd[s->nallocd].oid = oid;
    s->allocd[s->nallocd].paddr = paddr;
    s->nallocd++;
    *oid_out = oid;
    *paddr_out = paddr;
    return APFS_ERR_OK;
}

static void wr_ent_insert(struct wr_frame *f, uint32_t at, const struct wr_ent *ent)
{
    uint32_t i;
    for (i = f->n; i > at; i--)
        f->e[i] = f->e[i - 1u];
    f->e[at] = *ent;
    f->n++;
}

static void wr_ent_remove(struct wr_frame *f, uint32_t at)
{
    uint32_t i;
    for (i = at; i + 1u < f->n; i++)
        f->e[i] = f->e[i + 1u];
    f->n--;
}

static int wr_free_add(struct wr_state *s, uint64_t oid, uint64_t paddr)
{
    if (s->nfreed >= WR_MAX_REFS)
        return APFS_ERR_OVERFLOW;
    s->freed[s->nfreed].oid = oid;
    s->freed[s->nfreed].paddr = paddr;
    s->nfreed++;
    return APFS_ERR_OK;
}

static int wr_parent_apply(struct wr_frame *p, const struct wr_res *r)
{
    struct wr_ent ent;

    if (r->merged_right) {
        if (p->pos + 1u >= p->n)
            return APFS_ERR_CORRUPT;
        p->e[p->pos].key = r->first_key;
        p->e[p->pos].klen = r->first_len;
        p->e[p->pos].oid = r->oid;
        wr_ent_remove(p, p->pos + 1u);
        return APFS_ERR_OK;
    }
    if (r->merged) {
        if (p->pos == 0 || p->pos >= p->n)
            return APFS_ERR_CORRUPT;
        p->e[p->pos - 1u].oid = r->oid;
        wr_ent_remove(p, p->pos);
        return APFS_ERR_OK;
    }
    if (p->pos >= p->n)
        return APFS_ERR_CORRUPT;
    p->e[p->pos].key = r->first_key;
    p->e[p->pos].klen = r->first_len;
    p->e[p->pos].oid = r->oid;
    if (r->split) {
        if (p->n + 1u > p->cap)
            return APFS_ERR_CORRUPT;
        ent.key = r->sep;
        ent.klen = r->sep_len;
        ent.val = NULL;
        ent.vlen = 8;
        ent.oid = r->r_oid;
        ent.ghost = 0;
        wr_ent_insert(p, p->pos + 1u, &ent);
    }
    return APFS_ERR_OK;
}

static void wr_res_clear(struct wr_res *res)
{
    res->oid = 0;
    res->paddr = 0;
    res->split = 0;
    res->merged = 0;
    res->merged_right = 0;
    res->r_oid = 0;
    res->r_paddr = 0;
    res->sep = NULL;
    res->sep_len = 0;
    res->first_key = NULL;
    res->first_len = 0;
}

static int wr_finish_inner(struct wr_state *s, const struct apfs_btree *tree, uint32_t idx,
                           struct wr_res *res)
{
    struct wr_frame *f = &s->path[idx];
    struct wr_frame *p = &s->path[idx - 1u];
    uint16_t level = f->v.level;
    uint32_t toc = 0;
    uint64_t oid = 0;
    uint64_t paddr = 0;
    int err;

    wr_res_clear(res);

    if (s->del && f->n == 0 && p->pos == 0 && p->n > 1) {
        /* An empty first child takes over its right neighbour. */
        struct rd_node r;
        err = wr_rd_load(tree, p->e[1].oid, level, &r);
        if (err != APFS_ERR_OK)
            return err;
        if (r.n == 0 || !wr_node_fits(tree, level, 0, r.e, r.n, &toc)) {
            wr_rd_free(tree, &r);
            return APFS_ERR_CORRUPT;
        }
        err = wr_emit(s, tree, level, 0, toc, r.e, r.n, 0, 0, &oid, &paddr);
        if (err != APFS_ERR_OK) {
            wr_rd_free(tree, &r);
            return err;
        }
        res->merged_right = 1;
        res->oid = oid;
        res->paddr = paddr;
        res->first_key = r.e[0].key;
        res->first_len = r.e[0].klen;
        err = wr_free_add(s, f->oid, f->paddr);
        if (err != APFS_ERR_OK) {
            wr_rd_free(tree, &r);
            return err;
        }
        err = wr_free_add(s, r.oid, r.paddr);
        if (err != APFS_ERR_OK) {
            wr_rd_free(tree, &r);
            return err;
        }
        f->keep = r;
        return APFS_ERR_OK;
    }

    if (s->del && p->pos > 0) {
        /* Merge into the left neighbour when the two fit in one node. */
        struct rd_node l;
        struct wr_ent *ce;
        uint32_t total;
        uint32_t i;
        err = wr_rd_load(tree, p->e[p->pos - 1u].oid, level, &l);
        if (err != APFS_ERR_OK)
            return err;
        if (l.n == 0 || (l.n == 0 && f->n == 0)) {
            wr_rd_free(tree, &l);
            return APFS_ERR_CORRUPT;
        }
        total = l.n + f->n;
        ce = tree->host->alloc((size_t)total * sizeof(struct wr_ent));
        if (ce == NULL) {
            wr_rd_free(tree, &l);
            return APFS_ERR_NOMEM;
        }
        for (i = 0; i < l.n; i++)
            ce[i] = l.e[i];
        for (i = 0; i < f->n; i++)
            ce[l.n + i] = f->e[i];
        if (wr_node_fits(tree, level, 0, ce, total, &toc)) {
            err = wr_emit(s, tree, level, 0, toc, ce, total, 0, 0, &oid, &paddr);
            tree->host->free(ce, (size_t)total * sizeof(struct wr_ent));
            if (err != APFS_ERR_OK) {
                wr_rd_free(tree, &l);
                return err;
            }
            res->merged = 1;
            res->oid = oid;
            res->paddr = paddr;
            res->first_key = l.e[0].key;
            res->first_len = l.e[0].klen;
            err = wr_free_add(s, f->oid, f->paddr);
            if (err == APFS_ERR_OK)
                err = wr_free_add(s, l.oid, l.paddr);
            if (err != APFS_ERR_OK) {
                wr_rd_free(tree, &l);
                return err;
            }
            f->keep = l;
            return APFS_ERR_OK;
        }
        tree->host->free(ce, (size_t)total * sizeof(struct wr_ent));
        wr_rd_free(tree, &l);
    }

    if (wr_node_fits(tree, level, 0, f->e, f->n, &toc)) {
        err = wr_emit(s, tree, level, 0, toc, f->e, f->n, 0, 0, &oid, &paddr);
        if (err != APFS_ERR_OK)
            return err;
        res->oid = oid;
        res->paddr = paddr;
        if (f->n > 0) {
            res->first_key = f->e[0].key;
            res->first_len = f->e[0].klen;
        }
        return wr_free_add(s, f->oid, f->paddr);
    }

    /* A full node splits by moving its last record to a new right node. */
    if (s->del || f->n < 2u)
        return s->del ? APFS_ERR_CORRUPT : APFS_ERR_NOSPACE;
    {
        uint32_t ln = 0;
        uint32_t toc_l = 0;
        uint32_t toc_r = 0;
        uint64_t loid;
        uint64_t lpaddr;
        uint64_t roid;
        uint64_t rpaddr;
        if (wr_split_point(tree, level, f->e, f->n, &ln, &toc_l, &toc_r) != APFS_ERR_OK)
            return APFS_ERR_NOSPACE;
        err = wr_emit(s, tree, level, 0, toc_l, f->e, ln, 0, 0, &loid, &lpaddr);
        if (err != APFS_ERR_OK)
            return err;
        err = wr_emit(s, tree, level, 0, toc_r, &f->e[ln], f->n - ln, 0, 0, &roid, &rpaddr);
        if (err != APFS_ERR_OK)
            return err;
        res->split = 1;
        res->oid = loid;
        res->paddr = lpaddr;
        res->r_oid = roid;
        res->r_paddr = rpaddr;
        res->sep = f->e[ln].key;
        res->sep_len = f->e[ln].klen;
        res->first_key = f->e[0].key;
        res->first_len = f->e[0].klen;
        return wr_free_add(s, f->oid, f->paddr);
    }
}

/* Emits left, right and a new root one level up for an overfull root. */
static int wr_root_split(struct wr_state *s, struct apfs_btree *tree, uint16_t level,
                         const struct wr_ent *e, uint32_t n, uint16_t *new_level)
{
    uint32_t ln;
    uint32_t toc_l;
    uint32_t toc_r;
    uint32_t toc_root;
    uint64_t loid;
    uint64_t lpaddr;
    uint64_t roid;
    uint64_t rpaddr;
    uint64_t root_oid;
    uint64_t root_paddr;
    uint64_t kc;
    uint64_t nc;
    struct wr_ent top[2];
    int err;

    if (s->del || n < 2u)
        return s->del ? APFS_ERR_CORRUPT : APFS_ERR_NOSPACE;
    if (level >= BTREE_MAX_LEVEL)
        return APFS_ERR_OVERFLOW;
    if (wr_split_point(tree, level, e, n, &ln, &toc_l, &toc_r) != APFS_ERR_OK)
        return APFS_ERR_NOSPACE;
    err = wr_emit(s, tree, level, 0, toc_l, e, ln, 0, 0, &loid, &lpaddr);
    if (err != APFS_ERR_OK)
        return err;
    err = wr_emit(s, tree, level, 0, toc_r, &e[ln], n - ln, 0, 0, &roid, &rpaddr);
    if (err != APFS_ERR_OK)
        return err;
    zero_bytes(top, sizeof(top));
    top[0].key = e[0].key;
    top[0].klen = e[0].klen;
    top[0].vlen = 8;
    top[0].oid = loid;
    top[1].key = e[ln].key;
    top[1].klen = e[ln].klen;
    top[1].vlen = 8;
    top[1].oid = roid;
    if (!wr_node_fits(tree, (uint16_t)(level + 1u), 1, top, 2u, &toc_root))
        return APFS_ERR_NOSPACE;
    kc = (uint64_t)((int64_t)tree->key_count + s->key_delta);
    nc = (uint64_t)((int64_t)tree->node_count + (int64_t)s->nallocd + 1 - (int64_t)s->nfreed);
    err = wr_emit(s, tree, (uint16_t)(level + 1u), 1, toc_root, top, 2u, kc, nc, &root_oid,
                  &root_paddr);
    if (err != APFS_ERR_OK)
        return err;
    tree->root_oid = (tree->root_virtual || tree->root_ephemeral) ? tree->root_oid : root_paddr;
    tree->root_paddr = root_paddr;
    tree->root_level = (uint16_t)(level + 1u);
    tree->key_count = kc;
    tree->node_count = nc;
    *new_level = (uint16_t)(level + 1u);
    return APFS_ERR_OK;
}

static int wr_finish_root(struct wr_state *s, struct apfs_btree *tree)
{
    struct wr_frame *f = &s->path[0];
    uint16_t level = f->v.level;
    uint64_t kc;
    uint64_t nc;
    uint32_t toc = 0;
    uint64_t oid = 0;
    uint64_t paddr = 0;
    int err;

    err = wr_free_add(s, f->oid, f->paddr);
    if (err != APFS_ERR_OK)
        return err;

    if (wr_node_fits(tree, level, 1, f->e, f->n, &toc)) {
        if (s->del && level > 0 && f->n == 1) {
            /* A root with one child collapses into it. */
            struct rd_node cur;
            uint64_t child_oid = f->e[0].oid;
            uint16_t cl = (uint16_t)(level - 1u);
            int have = 0;

            zero_bytes(&cur, sizeof(cur));
            for (;;) {
                struct rd_node c;
                err = wr_rd_load(tree, child_oid, cl, &c);
                if (err != APFS_ERR_OK) {
                    if (have)
                        wr_rd_free(tree, &cur);
                    return err;
                }
                if (have)
                    wr_rd_free(tree, &cur);
                cur = c;
                have = 1;
                err = wr_free_add(s, c.oid, c.paddr);
                if (err != APFS_ERR_OK) {
                    wr_rd_free(tree, &cur);
                    return err;
                }
                if (cl == 0 || cur.n != 1)
                    break;
                child_oid = cur.e[0].oid;
                cl--;
            }
            if (!wr_node_fits(tree, cl, 1, cur.e, cur.n, &toc)) {
                /* The child fills a non-root node; the root has to split instead. */
                uint16_t nl = 0;
                err = wr_root_split(s, tree, cl, cur.e, cur.n, &nl);
                wr_rd_free(tree, &cur);
                if (err != APFS_ERR_OK)
                    return err;
                tree->longest_key = s->longest_key;
                tree->longest_val = s->longest_val;
                return APFS_ERR_OK;
            }
            kc = (uint64_t)((int64_t)tree->key_count + s->key_delta);
            nc = (uint64_t)((int64_t)tree->node_count + (int64_t)s->nallocd + 1 -
                            (int64_t)s->nfreed);
            err = wr_emit(s, tree, cl, 1, toc, cur.e, cur.n, kc, nc, &oid, &paddr);
            wr_rd_free(tree, &cur);
            if (err != APFS_ERR_OK)
                return err;
            tree->root_oid = (tree->root_virtual || tree->root_ephemeral) ? tree->root_oid : paddr;
            tree->root_paddr = paddr;
            tree->root_level = cl;
            tree->key_count = kc;
            tree->node_count = nc;
            tree->longest_key = s->longest_key;
            tree->longest_val = s->longest_val;
            return APFS_ERR_OK;
        }
        kc = (uint64_t)((int64_t)tree->key_count + s->key_delta);
        nc = (uint64_t)((int64_t)tree->node_count + (int64_t)s->nallocd + 1 - (int64_t)s->nfreed);
        err = wr_emit(s, tree, level, 1, toc, f->e, f->n, kc, nc, &oid, &paddr);
        if (err != APFS_ERR_OK)
            return err;
        tree->root_oid = (tree->root_virtual || tree->root_ephemeral) ? tree->root_oid : paddr;
        tree->root_paddr = paddr;
        tree->root_level = level;
        tree->key_count = kc;
        tree->node_count = nc;
        tree->longest_key = s->longest_key;
        tree->longest_val = s->longest_val;
        return APFS_ERR_OK;
    }

    err = wr_root_split(s, tree, level, f->e, f->n, &level);
    if (err != APFS_ERR_OK)
        return err;
    tree->longest_key = s->longest_key;
    tree->longest_val = s->longest_val;
    return APFS_ERR_OK;
}

static void wr_cleanup(struct wr_state *s, const struct apfs_btree *tree)
{
    uint32_t i;
    for (i = 0; i < s->depth; i++) {
        struct wr_frame *f = &s->path[i];
        if (f->buf != NULL)
            tree->host->free(f->buf, tree->node_size);
        if (f->e != NULL)
            tree->host->free(f->e, (size_t)f->cap * sizeof(struct wr_ent));
        wr_rd_free(tree, &f->keep);
    }
}

static int wr_run(struct apfs_btree *tree, const struct apfs_btree_txn *txn, apfs_btree_cmp cmp,
                  const void *key, uint32_t key_len, const void *val, uint32_t val_len,
                  uint32_t flags, int del)
{
    struct apfs_host *host;
    struct wr_state *s;
    struct wr_res res;
    uint64_t oid;
    uint64_t paddr;
    uint16_t level;
    uint32_t i;
    int have_child = 0;
    int err = APFS_ERR_OK;

    if (tree == NULL || tree->host == NULL || txn == NULL || txn->alloc_node == NULL ||
        txn->free_node == NULL || cmp == NULL || key == NULL || key_len == 0)
        return APFS_ERR_INVAL;
    if ((tree->flags & (APFS_BTREE_HASHED | APFS_BTREE_NOHEADER)) != 0)
        return APFS_ERR_UNSUPPORTED;
    if ((tree->root_virtual || tree->root_ephemeral) && tree->resolve == NULL)
        return APFS_ERR_INVAL;
    if (tree->node_size == 0 || tree->block_size == 0 || tree->root_level > BTREE_MAX_LEVEL ||
        tree->node_size != tree->block_size)
        return APFS_ERR_CORRUPT;
    if (tree->fixed && key_len != tree->key_size)
        return APFS_ERR_INVAL;
    if (key_len > tree->node_size)
        return APFS_ERR_NOSPACE;
    if (!del) {
        int ghost = val == NULL;
        if (ghost && (val_len != 0 || !(tree->flags & APFS_BTREE_ALLOW_GHOSTS)))
            return APFS_ERR_INVAL;
        if (val_len > tree->node_size)
            return APFS_ERR_NOSPACE;
        if (tree->fixed && !ghost && val_len != tree->val_size)
            return APFS_ERR_INVAL;
    }
    host = tree->host;
    if (tree->cache != NULL) {
        struct apfs_btree_cache *c = tree->cache;
        for (i = 0; i < c->slots; i++)
            c->slot[i].used = 0;
    }
    s = host->alloc(sizeof(*s));
    if (s == NULL)
        return APFS_ERR_NOMEM;
    zero_bytes(s, sizeof(*s));
    s->txn = txn;
    s->del = del;
    s->longest_key = tree->longest_key;
    s->longest_val = tree->longest_val;

    oid = tree->root_oid;
    paddr = tree->root_paddr;
    level = tree->root_level;
    for (;;) {
        struct wr_frame *f = &s->path[s->depth];
        int is_root = s->depth == 0;
        uint32_t lo;
        uint32_t hi;
        uint32_t pos;

        f->oid = oid;
        f->paddr = paddr;
        f->buf = host->alloc(tree->node_size);
        if (f->buf == NULL) {
            err = APFS_ERR_NOMEM;
            goto fail;
        }
        s->depth++;
        err = btree_read(tree, paddr, oid, f->buf);
        if (err != APFS_ERR_OK)
            goto fail;
        err = node_setup(tree, f->buf, oid, is_root, level, 1, &f->v);
        if (err != APFS_ERR_OK)
            goto fail;
        f->cap = f->v.nkeys + 2u;
        err = wr_load(tree, &f->v, &f->e, f->cap);
        if (err != APFS_ERR_OK)
            goto fail;
        f->n = f->v.nkeys;
        if (level == 0)
            break;
        if (f->n == 0) {
            err = APFS_ERR_CORRUPT;
            goto fail;
        }
        lo = 0;
        hi = f->n;
        while (lo < hi) {
            uint32_t mid = lo + (hi - lo) / 2u;
            if (cmp(f->e[mid].key, f->e[mid].klen, key, key_len) <= 0)
                lo = mid + 1u;
            else
                hi = mid;
        }
        pos = lo == 0 ? 0u : lo - 1u;
        f->pos = pos;
        oid = f->e[pos].oid;
        if (oid == 0) {
            err = APFS_ERR_CORRUPT;
            goto fail;
        }
        err = child_paddr(tree, oid, &paddr);
        if (err != APFS_ERR_OK)
            goto fail;
        if (paddr == 0 || paddr > UINT64_MAX / tree->block_size) {
            err = APFS_ERR_BOUNDS;
            goto fail;
        }
        level--;
    }

    {
        struct wr_frame *f = &s->path[s->depth - 1u];
        uint32_t lo = 0;
        uint32_t hi = f->n;
        uint32_t pos;

        while (lo < hi) {
            uint32_t mid = lo + (hi - lo) / 2u;
            if (cmp(f->e[mid].key, f->e[mid].klen, key, key_len) < 0)
                lo = mid + 1u;
            else
                hi = mid;
        }
        pos = lo;
        if (!del) {
            int ghost = val == NULL;
            if (pos < f->n && cmp(f->e[pos].key, f->e[pos].klen, key, key_len) == 0) {
                if ((flags & APFS_BTREE_INSERT_REPLACE) == 0) {
                    err = APFS_ERR_KEYORDER;
                    goto fail;
                }
                f->e[pos].val = val;
                f->e[pos].vlen = val_len;
                f->e[pos].ghost = ghost;
            }
            else {
                struct wr_ent ent;
                if (f->n + 1u > f->cap) {
                    err = APFS_ERR_CORRUPT;
                    goto fail;
                }
                ent.key = key;
                ent.klen = key_len;
                ent.val = val;
                ent.vlen = val_len;
                ent.oid = 0;
                ent.ghost = ghost;
                wr_ent_insert(f, pos, &ent);
                s->key_delta = 1;
            }
        }
        else {
            if (pos >= f->n || cmp(f->e[pos].key, f->e[pos].klen, key, key_len) != 0) {
                err = APFS_ERR_NOTFOUND;
                goto fail;
            }
            wr_ent_remove(f, pos);
            s->key_delta = -1;
        }
    }

    wr_res_clear(&res);
    for (i = s->depth; i-- > 0;) {
        if (have_child) {
            err = wr_parent_apply(&s->path[i], &res);
            if (err != APFS_ERR_OK)
                goto fail;
        }
        if (i == 0) {
            err = wr_finish_root(s, tree);
            if (err != APFS_ERR_OK)
                goto fail;
        }
        else {
            err = wr_finish_inner(s, tree, i, &res);
            if (err != APFS_ERR_OK)
                goto fail;
            have_child = 1;
        }
    }
    for (i = 0; i < s->nfreed; i++)
        txn->free_node(txn->ctx, s->freed[i].oid, s->freed[i].paddr);
    wr_cleanup(s, tree);
    host->free(s, sizeof(*s));
    return APFS_ERR_OK;

fail:
    for (i = 0; i < s->nallocd; i++)
        txn->free_node(txn->ctx, s->allocd[i].oid, s->allocd[i].paddr);
    wr_cleanup(s, tree);
    host->free(s, sizeof(*s));
    return err;
}

int apfs_btree_insert(struct apfs_btree *tree, const struct apfs_btree_txn *txn, apfs_btree_cmp cmp,
                      const void *key, uint32_t key_len, const void *val, uint32_t val_len,
                      uint32_t flags)
{
    if ((flags & ~APFS_BTREE_INSERT_REPLACE) != 0)
        return APFS_ERR_INVAL;
    return wr_run(tree, txn, cmp, key, key_len, val, val_len, flags, 0);
}

int apfs_btree_delete(struct apfs_btree *tree, const struct apfs_btree_txn *txn, apfs_btree_cmp cmp,
                      const void *key, uint32_t key_len)
{
    return wr_run(tree, txn, cmp, key, key_len, NULL, 0, 0, 1);
}
