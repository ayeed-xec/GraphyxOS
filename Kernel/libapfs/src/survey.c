/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Reads every node of a file-system tree before the volume is used (ADR-215, probes D.2). The nodes
 * are taken from the object map in batches and read in the order of their addresses.
 */

#include "edit.h"

#define BATCH 65536u
#define RUN_BYTES (1u << 20)

struct place {
    uint64_t paddr;
    uint64_t oid;
};

struct survey {
    const struct apfs_volume *vol;
    struct apfs_volume_survey *out;
    struct place *at;
    uint32_t n;
    uint8_t *run;
    uint32_t run_blocks;
    struct place last; /* the newest mapping of the object that the walk is at */
};

static int record(const struct apfs_btree_entry *r, void *arg)
{
    struct apfs_volume_survey *out = arg;
    uint64_t flags;

    if (r->key_len < 8 || r->val == NULL)
        return APFS_ERR_CORRUPT;
    switch (apfs_jkey_type(apfs_le64(r->key))) {
    case APFS_INODE:
        if (r->val_len < INODE_FIXED)
            return APFS_ERR_CORRUPT;
        flags = apfs_le64(r->val + I(internal_flags));
        if ((flags & INODE_DIR_STATS) != 0)
            out->others++;
        if ((flags & INODE_TRUNCATING) != 0)
            out->interrupted++;
        break;
    case APFS_DSTREAM_ID:
        if (r->val_len < 4)
            return APFS_ERR_CORRUPT;
        if (apfs_le32(r->val) != 1)
            out->clones++;
        break;
    case APFS_FILE_EXTENT:
        if (r->val_len < 8)
            return APFS_ERR_CORRUPT;
        if ((apfs_le64(r->val) & ~EXTENT_LENGTH) != 0)
            out->others++;
        break;
    case APFS_XATTR:
    case APFS_SIBLING_LINK:
    case APFS_SIBLING_MAP:
    case APFS_DIR_REC:
        break;
    default:
        out->others++;
        break;
    }
    return 0;
}

static void sift(struct place *p, uint32_t at, uint32_t n)
{
    const struct place moved = p[at];

    for (;;) {
        uint32_t child = 2u * at + 1u;

        if (child >= n)
            break;
        if (child + 1u < n && p[child + 1u].paddr > p[child].paddr)
            child++;
        if (p[child].paddr <= moved.paddr)
            break;
        p[at] = p[child];
        at = child;
    }
    p[at] = moved;
}

static void sort(struct place *p, uint32_t n)
{
    uint32_t i;

    for (i = n / 2u; i-- > 0;)
        sift(p, i, n);
    for (i = n; i-- > 1u;) {
        const struct place last = p[i];

        p[i] = p[0];
        p[0] = last;
        sift(p, 0, i);
    }
}

static int read_batch(struct survey *s)
{
    const struct apfs_host *host = s->vol->host;
    const uint32_t bs = s->vol->block_size;
    uint32_t from = 0;
    int rc = APFS_ERR_OK;

    sort(s->at, s->n);
    while (rc == APFS_ERR_OK && from < s->n) {
        const struct place *p = &s->at[from];
        uint32_t n = 1;
        uint32_t i;

        while (n < s->run_blocks && from + n < s->n && p[n].paddr == p[0].paddr + n)
            n++;
        if (host->read_blocks(host->dev, p[0].paddr, n, s->run) != 0)
            return APFS_ERR_IO;
        for (i = 0; rc == APFS_ERR_OK && i < n; i++) {
            const uint8_t *node = s->run + (size_t)i * bs;

            rc = apfs_obj_verify(node, bs);
            if (rc == APFS_ERR_OK)
                rc = apfs_btree_node_walk(&s->vol->tree, node, p[i].oid, record, s->out);
        }
        s->out->nodes += n;
        from += n;
    }
    s->n = 0;
    return rc;
}

static int keep_last(struct survey *s)
{
    if (s->last.oid == 0)
        return APFS_ERR_OK;
    s->at[s->n++] = s->last;
    s->last.oid = 0;
    return s->n == BATCH ? read_batch(s) : APFS_ERR_OK;
}

/* The mappings come in the order of the object and then of the transaction. */
static int mapping(const struct apfs_btree_entry *r, void *arg)
{
    struct survey *s = arg;
    uint64_t oid;
    uint64_t paddr;
    uint32_t flags;
    int rc = APFS_ERR_OK;

    if (r->key_len != 16 || r->val_len != 16 || r->val == NULL)
        return APFS_ERR_CORRUPT;
    oid = apfs_le64(r->key);
    if (oid == 0)
        return APFS_ERR_CORRUPT;
    if (apfs_le64(r->key + 8) > s->vol->xid)
        return APFS_ERR_OK;
    if (oid != s->last.oid)
        rc = keep_last(s);
    if (rc != APFS_ERR_OK)
        return rc;
    flags = apfs_le32(r->val);
    paddr = apfs_le64(r->val + 8);
    s->last.oid = 0;
    if ((flags & APFS_OMAP_VAL_DELETED) != 0)
        return APFS_ERR_OK;
    if ((flags & ~(uint32_t)APFS_OMAP_VAL_SAVED) != 0 ||
        apfs_le32(r->val + 4) != s->vol->block_size)
        return APFS_ERR_UNSUPPORTED;
    if (paddr == 0 || paddr >= s->vol->block_count)
        return APFS_ERR_BOUNDS;
    s->last.oid = oid;
    s->last.paddr = paddr;
    return APFS_ERR_OK;
}

int apfs_volume_survey(const struct apfs_volume *vol, struct apfs_volume_survey *out)
{
    struct survey s = {.vol = vol, .out = out};
    const struct apfs_host *host;
    int rc;

    if (vol == NULL || vol->host == NULL || out == NULL)
        return APFS_ERR_INVAL;
    apfs_zero(out, sizeof(*out));
    host = vol->host;
    s.run_blocks = RUN_BYTES / vol->block_size;
    s.run = host->alloc(RUN_BYTES);
    s.at = host->alloc(BATCH * sizeof(*s.at));
    rc = s.run == NULL || s.at == NULL ? APFS_ERR_NOMEM : APFS_ERR_OK;
    if (rc == APFS_ERR_OK)
        rc = apfs_btree_walk(&vol->omap.tree, mapping, &s);
    if (rc == APFS_ERR_OK)
        rc = keep_last(&s);
    if (rc == APFS_ERR_OK)
        rc = read_batch(&s);
    if (s.run != NULL)
        host->free(s.run, RUN_BYTES);
    if (s.at != NULL)
        host->free(s.at, BATCH * sizeof(*s.at));
    return rc;
}
