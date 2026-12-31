/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* The records of the file-system tree: their order, their extended fields, and changing them. */

#include "edit.h"

/* ---- keys ---- */

static int compare64(uint64_t a, uint64_t b)
{
    return a < b ? -1 : a > b;
}

static int compare_bytes(const uint8_t *a, uint32_t a_len, const uint8_t *b, uint32_t b_len)
{
    uint32_t i;

    for (i = 0; i < a_len && i < b_len; i++) {
        if (a[i] != b[i])
            return a[i] < b[i] ? -1 : 1;
    }
    return compare64(a_len, b_len);
}

/* The object, then the type of the record, then what tells its records apart. A key that ends
   before that comes first: it finds the first record of its type. */
int apfs_record_order(const uint8_t *a, uint32_t a_len, const void *target, uint32_t b_len)
{
    const uint8_t *b = target;
    uint64_t x;
    uint64_t y;
    uint32_t skip = 8;

    if (a_len < 8 || b_len < 8)
        return compare64(a_len, b_len);
    x = apfs_le64(a);
    y = apfs_le64(b);
    if (apfs_jkey_id(x) != apfs_jkey_id(y))
        return compare64(apfs_jkey_id(x), apfs_jkey_id(y));
    if (x != y)
        return compare64(x, y);
    switch (apfs_jkey_type(x)) {
    case APFS_DIR_REC:
        if (a_len < 12 || b_len < 12)
            break;
        if (apfs_le32(a + 8) != apfs_le32(b + 8))
            return compare64(apfs_le32(a + 8), apfs_le32(b + 8));
        skip = 12;
        break;
    case APFS_XATTR: /* its length, then its name */
        if (a_len >= 10 && b_len >= 10)
            skip = 10;
        break;
    case APFS_FILE_EXTENT:
    case APFS_SIBLING_LINK:
        if (a_len >= 16 && b_len >= 16)
            return compare64(apfs_le64(a + 8), apfs_le64(b + 8));
        break;
    default:
        break;
    }
    return compare_bytes(a + skip, a_len - skip, b + skip, b_len - skip);
}

void apfs_key_make(struct key *k, uint64_t id, uint32_t type)
{
    apfs_put_le64(k->b, id | (uint64_t)type << APFS_JKEY_TYPE_SHIFT);
    k->len = 8;
}

void apfs_key_make64(struct key *k, uint64_t id, uint32_t type, uint64_t second)
{
    apfs_key_make(k, id, type);
    apfs_put_le64(k->b + 8, second);
    k->len = 16;
}

int apfs_key_xattr(struct key *k, uint64_t ino, const char *name, size_t len)
{
    if (len == 0 || len + 11u > KEY_BYTES)
        return APFS_ERR_INVAL;
    apfs_key_make(k, ino, APFS_XATTR);
    apfs_put_le16(k->b + 8, (uint16_t)(len + 1u));
    apfs_copy(k->b + 10, name, len);
    k->b[10u + len] = 0;
    k->len = (uint32_t)len + 11u;
    return APFS_ERR_OK;
}

/* ---- reading ---- */

int apfs_record_before(struct apfs_edit *e, struct apfs_btree *tree, struct key *k, uint8_t *val,
                       uint32_t cap, uint32_t *len)
{
    struct apfs_btree_match m = {k->b, KEY_BYTES, 0, val, cap, 0};
    int rc;

    e->target.len = k->len;
    apfs_copy(e->target.b, k->b, k->len);
    rc = apfs_btree_find_le(tree, apfs_record_order, e->target.b, k->len, &m);
    k->len = m.key_len;
    *len = m.val_len;
    return rc;
}

int apfs_record_get(struct apfs_edit *e, struct apfs_btree *tree, const struct key *k, uint8_t *val,
                    uint32_t cap, uint32_t *len)
{
    struct key *found = &e->found;
    struct apfs_btree_match m = {found->b, KEY_BYTES, 0, val, cap, 0};
    int rc = apfs_btree_find_le(tree, apfs_record_order, k->b, k->len, &m);

    *len = m.val_len;
    if (rc != APFS_ERR_OK)
        return rc;
    return apfs_record_order(found->b, m.key_len, k->b, k->len) == 0 ? APFS_ERR_OK
                                                                     : APFS_ERR_NOTFOUND;
}

struct first {
    struct key *k;
    uint8_t *val;
    uint32_t cap;
    uint32_t len;
    int found;
};

static int take_first(const struct apfs_btree_entry *r, void *arg)
{
    struct first *f = arg;

    if (r->key_len > KEY_BYTES || r->val_len > f->cap || r->val == NULL)
        return APFS_ERR_OVERFLOW;
    apfs_copy(f->k->b, r->key, r->key_len);
    f->k->len = r->key_len;
    apfs_copy(f->val, r->val, r->val_len);
    f->len = r->val_len;
    f->found = 1;
    return 1;
}

int apfs_record_after(struct apfs_edit *e, struct key *k, uint8_t *val, uint32_t cap, uint32_t *len)
{
    struct first f = {k, val, cap, 0, 0};
    int rc;

    e->target.len = k->len;
    apfs_copy(e->target.b, k->b, k->len);
    rc = apfs_btree_walk_from(&e->vol->tree, apfs_record_order, e->target.b, e->target.len,
                              take_first, &f);
    *len = f.len;
    if (rc < 0)
        return rc;
    return f.found ? APFS_ERR_OK : APFS_ERR_NOTFOUND;
}

/* ---- changing ---- */

int apfs_record_add(struct apfs_edit *e, const struct key *k, const void *val, uint32_t len)
{
    const int rc = apfs_btree_insert(&e->vol->tree, &e->nodes.nodes, apfs_record_order, k->b,
                                     k->len, val, len, 0);

    return rc == APFS_ERR_KEYORDER ? APFS_ERR_CORRUPT : rc;
}

int apfs_record_set(struct apfs_edit *e, const struct key *k, const void *val, uint32_t len)
{
    return apfs_btree_insert(&e->vol->tree, &e->nodes.nodes, apfs_record_order, k->b, k->len, val,
                             len, APFS_BTREE_INSERT_REPLACE);
}

int apfs_record_remove(struct apfs_edit *e, const struct key *k)
{
    const int rc =
        apfs_btree_delete(&e->vol->tree, &e->nodes.nodes, apfs_record_order, k->b, k->len);

    return rc == APFS_ERR_NOTFOUND ? APFS_ERR_CORRUPT : rc;
}

/* ---- extended fields ---- */

static uint32_t padded(uint32_t n)
{
    return (n + 7u) & ~7u;
}

int apfs_fields_check(const uint8_t *val, uint32_t len, uint32_t base)
{
    uint32_t count;
    uint32_t at;
    uint32_t i;

    if (len < base || len == base)
        return len == base ? APFS_ERR_OK : APFS_ERR_CORRUPT;
    if (len - base < 4u)
        return APFS_ERR_CORRUPT;
    count = apfs_le16(val + base);
    if (count > (len - base - 4u) / 4u)
        return APFS_ERR_CORRUPT;
    at = base + 4u + 4u * count;
    for (i = 0; i < count; i++) {
        const uint32_t size = padded(apfs_le16(val + base + 6u + 4u * i));

        if (size > len - at)
            return APFS_ERR_CORRUPT;
        at += size;
    }
    return at == len ? APFS_ERR_OK : APFS_ERR_CORRUPT;
}

/* The place of a field in the list, or the count, and where its bytes are. */
static uint32_t field_find(const uint8_t *val, uint32_t len, uint32_t base, uint32_t type,
                           uint32_t *at)
{
    const uint32_t count = len == base ? 0 : apfs_le16(val + base);
    uint32_t i;

    *at = base + 4u + 4u * count;
    for (i = 0; i < count && val[base + 4u + 4u * i] != type; i++)
        *at += padded(apfs_le16(val + base + 6u + 4u * i));
    return i;
}

const uint8_t *apfs_field_get(const uint8_t *val, uint32_t len, uint32_t base, uint32_t type,
                              uint32_t *size)
{
    uint32_t at;
    uint32_t i;

    if (len == base)
        return NULL;
    i = field_find(val, len, base, type, &at);
    if (i == apfs_le16(val + base))
        return NULL;
    *size = apfs_le16(val + base + 6u + 4u * i);
    return val + at;
}

static void move(uint8_t *val, uint32_t to, uint32_t from, uint32_t len)
{
    uint32_t i;

    if (to < from)
        for (i = 0; i < len; i++)
            val[to + i] = val[from + i];
    else
        for (i = len; i-- > 0;)
            val[to + i] = val[from + i];
}

void apfs_field_remove(uint8_t *val, uint32_t *len, uint32_t base, uint32_t type)
{
    uint32_t at;
    uint32_t i;
    uint32_t head;
    uint32_t size;
    uint32_t count;

    if (*len == base)
        return;
    i = field_find(val, *len, base, type, &at);
    count = apfs_le16(val + base);
    if (i == count)
        return;
    if (count == 1) {
        *len = base;
        return;
    }
    head = base + 4u + 4u * i;
    size = padded(apfs_le16(val + head + 2));
    move(val, at, at + size, *len - at - size);
    move(val, head, head + 4u, *len - size - head - 4u);
    *len -= size + 4u;
    apfs_put_le16(val + base, (uint16_t)(count - 1u));
    apfs_put_le16(val + base + 2, (uint16_t)(*len - base - 4u * count));
}

int apfs_field_set(uint8_t *val, uint32_t *len, uint32_t cap, uint32_t base, uint32_t type,
                   uint32_t flags, const void *data, uint32_t size)
{
    const uint32_t room = padded(size);
    uint32_t count;
    uint32_t head;
    uint32_t at;
    uint32_t i;

    if (*len != base) {
        i = field_find(val, *len, base, type, &at);
        if (i != apfs_le16(val + base) && padded(apfs_le16(val + base + 6u + 4u * i)) == room) {
            apfs_put_le16(val + base + 6u + 4u * i, (uint16_t)size);
            apfs_zero(val + at, room);
            apfs_copy(val + at, data, size);
            return APFS_ERR_OK;
        }
        apfs_field_remove(val, len, base, type);
    }
    if (cap - *len < 8u + room)
        return APFS_ERR_OVERFLOW;
    if (*len == base) {
        apfs_zero(val + base, 4);
        *len += 4u;
    }
    count = apfs_le16(val + base);
    head = base + 4u + 4u * count;
    move(val, head + 4u, head, *len - head);
    *len += 4u;
    val[head] = (uint8_t)type;
    val[head + 1u] = (uint8_t)flags;
    apfs_put_le16(val + head + 2, (uint16_t)size);
    apfs_zero(val + *len, room);
    apfs_copy(val + *len, data, size);
    *len += room;
    apfs_put_le16(val + base, (uint16_t)(count + 1u));
    apfs_put_le16(val + base + 2, (uint16_t)(*len - head - 4u));
    return APFS_ERR_OK;
}

/* ---- inodes ---- */

int apfs_inode_load(struct apfs_edit *e, uint64_t id, struct inode *n)
{
    int rc;

    if (id == 0 || (id & ~APFS_JKEY_ID_MASK) != 0)
        return APFS_ERR_CORRUPT;
    apfs_key_make(&e->inode_key, id, APFS_INODE);
    n->id = id;
    rc = apfs_record_get(e, &e->vol->tree, &e->inode_key, n->val, INODE_BYTES, &n->len);
    if (rc == APFS_ERR_OVERFLOW)
        return APFS_ERR_UNSUPPORTED;
    if (rc != APFS_ERR_OK)
        return rc;
    if (n->len < INODE_FIXED)
        return APFS_ERR_CORRUPT;
    rc = apfs_fields_check(n->val, n->len, INODE_FIXED);
    if (rc == APFS_ERR_OK && (apfs_le64(n->val + I(internal_flags)) & INODE_DIR_STATS) != 0)
        rc = APFS_ERR_UNSUPPORTED;
    return rc;
}

int apfs_inode_add(struct apfs_edit *e, const struct inode *n)
{
    struct apfs_volume_info *info = &e->vol->info;

    switch (apfs_inode_kind(n)) {
    case KIND_FILE:
        info->files++;
        break;
    case KIND_DIRECTORY:
        info->directories++;
        break;
    case KIND_SYMLINK:
        info->symlinks++;
        break;
    default:
        info->others++;
        break;
    }
    apfs_key_make(&e->inode_key, n->id, APFS_INODE);
    return apfs_record_add(e, &e->inode_key, n->val, n->len);
}

int apfs_inode_store(struct apfs_edit *e, const struct inode *n)
{
    apfs_volume_changed(e->vol, n->id);
    apfs_key_make(&e->inode_key, n->id, APFS_INODE);
    return apfs_record_set(e, &e->inode_key, n->val, n->len);
}

int apfs_inode_remove(struct apfs_edit *e, const struct inode *n)
{
    struct apfs_volume_info *info = &e->vol->info;
    uint64_t *count = apfs_inode_kind(n) == KIND_FILE        ? &info->files
                      : apfs_inode_kind(n) == KIND_DIRECTORY ? &info->directories
                      : apfs_inode_kind(n) == KIND_SYMLINK   ? &info->symlinks
                                                             : &info->others;

    if (*count != 0)
        (*count)--;
    apfs_volume_changed(e->vol, n->id);
    apfs_key_make(&e->inode_key, n->id, APFS_INODE);
    return apfs_record_remove(e, &e->inode_key);
}
