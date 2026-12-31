/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The names of files: making, linking, renaming and removing them. A file with more than one name,
 * or that had more, has two sibling records for each (probes K.1). One without a name that is not
 * gone yet is in the private directory as 0x<inode>-dead (K.6).
 */

#include <apfs/hash.h>

#include "edit.h"

#define LINKS_MOST 32767u
#define SYMLINK_MOST 1023u
#define DEAD_NAME 32u

/* ---- entries ---- */

static int folds(const struct apfs_edit *e)
{
    return (e->vol->incompat_flags & APFS_INCOMPAT_CASE_INSENSITIVE) != 0;
}

static const uint8_t *entry_name(const struct entry *t, uint32_t *len)
{
    *len = t->key.len - 13u;
    return t->key.b + 12;
}

/* The key of a name as it is to be stored. */
static int entry_key(const struct apfs_edit *e, struct key *k, uint64_t dir, const uint8_t *name,
                     size_t len)
{
    uint32_t hash;
    int rc;

    if (len == 0 || len + 1u > APFS_DREC_LEN_MASK)
        return len == 0 ? APFS_ERR_INVAL : APFS_ERR_NAMETOOLONG;
    rc = apfs_name_hash_utf8(name, len, folds(e), &hash);
    if (rc != APFS_ERR_OK)
        return rc;
    apfs_key_make(k, dir, APFS_DIR_REC);
    apfs_put_le32(k->b + 8, ((uint32_t)len + 1u) | hash << APFS_DREC_HASH_SHIFT);
    apfs_copy(k->b + 12, name, len);
    k->b[12u + len] = 0;
    k->len = (uint32_t)len + 13u;
    return APFS_ERR_OK;
}

static int entry_find(struct apfs_edit *e, uint64_t dir, const uint8_t *name, size_t len,
                      struct entry *t)
{
    struct apfs_drec found;
    const uint8_t *p;
    uint32_t size;
    int rc = apfs_volume_lookup_name(e->vol, dir, name, len, &found, e->val, e->vol->block_size);

    if (rc != APFS_ERR_OK)
        return rc;
    rc = entry_key(e, &t->key, dir, e->val, found.name_len);
    if (rc == APFS_ERR_OK)
        rc = apfs_record_get(e, &e->vol->tree, &t->key, t->val, ENTRY_BYTES, &t->len);
    if (rc == APFS_ERR_NOTFOUND)
        return APFS_ERR_CORRUPT;
    if (rc != APFS_ERR_OK)
        return rc == APFS_ERR_OVERFLOW ? APFS_ERR_UNSUPPORTED : rc;
    if (t->len < DREC_FIXED || apfs_fields_check(t->val, t->len, DREC_FIXED) != APFS_ERR_OK)
        return APFS_ERR_CORRUPT;
    t->dir = dir;
    t->file = apfs_le64(t->val);
    t->kind = apfs_le16(t->val + 16) & 0xfu;
    t->sibling = 0;
    p = apfs_field_get(t->val, t->len, DREC_FIXED, FIELD_SIBLING, &size);
    if (p != NULL && size != 8)
        return APFS_ERR_CORRUPT;
    if (p != NULL)
        t->sibling = apfs_le64(p);
    return APFS_ERR_OK;
}

static void entry_make(struct entry *t, uint64_t file, uint32_t kind, uint64_t time)
{
    apfs_zero(t->val, DREC_FIXED);
    apfs_put_le64(t->val, file);
    apfs_put_le64(t->val + 8, time);
    apfs_put_le16(t->val + 16, (uint16_t)kind);
    t->len = DREC_FIXED;
    t->file = file;
    t->kind = kind;
    t->sibling = 0;
}

/* ---- the records of siblings ---- */

static int sibling_put(struct apfs_edit *e, uint64_t file, uint64_t sibling, uint64_t dir,
                       const uint8_t *name, uint32_t len)
{
    apfs_put_le64(e->val, dir);
    apfs_put_le16(e->val + 8, (uint16_t)(len + 1u));
    apfs_copy(e->val + 10, name, len);
    e->val[10u + len] = 0;
    apfs_key_make64(&e->key[0], file, APFS_SIBLING_LINK, sibling);
    return apfs_record_set(e, &e->key[0], e->val, len + 11u);
}

static int sibling_map(struct apfs_edit *e, uint64_t file, uint64_t sibling)
{
    uint8_t val[8];

    apfs_put_le64(val, file);
    apfs_key_make(&e->key[0], sibling, APFS_SIBLING_MAP);
    return apfs_record_add(e, &e->key[0], val, sizeof(val));
}

static int sibling_remove(struct apfs_edit *e, uint64_t file, uint64_t sibling)
{
    int rc;

    if (sibling == 0)
        return APFS_ERR_OK;
    apfs_key_make64(&e->key[0], file, APFS_SIBLING_LINK, sibling);
    rc = apfs_record_remove(e, &e->key[0]);
    if (rc != APFS_ERR_OK)
        return rc;
    apfs_key_make(&e->key[0], sibling, APFS_SIBLING_MAP);
    return apfs_record_remove(e, &e->key[0]);
}

/* Gives an entry an id among its siblings. The entry itself is for the caller to store. */
static int sibling_make(struct apfs_edit *e, struct entry *t)
{
    const uint8_t *name;
    uint8_t val[8];
    uint32_t len;
    int rc;

    t->sibling = apfs_edit_new_id(e);
    apfs_put_le64(val, t->sibling);
    rc = apfs_field_set(t->val, &t->len, ENTRY_BYTES, DREC_FIXED, FIELD_SIBLING,
                        FIELD_SIBLING_FLAGS, val, sizeof(val));
    name = entry_name(t, &len);
    if (rc == APFS_ERR_OK)
        rc = sibling_put(e, t->file, t->sibling, t->dir, name, len);
    return rc == APFS_ERR_OK ? sibling_map(e, t->file, t->sibling) : rc;
}

/* ---- inodes and their names ---- */

/* The name that an inode has is that of its first link. */
static int inode_named(const struct inode *n, uint64_t dir, const uint8_t *name, uint32_t len)
{
    uint32_t size;
    const uint8_t *p = apfs_field_get(n->val, n->len, INODE_FIXED, FIELD_NAME, &size);
    uint32_t i;

    if (p == NULL || apfs_le64(n->val + I(parent_id)) != dir || size != len + 1u)
        return 0;
    for (i = 0; i < len && p[i] == name[i]; i++)
        ;
    return i == len;
}

static int inode_name(struct apfs_edit *e, struct inode *n, uint64_t dir, const uint8_t *name,
                      uint32_t len)
{
    apfs_put_le64(n->val + I(parent_id), dir);
    apfs_copy(e->data, name, len);
    e->data[len] = 0;
    return apfs_field_set(n->val, &n->len, INODE_BYTES, INODE_FIXED, FIELD_NAME, FIELD_NAME_FLAGS,
                          e->data, len + 1u);
}

static uint64_t parent_of(const struct inode *n)
{
    return apfs_le64(n->val + I(parent_id));
}

static uint32_t links_of(const struct inode *n)
{
    return apfs_le32(n->val + I(nchildren));
}

static void links_set(struct inode *n, uint32_t links)
{
    apfs_put_le32(n->val + I(nchildren), links);
}

/* A directory in which names can be made. One that was removed while it was in use has none. */
static int directory_load(struct apfs_edit *e, uint64_t dir, struct inode *n)
{
    const int rc = apfs_inode_load(e, dir, n);

    if (rc != APFS_ERR_OK)
        return rc;
    if (apfs_inode_kind(n) != KIND_DIRECTORY)
        return APFS_ERR_NOTDIR;
    return dir == PRIVATE_INODE || parent_of(n) == PRIVATE_INODE ? APFS_ERR_NOTFOUND : APFS_ERR_OK;
}

/* One entry more or less. */
static int directory_count(struct inode *dir, int more, uint64_t time)
{
    const uint32_t n = links_of(dir);

    if (more ? n == UINT32_MAX : n == 0)
        return APFS_ERR_CORRUPT;
    links_set(dir, more ? n + 1u : n - 1u);
    apfs_inode_changed(dir, time);
    return APFS_ERR_OK;
}

static void status_changed(struct inode *n, uint64_t time)
{
    const uint64_t modified = apfs_le64(n->val + I(mod_time));

    apfs_inode_changed(n, time);
    apfs_put_le64(n->val + I(mod_time), modified);
}

static void inode_new(struct inode *n, uint64_t id, uint64_t time)
{
    apfs_zero(n->val, INODE_FIXED);
    n->id = id;
    n->len = INODE_FIXED;
    apfs_put_le64(n->val + I(private_id), id);
    apfs_put_le64(n->val + I(create_time), time);
    apfs_put_le64(n->val + I(mod_time), time);
    apfs_put_le64(n->val + I(change_time), time);
    apfs_put_le64(n->val + I(access_time), time);
    apfs_put_le64(n->val + I(internal_flags), INODE_NO_FORK);
    apfs_put_le32(n->val + I(write_generation_counter), 1);
}

/* ---- the private directory ---- */

static uint32_t dead_name(uint64_t id, uint8_t *name)
{
    static const char digits[] = "0123456789abcdef";
    static const char end[] = "-dead";
    uint32_t n = 0;
    uint32_t shift = 60;
    uint32_t i;

    name[n++] = '0';
    name[n++] = 'x';
    while (shift != 0 && (id >> shift) == 0)
        shift -= 4u;
    for (;; shift -= 4u) {
        name[n++] = (uint8_t)digits[(id >> shift) & 15u];
        if (shift == 0)
            break;
    }
    for (i = 0; end[i] != '\0'; i++)
        name[n++] = (uint8_t)end[i];
    return n;
}

static int private_count(struct apfs_edit *e, int more, uint64_t time)
{
    struct inode *dir = &e->inode[4];
    int rc = apfs_inode_load(e, PRIVATE_INODE, dir);

    if (rc == APFS_ERR_OK)
        rc = directory_count(dir, more, time);
    return rc == APFS_ERR_OK ? apfs_inode_store(e, dir) : rc;
}

int apfs_hide(struct apfs_edit *e, struct inode *n, uint64_t time)
{
    struct entry *t = &e->entry[2];
    uint8_t name[DEAD_NAME];
    const uint32_t len = dead_name(n->id, name);
    int rc = entry_key(e, &t->key, PRIVATE_INODE, name, len);

    entry_make(t, n->id, apfs_inode_kind(n), time);
    if (rc == APFS_ERR_OK)
        rc = apfs_record_add(e, &t->key, t->val, t->len);
    if (rc == APFS_ERR_OK)
        rc = inode_name(e, n, PRIVATE_INODE, name, len);
    if (rc == APFS_ERR_OK)
        rc = private_count(e, 1, time);
    links_set(n, 0);
    return rc;
}

static int unhide(struct apfs_edit *e, const struct inode *n)
{
    struct entry *t = &e->entry[2];
    uint8_t name[DEAD_NAME];
    const uint32_t len = dead_name(n->id, name);
    int rc = entry_key(e, &t->key, PRIVATE_INODE, name, len);

    if (rc == APFS_ERR_OK)
        rc = apfs_record_remove(e, &t->key);
    return rc == APFS_ERR_OK ? private_count(e, 0, e->time) : rc;
}

int apfs_hidden_file(struct apfs_edit *e, struct inode *n, uint64_t time)
{
    inode_new(n, apfs_edit_new_id(e), time);
    apfs_put_le16(n->val + I(mode), (uint16_t)(KIND_FILE << 12));
    return apfs_hide(e, n, time);
}

static int is_hidden(const struct inode *n)
{
    return parent_of(n) == PRIVATE_INODE && n->id != PRIVATE_INODE;
}

int apfs_volume_reap(struct apfs_volume *vol, uint64_t ino)
{
    struct apfs_edit *e;
    struct inode *n;
    int rc = apfs_edit_of(vol, &e);

    while (rc == APFS_ERR_OK) {
        const uint32_t step = apfs_edit_step(e);
        const struct need need = {
            .records = 5, .neighbours = 4u * step, .runs = step, .kind = NEED_REMOVE};
        uint32_t budget = step;
        int gone;

        n = &e->inode[0];
        rc = apfs_inode_load(e, ino, n);
        if (rc == APFS_ERR_OK && !is_hidden(n))
            rc = APFS_ERR_INVAL;
        if (rc == APFS_ERR_OK && apfs_inode_kind(n) == KIND_DIRECTORY && links_of(n) != 0)
            rc = APFS_ERR_CORRUPT;
        if (rc == APFS_ERR_OK)
            rc = apfs_edit_begin(e, &need);
        if (rc != APFS_ERR_OK)
            break;
        rc = apfs_inode_strip(e, n, &budget);
        gone = budget != 0;
        if (rc == APFS_ERR_OK && gone)
            rc = unhide(e, n);
        if (rc == APFS_ERR_OK)
            rc = gone ? apfs_inode_remove(e, n) : apfs_inode_store(e, n);
        rc = apfs_edit_end(e, rc, 0);
        if (gone)
            break;
    }
    return rc;
}

int apfs_edit_tidy(struct apfs_edit *e)
{
    int rc = APFS_ERR_OK;

    if (e->garbage != 0)
        rc = apfs_volume_reap(e->vol, e->garbage);
    if (rc == APFS_ERR_OK)
        e->garbage = 0;
    return rc;
}

int apfs_volume_tidy(struct apfs_volume *vol)
{
    struct apfs_edit *e;
    const int rc = apfs_edit_of(vol, &e);

    return rc == APFS_ERR_OK ? apfs_edit_tidy(e) : rc;
}

struct hidden {
    uint64_t after;
    uint64_t found;
};

static int hidden_entry(const struct apfs_btree_entry *r, void *arg)
{
    struct hidden *h = arg;
    uint64_t id;

    if (r->key_len < 8 || apfs_jkey_id(apfs_le64(r->key)) != PRIVATE_INODE ||
        apfs_jkey_type(apfs_le64(r->key)) != APFS_DIR_REC)
        return 1;
    if (r->val_len < DREC_FIXED || r->val == NULL)
        return APFS_ERR_CORRUPT;
    id = apfs_le64(r->val);
    if (id > h->after && (h->found == 0 || id < h->found))
        h->found = id;
    return 0;
}

int apfs_volume_next_hidden(const struct apfs_volume *vol, uint64_t after, uint64_t *ino)
{
    struct hidden h = {after, 0};
    uint8_t key[8];
    int rc;

    if (vol == NULL || vol->host == NULL || ino == NULL)
        return APFS_ERR_INVAL;
    apfs_put_le64(key, PRIVATE_INODE | (uint64_t)APFS_DIR_REC << APFS_JKEY_TYPE_SHIFT);
    rc = apfs_btree_walk_from(&vol->tree, apfs_record_order, key, sizeof(key), hidden_entry, &h);
    if (rc < 0)
        return rc;
    *ino = h.found;
    return h.found != 0 ? APFS_ERR_OK : APFS_ERR_NOTFOUND;
}

/* ---- making ---- */

static int kind_is_known(uint32_t kind)
{
    return kind == KIND_FILE || kind == KIND_DIRECTORY || kind == KIND_SYMLINK ||
           kind == KIND_FIFO || kind == KIND_SOCKET;
}

int apfs_volume_make(struct apfs_volume *vol, uint64_t dir, const void *name, size_t name_len,
                     const struct apfs_new_file *file, uint64_t *ino)
{
    const struct need need = {.records = 4, .kind = NEED_CREATE};
    struct apfs_edit *e;
    struct entry *t;
    struct inode *parent;
    struct inode *n;
    int rc = apfs_edit_of(vol, &e);

    if (rc != APFS_ERR_OK)
        return rc;
    if (name == NULL || file == NULL || ino == NULL || !kind_is_known(KIND(file->mode)) ||
        (KIND(file->mode) == KIND_SYMLINK) != (file->target != NULL))
        return APFS_ERR_INVAL;
    if (file->target != NULL && (file->target_len == 0 || file->target_len > SYMLINK_MOST))
        return file->target_len == 0 ? APFS_ERR_INVAL : APFS_ERR_NAMETOOLONG;
    t = &e->entry[0];
    parent = &e->inode[0];
    n = &e->inode[1];
    rc = directory_load(e, dir, parent);
    if (rc != APFS_ERR_OK)
        return rc;
    rc = entry_find(e, dir, name, name_len, t);
    if (rc != APFS_ERR_NOTFOUND)
        return rc == APFS_ERR_OK ? APFS_ERR_EXIST : rc;
    rc = apfs_name_create_check(name, name_len);
    if (rc == APFS_ERR_OK)
        rc = entry_key(e, &t->key, dir, name, name_len);
    if (rc == APFS_ERR_OK)
        rc = apfs_edit_begin(e, &need);
    if (rc != APFS_ERR_OK)
        return rc;

    inode_new(n, apfs_edit_new_id(e), file->time);
    apfs_put_le16(n->val + I(mode), file->mode);
    apfs_put_le32(n->val + I(owner), file->owner);
    apfs_put_le32(n->val + I(group), file->group);
    apfs_put_le32(n->val + I(bsd_flags), file->bsd_flags & ~UF_COMPRESSED);
    links_set(n, KIND(file->mode) == KIND_DIRECTORY ? 0 : 1);
    rc = inode_name(e, n, dir, name, (uint32_t)name_len);
    if (rc == APFS_ERR_OK)
        rc = apfs_inode_add(e, n);
    if (rc == APFS_ERR_OK && file->target != NULL) {
        apfs_copy(e->data, file->target, file->target_len);
        e->data[file->target_len] = 0;
        rc = apfs_xattr_add(e, n->id, SYMLINK_NAME, XATTR_EMBEDDED | XATTR_FILE_SYSTEM, e->data,
                            file->target_len + 1u);
    }
    entry_make(t, n->id, KIND(file->mode), file->time);
    if (rc == APFS_ERR_OK)
        rc = apfs_record_add(e, &t->key, t->val, t->len);
    if (rc == APFS_ERR_OK)
        rc = directory_count(parent, 1, file->time);
    if (rc == APFS_ERR_OK)
        rc = apfs_inode_store(e, parent);
    *ino = n->id;
    return apfs_edit_end(e, rc, file->time);
}

int apfs_volume_link(struct apfs_volume *vol, uint64_t ino, uint64_t dir, const void *name,
                     size_t name_len, uint64_t time)
{
    const struct need need = {.records = 2u * NAME_RECORDS, .kind = NEED_CREATE};
    struct apfs_edit *e;
    struct entry *t;
    struct entry *first;
    struct inode *parent;
    struct inode *n;
    const uint8_t *p;
    uint32_t len;
    int rc = apfs_edit_of(vol, &e);

    if (rc != APFS_ERR_OK)
        return rc;
    if (name == NULL)
        return APFS_ERR_INVAL;
    t = &e->entry[0];
    first = &e->entry[1];
    parent = &e->inode[0];
    n = &e->inode[1];
    rc = apfs_inode_load(e, ino, n);
    if (rc == APFS_ERR_OK && apfs_inode_kind(n) == KIND_DIRECTORY)
        rc = APFS_ERR_PERM;
    if (rc == APFS_ERR_OK && (is_hidden(n) || links_of(n) == 0))
        rc = APFS_ERR_NOTFOUND;
    if (rc == APFS_ERR_OK && links_of(n) >= LINKS_MOST)
        rc = APFS_ERR_LINKS;
    if (rc == APFS_ERR_OK)
        rc = directory_load(e, dir, parent);
    if (rc != APFS_ERR_OK)
        return rc;
    rc = entry_find(e, dir, name, name_len, t);
    if (rc != APFS_ERR_NOTFOUND)
        return rc == APFS_ERR_OK ? APFS_ERR_EXIST : rc;
    rc = apfs_name_create_check(name, name_len);
    if (rc == APFS_ERR_OK)
        rc = entry_key(e, &t->key, dir, name, name_len);
    if (rc != APFS_ERR_OK)
        return rc;
    p = apfs_field_get(n->val, n->len, INODE_FIXED, FIELD_NAME, &len);
    if (p == NULL || len < 2)
        return APFS_ERR_CORRUPT;
    rc = entry_find(e, parent_of(n), p, len - 1u, first);
    if (rc == APFS_ERR_NOTFOUND || (rc == APFS_ERR_OK && first->file != ino))
        return APFS_ERR_CORRUPT;
    if (rc == APFS_ERR_OK)
        rc = apfs_edit_begin(e, &need);
    if (rc != APFS_ERR_OK)
        return rc;

    if (first->sibling == 0) {
        rc = sibling_make(e, first);
        if (rc == APFS_ERR_OK)
            rc = apfs_record_set(e, &first->key, first->val, first->len);
    }
    entry_make(t, ino, apfs_inode_kind(n), time);
    t->dir = dir;
    if (rc == APFS_ERR_OK)
        rc = sibling_make(e, t);
    if (rc == APFS_ERR_OK)
        rc = apfs_record_add(e, &t->key, t->val, t->len);
    links_set(n, links_of(n) + 1u);
    status_changed(n, time);
    if (rc == APFS_ERR_OK)
        rc = apfs_inode_store(e, n);
    if (rc == APFS_ERR_OK)
        rc = directory_count(parent, 1, time);
    if (rc == APFS_ERR_OK)
        rc = apfs_inode_store(e, parent);
    return apfs_edit_end(e, rc, time);
}

/* ---- removing ---- */

/* The name that a file has now, when the one that its inode had is gone: that of the sibling with
   the lowest number (probes 9). */
static int next_name(struct apfs_edit *e, struct inode *n)
{
    struct key *k = &e->key[1];
    uint32_t len;
    int rc;

    apfs_key_make(k, n->id, APFS_SIBLING_LINK);
    rc = apfs_record_after(e, k, e->val, e->vol->block_size, &len);
    if (rc == APFS_ERR_NOTFOUND)
        return APFS_ERR_CORRUPT;
    if (rc != APFS_ERR_OK)
        return rc;
    if (apfs_jkey_id(apfs_le64(k->b)) != n->id ||
        apfs_jkey_type(apfs_le64(k->b)) != APFS_SIBLING_LINK || len < 12 ||
        apfs_le16(e->val + 8) != len - 10u || len - 10u > APFS_DREC_LEN_MASK)
        return APFS_ERR_CORRUPT;
    return inode_name(e, n, apfs_le64(e->val), e->val + 10, len - 11u);
}

/* Whether an inode can be deleted whole in one step. */
static int is_small(struct apfs_edit *e, const struct inode *n, uint32_t *pieces, int *small)
{
    const uint32_t step = apfs_edit_step(e);
    const int rc = apfs_inode_weigh(e, n, step, pieces);

    *small = *pieces < step;
    return rc;
}

static struct need need_to_drop(uint32_t pieces)
{
    const struct need need = {.records = NAME_RECORDS + 4u,
                              .neighbours = 4u * pieces,
                              .runs = pieces,
                              .kind = NEED_REMOVE};
    return need;
}

/* Takes a name, whose entry is out of the tree already, from an inode. */
static int name_drop(struct apfs_edit *e, const struct entry *t, struct inode *n, int hide,
                     uint64_t time, uint64_t *left)
{
    uint32_t budget = UINT32_MAX;
    const uint8_t *name;
    uint32_t len;
    int rc = sibling_remove(e, n->id, t->sibling);

    if (rc != APFS_ERR_OK)
        return rc;
    if (apfs_inode_kind(n) != KIND_DIRECTORY && links_of(n) > 1u) {
        links_set(n, links_of(n) - 1u);
        status_changed(n, time);
        name = entry_name(t, &len);
        if (inode_named(n, t->dir, name, len))
            rc = next_name(e, n);
        return rc == APFS_ERR_OK ? apfs_inode_store(e, n) : rc;
    }
    if (hide) {
        *left = n->id;
        status_changed(n, time);
        rc = apfs_hide(e, n, time);
        return rc == APFS_ERR_OK ? apfs_inode_store(e, n) : rc;
    }
    rc = apfs_inode_strip(e, n, &budget);
    return rc == APFS_ERR_OK ? apfs_inode_remove(e, n) : rc;
}

static int name_remove(struct apfs_volume *vol, uint64_t dir, const void *name, size_t name_len,
                       int directory, int keep, uint64_t time, uint64_t *left)
{
    struct need need;
    struct apfs_edit *e;
    struct entry *t;
    struct inode *parent;
    struct inode *n;
    uint32_t pieces = 0;
    int small = 1;
    int rc = apfs_edit_of(vol, &e);

    if (rc != APFS_ERR_OK)
        return rc;
    if (name == NULL || left == NULL)
        return APFS_ERR_INVAL;
    *left = 0;
    t = &e->entry[0];
    parent = &e->inode[0];
    n = &e->inode[1];
    rc = directory_load(e, dir, parent);
    if (rc == APFS_ERR_OK)
        rc = entry_find(e, dir, name, name_len, t);
    if (rc != APFS_ERR_OK)
        return rc;
    rc = apfs_inode_load(e, t->file, n);
    if (rc != APFS_ERR_OK)
        return rc == APFS_ERR_NOTFOUND ? APFS_ERR_CORRUPT : rc;
    if ((apfs_inode_kind(n) == KIND_DIRECTORY) != directory)
        return directory ? APFS_ERR_NOTDIR : APFS_ERR_ISDIR;
    if (directory && links_of(n) != 0)
        return APFS_ERR_NOTEMPTY;
    if (!keep && (directory || links_of(n) <= 1u))
        rc = is_small(e, n, &pieces, &small);
    need = need_to_drop(small ? pieces : 0);
    if (rc == APFS_ERR_OK)
        rc = apfs_edit_begin(e, &need);
    if (rc != APFS_ERR_OK)
        return rc;

    rc = apfs_record_remove(e, &t->key);
    if (rc == APFS_ERR_OK)
        rc = name_drop(e, t, n, keep || !small, time, left);
    if (rc == APFS_ERR_OK)
        rc = directory_count(parent, 0, time);
    if (rc == APFS_ERR_OK)
        rc = apfs_inode_store(e, parent);
    return apfs_edit_end(e, rc, time);
}

int apfs_volume_unlink(struct apfs_volume *vol, uint64_t dir, const void *name, size_t name_len,
                       int keep, uint64_t time, uint64_t *left)
{
    return name_remove(vol, dir, name, name_len, 0, keep, time, left);
}

int apfs_volume_rmdir(struct apfs_volume *vol, uint64_t dir, const void *name, size_t name_len,
                      int keep, uint64_t time, uint64_t *left)
{
    return name_remove(vol, dir, name, name_len, 1, keep, time, left);
}

/* ---- renaming ---- */

/* Whether a directory is another one or lies above it. */
static int is_above(struct apfs_edit *e, uint64_t dir, uint64_t below, int *above)
{
    struct inode *n = &e->inode[4];
    uint64_t steps = e->vol->info.directories + 2u;

    *above = 0;
    while (below != ROOT_INODE && below != ROOT_PARENT) {
        int rc;

        if (below == dir) {
            *above = 1;
            return APFS_ERR_OK;
        }
        if (steps-- == 0)
            return APFS_ERR_CORRUPT; /* a ring */
        rc = apfs_inode_load(e, below, n);
        if (rc != APFS_ERR_OK)
            return rc == APFS_ERR_NOTFOUND ? APFS_ERR_CORRUPT : rc;
        below = parent_of(n);
    }
    return APFS_ERR_OK;
}

/* An inode that was at one entry is at another now, whose name and directory it takes over. The
   entry itself is for the caller to store. */
static int name_move(struct apfs_edit *e, struct inode *n, const struct entry *from,
                     const struct key *to, uint64_t dir, uint64_t time)
{
    const uint8_t *old;
    uint32_t old_len;
    const uint32_t len = to->len - 13u;
    int rc = APFS_ERR_OK;

    old = entry_name(from, &old_len);
    if (from->sibling == 0 || inode_named(n, from->dir, old, old_len))
        rc = inode_name(e, n, dir, to->b + 12, len);
    if (rc == APFS_ERR_OK && from->sibling != 0)
        rc = sibling_put(e, n->id, from->sibling, dir, to->b + 12, len);
    status_changed(n, time);
    return rc == APFS_ERR_OK ? apfs_inode_store(e, n) : rc;
}

static void moved_to(struct entry *t, uint64_t dir, uint64_t time)
{
    if (t->dir != dir)
        apfs_put_le64(t->val + 8, time);
}

static int same_bytes(const uint8_t *a, uint32_t a_len, const uint8_t *b, size_t b_len)
{
    uint32_t i;

    if (a_len != b_len)
        return 0;
    for (i = 0; i < a_len && a[i] == b[i]; i++)
        ;
    return i == a_len;
}

static int swap(struct apfs_edit *e, uint64_t time)
{
    struct entry *a = &e->entry[0];
    struct entry *b = &e->entry[1];
    struct inode *a_dir = &e->inode[0];
    struct inode *b_dir = a->dir == b->dir ? a_dir : &e->inode[1];
    struct inode *a_file = &e->inode[2];
    struct inode *b_file = &e->inode[3];
    const struct need need = {.records = 2u * NAME_RECORDS, .kind = NEED_CREATE};
    int above = 0;
    int rc = APFS_ERR_OK;

    if (a->kind == KIND_DIRECTORY)
        rc = is_above(e, a->file, b->dir, &above);
    if (rc == APFS_ERR_OK && !above && b->kind == KIND_DIRECTORY)
        rc = is_above(e, b->file, a->dir, &above);
    if (rc == APFS_ERR_OK && above)
        rc = APFS_ERR_INVAL;
    if (rc == APFS_ERR_OK)
        rc = apfs_edit_begin(e, &need);
    if (rc != APFS_ERR_OK)
        return rc;
    rc = name_move(e, a_file, a, &b->key, b->dir, time);
    if (rc == APFS_ERR_OK)
        rc = name_move(e, b_file, b, &a->key, a->dir, time);
    moved_to(a, b->dir, time);
    moved_to(b, a->dir, time);
    if (rc == APFS_ERR_OK)
        rc = apfs_record_set(e, &a->key, b->val, b->len);
    if (rc == APFS_ERR_OK)
        rc = apfs_record_set(e, &b->key, a->val, a->len);
    apfs_inode_changed(a_dir, time);
    if (rc == APFS_ERR_OK)
        rc = apfs_inode_store(e, a_dir);
    if (rc == APFS_ERR_OK && b_dir != a_dir) {
        apfs_inode_changed(b_dir, time);
        rc = apfs_inode_store(e, b_dir);
    }
    return apfs_edit_end(e, rc, time);
}

/* The entry goes to the key e->key[1], from which another one goes when `over` is set. */
static int move(struct apfs_edit *e, uint64_t dir, int over, int hide, uint32_t pieces,
                uint64_t time, uint64_t *left)
{
    struct entry *a = &e->entry[0];
    struct entry *b = &e->entry[1];
    struct key *to = &e->key[1];
    struct inode *a_dir = &e->inode[0];
    struct inode *b_dir = a->dir == dir ? a_dir : &e->inode[1];
    struct need need = need_to_drop(pieces);
    int rc;

    need.records += NAME_RECORDS;
    need.kind = NEED_CREATE;
    rc = apfs_edit_begin(e, &need);
    if (rc != APFS_ERR_OK)
        return rc;
    rc = apfs_record_remove(e, &a->key);
    if (rc == APFS_ERR_OK)
        rc = directory_count(a_dir, 0, time);
    if (rc == APFS_ERR_OK && over) {
        rc = apfs_record_remove(e, &b->key);
        if (rc == APFS_ERR_OK)
            rc = directory_count(b_dir, 0, time);
    }
    /* Before name_drop, which may use the key. */
    moved_to(a, dir, time);
    if (rc == APFS_ERR_OK)
        rc = apfs_record_add(e, to, a->val, a->len);
    if (rc == APFS_ERR_OK)
        rc = directory_count(b_dir, 1, time);
    if (rc == APFS_ERR_OK)
        rc = name_move(e, &e->inode[2], a, to, dir, time);
    if (rc == APFS_ERR_OK && over)
        rc = name_drop(e, b, &e->inode[3], hide, time, left);
    if (rc == APFS_ERR_OK)
        rc = apfs_inode_store(e, a_dir);
    if (rc == APFS_ERR_OK && b_dir != a_dir)
        rc = apfs_inode_store(e, b_dir);
    return apfs_edit_end(e, rc, time);
}

int apfs_volume_rename(struct apfs_volume *vol, uint64_t from_dir, const void *from,
                       size_t from_len, uint64_t to_dir, const void *to, size_t to_len,
                       uint32_t flags, int keep, uint64_t time, uint64_t *left)
{
    struct apfs_edit *e;
    struct entry *a;
    struct entry *b;
    struct inode *target;
    uint32_t pieces = 0;
    int small = 1;
    int above = 0;
    int over;
    int same;
    int rc = apfs_edit_of(vol, &e);

    if (rc != APFS_ERR_OK)
        return rc;
    if (from == NULL || to == NULL || left == NULL ||
        (flags & ~(APFS_RENAME_SWAP | APFS_RENAME_EXCL)) != 0 ||
        flags == (APFS_RENAME_SWAP | APFS_RENAME_EXCL))
        return APFS_ERR_INVAL;
    *left = 0;
    a = &e->entry[0];
    b = &e->entry[1];
    target = &e->inode[3];
    rc = directory_load(e, from_dir, &e->inode[0]);
    if (rc == APFS_ERR_OK && to_dir != from_dir)
        rc = directory_load(e, to_dir, &e->inode[1]);
    if (rc == APFS_ERR_OK)
        rc = entry_find(e, from_dir, from, from_len, a);
    if (rc == APFS_ERR_OK) {
        rc = apfs_inode_load(e, a->file, &e->inode[2]);
        if (rc == APFS_ERR_NOTFOUND)
            rc = APFS_ERR_CORRUPT;
    }
    if (rc != APFS_ERR_OK)
        return rc;
    rc = entry_find(e, to_dir, to, to_len, b);
    if (rc != APFS_ERR_OK && rc != APFS_ERR_NOTFOUND)
        return rc;
    over = rc == APFS_ERR_OK;
    if (!over && flags == APFS_RENAME_SWAP)
        return APFS_ERR_NOTFOUND;
    /* The name itself, perhaps in another spelling. */
    same = over && from_dir == to_dir && same_bytes(a->key.b, a->key.len, b->key.b, b->key.len);
    if (over && !same && flags == APFS_RENAME_EXCL)
        return APFS_ERR_EXIST;
    if (same &&
        (flags == APFS_RENAME_SWAP || same_bytes(a->key.b + 12, a->key.len - 13u, to, to_len)))
        return APFS_ERR_OK;
    if (over && !same && a->file == b->file)
        return APFS_ERR_OK; /* two names of one file: both stay (probes K.5) */
    if (over && !same) {
        rc = apfs_inode_load(e, b->file, target);
        if (rc != APFS_ERR_OK)
            return rc == APFS_ERR_NOTFOUND ? APFS_ERR_CORRUPT : rc;
        if (flags == APFS_RENAME_SWAP)
            return swap(e, time);
    }
    if (same)
        over = 0;
    if (over && a->kind == KIND_DIRECTORY && b->kind != KIND_DIRECTORY)
        return APFS_ERR_NOTDIR;
    if (over && a->kind != KIND_DIRECTORY && b->kind == KIND_DIRECTORY)
        return APFS_ERR_ISDIR;
    if (a->kind == KIND_DIRECTORY && from_dir != to_dir) {
        rc = is_above(e, a->file, to_dir, &above);
        if (rc != APFS_ERR_OK || above)
            return rc != APFS_ERR_OK ? rc : APFS_ERR_INVAL;
    }
    if (over && b->kind == KIND_DIRECTORY && links_of(target) != 0)
        return APFS_ERR_NOTEMPTY;
    if (over && !keep && (b->kind == KIND_DIRECTORY || links_of(target) <= 1u)) {
        rc = is_small(e, target, &pieces, &small);
        if (rc != APFS_ERR_OK)
            return rc;
    }
    rc = apfs_name_create_check(to, to_len);
    if (rc == APFS_ERR_OK)
        rc = entry_key(e, &e->key[1], to_dir, to, to_len);
    if (rc != APFS_ERR_OK)
        return rc;
    return move(e, to_dir, over, keep || !small, small ? pieces : 0, time, left);
}
