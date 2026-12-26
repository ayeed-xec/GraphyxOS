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
        want_storage = tree->root_virtual ? APFS_OBJ_VIRTUAL : APFS_OBJ_PHYSICAL;
    else
        want_storage = children_virtual(tree) ? APFS_OBJ_VIRTUAL : APFS_OBJ_PHYSICAL;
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
        (storage != APFS_OBJ_PHYSICAL && storage != APFS_OBJ_VIRTUAL) ||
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
    tree->fixed = (flags & APFS_BTNODE_FIXED_KV_SIZE) != 0;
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
