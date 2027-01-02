/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "model.h"

#include <apfs/apfs.h>
#include <apfs/hash.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define DIRECTORY 4u
#define FILE_KIND 8u
#define SYMLINK 10u
#define HIDDEN_FLAG 0x8000u
#define KIND_OF(mode) ((uint32_t)(mode) >> 12)

/* One that fits its record, some that do not, one that its value turns into another flag, and one
   that is always a stream. */
const char *const model_attribute_names[MODEL_ATTRIBUTES] = {
    "org.example.short",    "org.example.medium",   "org.example.long",
    "org.example.\xc3\xa9", "com.apple.FinderInfo", "com.apple.ResourceFork"};

static void *must(void *p)
{
    if (p == NULL)
        exit(2);
    return p;
}

void model_init(struct model *m, int folds, const struct apfs_file_info *root)
{
    uint32_t i;

    memset(m, 0, sizeof(*m));
    m->folds = folds;
    for (i = 0; i < MODEL_NAMES; i++)
        m->name[i].node = -1;
    m->node[0].ino = 2;
    m->node[0].kind = DIRECTORY;
    m->node[0].links = 1;
    m->node[0].mode = root->mode;
    m->node[0].owner = root->owner;
    m->node[0].group = root->group;
    m->node[0].flags = root->bsd_flags;
    m->node[0].create_time = root->create_time;
    m->node[0].mod_time = root->mod_time;
    m->node[0].change_time = root->change_time;
    m->node[0].access_time = root->access_time;
}

void model_forget(struct model *m, int node)
{
    struct model_node *n = &m->node[node];
    uint32_t i;

    free(n->data);
    for (i = 0; i < MODEL_ATTRIBUTES; i++)
        free(n->attribute[i].value);
    memset(n, 0, sizeof(*n));
}

void model_free(struct model *m)
{
    int i;

    for (i = 0; i < (int)MODEL_NODES; i++)
        model_forget(m, i);
}

int model_find(const struct model *m, int dir, const uint8_t *name, uint32_t len)
{
    int i;

    for (i = 0; i < (int)MODEL_NAMES; i++) {
        if (m->name[i].node >= 0 && m->name[i].dir == dir &&
            apfs_name_equal(m->name[i].name, m->name[i].len, name, len, m->folds))
            return i;
    }
    return -1;
}

uint32_t model_entries(const struct model *m, int dir)
{
    uint32_t n = 0;
    uint32_t i;

    for (i = 0; i < MODEL_NAMES; i++)
        n += m->name[i].node >= 0 && m->name[i].dir == dir;
    return n;
}

static void changed(struct model *m, int node, uint64_t time)
{
    m->node[node].mod_time = time;
    m->node[node].change_time = time;
}

static int put_name(struct model *m, int dir, const uint8_t *name, uint32_t len, int node)
{
    int i;

    for (i = 0; i < (int)MODEL_NAMES && m->name[i].node >= 0; i++)
        ;
    if (i == (int)MODEL_NAMES)
        exit(2);
    m->name[i].node = node;
    m->name[i].dir = dir;
    m->name[i].len = len;
    memcpy(m->name[i].name, name, len);
    m->names++;
    return i;
}

int model_make(struct model *m, int dir, const uint8_t *name, uint32_t len,
               const struct apfs_new_file *file, uint64_t ino)
{
    struct model_node *n;
    int i;

    if (m->node[dir].kind != DIRECTORY)
        return APFS_ERR_NOTDIR;
    if (model_find(m, dir, name, len) >= 0)
        return APFS_ERR_EXIST;
    for (i = 0; i < (int)MODEL_NODES && m->node[i].ino != 0; i++)
        ;
    if (i == (int)MODEL_NODES)
        exit(2);
    n = &m->node[i];
    n->ino = ino;
    n->kind = KIND_OF(file->mode);
    n->links = 1;
    n->mode = file->mode;
    n->owner = file->owner;
    n->group = file->group;
    n->flags = file->bsd_flags;
    n->create_time = n->mod_time = n->change_time = n->access_time = file->time;
    if (file->target != NULL) {
        memcpy(n->target, file->target, file->target_len);
        n->size = file->target_len;
    }
    put_name(m, dir, name, len, i);
    changed(m, dir, file->time);
    return APFS_ERR_OK;
}

int model_link(struct model *m, int node, int dir, const uint8_t *name, uint32_t len, uint64_t time)
{
    if (m->node[node].kind == DIRECTORY)
        return APFS_ERR_PERM;
    if (m->node[dir].kind != DIRECTORY)
        return APFS_ERR_NOTDIR;
    if (model_find(m, dir, name, len) >= 0)
        return APFS_ERR_EXIST;
    put_name(m, dir, name, len, node);
    m->node[node].links++;
    m->node[node].change_time = time;
    changed(m, dir, time);
    return APFS_ERR_OK;
}

static void drop_name(struct model *m, int at, uint64_t time, int *gone)
{
    const int node = m->name[at].node;

    m->name[at].node = -1;
    m->names--;
    m->node[node].links--;
    m->node[node].change_time = time;
    if (m->node[node].links == 0)
        *gone = node;
}

int model_remove(struct model *m, int dir, const uint8_t *name, uint32_t len, int directory,
                 uint64_t time, int *gone)
{
    int at;

    *gone = -1;
    if (m->node[dir].kind != DIRECTORY)
        return APFS_ERR_NOTDIR;
    at = model_find(m, dir, name, len);
    if (at < 0)
        return APFS_ERR_NOTFOUND;
    if ((m->node[m->name[at].node].kind == DIRECTORY) != directory)
        return directory ? APFS_ERR_NOTDIR : APFS_ERR_ISDIR;
    if (directory && model_entries(m, m->name[at].node) != 0)
        return APFS_ERR_NOTEMPTY;
    drop_name(m, at, time, gone);
    changed(m, dir, time);
    return APFS_ERR_OK;
}

static int is_inside(const struct model *m, int dir, int above)
{
    int i;

    while (dir != above && dir != 0) {
        for (i = 0; m->name[i].node != dir; i++)
            ;
        dir = m->name[i].dir;
    }
    return dir == above;
}

int model_rename(struct model *m, int from_dir, const uint8_t *from, uint32_t from_len, int to_dir,
                 const uint8_t *to, uint32_t to_len, uint32_t flags, uint64_t time, int *gone)
{
    struct model_name *a;
    struct model_name *b = NULL;
    int at;
    int over;

    *gone = -1;
    if (flags == (APFS_RENAME_SWAP | APFS_RENAME_EXCL))
        return APFS_ERR_INVAL;
    if (m->node[from_dir].kind != DIRECTORY || m->node[to_dir].kind != DIRECTORY)
        return APFS_ERR_NOTDIR;
    at = model_find(m, from_dir, from, from_len);
    if (at < 0)
        return APFS_ERR_NOTFOUND;
    a = &m->name[at];
    over = model_find(m, to_dir, to, to_len);
    if (over >= 0)
        b = &m->name[over];
    if (flags == APFS_RENAME_SWAP) {
        int node;

        if (b == NULL)
            return APFS_ERR_NOTFOUND;
        if (a->node == b->node)
            return APFS_ERR_OK;
        if ((m->node[a->node].kind == DIRECTORY && is_inside(m, to_dir, a->node)) ||
            (m->node[b->node].kind == DIRECTORY && is_inside(m, from_dir, b->node)))
            return APFS_ERR_INVAL;
        node = a->node;
        a->node = b->node;
        b->node = node;
        m->node[a->node].change_time = time;
        m->node[b->node].change_time = time;
        changed(m, from_dir, time);
        changed(m, to_dir, time);
        return APFS_ERR_OK;
    }
    if (b != NULL && b != a) {
        const int a_is_dir = m->node[a->node].kind == DIRECTORY;
        const int b_is_dir = m->node[b->node].kind == DIRECTORY;

        if (flags == APFS_RENAME_EXCL)
            return APFS_ERR_EXIST;
        if (a->node == b->node)
            return APFS_ERR_OK;
        if (a_is_dir != b_is_dir)
            return a_is_dir ? APFS_ERR_NOTDIR : APFS_ERR_ISDIR;
    }
    if (b == a && a->len == to_len && memcmp(a->name, to, to_len) == 0)
        return APFS_ERR_OK;
    if (m->node[a->node].kind == DIRECTORY && is_inside(m, to_dir, a->node))
        return APFS_ERR_INVAL;
    if (b != NULL && b != a) {
        if (m->node[b->node].kind == DIRECTORY && model_entries(m, b->node) != 0)
            return APFS_ERR_NOTEMPTY;
        drop_name(m, over, time, gone);
    }
    a->dir = to_dir;
    a->len = to_len;
    memcpy(a->name, to, to_len);
    m->node[a->node].change_time = time;
    changed(m, from_dir, time);
    changed(m, to_dir, time);
    return APFS_ERR_OK;
}

void model_resize(struct model *m, int node, uint64_t size)
{
    struct model_node *n = &m->node[node];

    n->data = must(realloc(n->data, (size_t)size + 1u));
    if (size > n->size)
        memset(n->data + n->size, 0, (size_t)(size - n->size));
    n->size = size;
}

int model_set_attribute(struct model *m, int node, uint32_t which, const uint8_t *value,
                        uint32_t len, uint32_t flags, uint64_t time)
{
    struct model_attribute *a = &m->node[node].attribute[which];

    if (value == NULL) {
        if (!a->exists)
            return APFS_ERR_NOTFOUND;
        a->exists = 0;
        m->node[node].change_time = time;
        return APFS_ERR_OK;
    }
    if (which == 5 && m->node[node].kind != FILE_KIND)
        return APFS_ERR_PERM;
    if (which == 4 && len != 32)
        return APFS_ERR_RANGE;
    if (a->exists && flags == APFS_XATTR_CREATE)
        return APFS_ERR_EXIST;
    if (!a->exists && flags == APFS_XATTR_REPLACE)
        return APFS_ERR_NOTFOUND;
    a->exists = 1;
    a->len = len;
    a->value = must(realloc(a->value, (size_t)len + 1u));
    memcpy(a->value, value, len);
    /* Finder information that says invisible sets the flag, for good (probes H.4). */
    if (which == 4 && (value[8] & 0x40) != 0)
        m->node[node].flags |= HIDDEN_FLAG;
    m->node[node].change_time = time;
    return APFS_ERR_OK;
}

void model_set_flags(struct model *m, int node, uint32_t flags)
{
    static const uint8_t zero[32];
    struct model_attribute *a = &m->node[node].attribute[4];

    m->node[node].flags = flags;
    if ((flags & HIDDEN_FLAG) != 0 || !a->exists)
        return;
    a->value[8] &= (uint8_t)~0x40u;
    a->exists = memcmp(a->value, zero, sizeof(zero)) != 0;
}

/* ---- digests ---- */

#define START 0xcbf29ce484222325u

static uint64_t mix(uint64_t h, const void *p, size_t len)
{
    const uint8_t *b = p;
    size_t i;

    for (i = 0; i + 8u <= len; i += 8u) {
        h = (h ^ apfs_le64(b + i)) * 0x9e3779b97f4a7c15u;
        h ^= h >> 32;
    }
    for (; i < len; i++)
        h = (h ^ b[i]) * 0x100000001b3u;
    return (h ^ len) * 0x9e3779b97f4a7c15u;
}

static uint64_t mix_number(uint64_t h, uint64_t v)
{
    return mix(h, &v, sizeof(v));
}

static uint64_t name_digest(uint64_t dir, const uint8_t *name, uint32_t len, uint64_t ino,
                            uint32_t kind)
{
    uint64_t h = mix_number(START, dir);

    h = mix(h, name, len);
    h = mix_number(h, ino);
    return mix_number(h, kind);
}

static uint64_t fields_digest(uint64_t ino, uint16_t mode, uint32_t owner, uint32_t group,
                              uint32_t flags, uint32_t links, const uint64_t times[4])
{
    uint64_t h = mix_number(START, ino);

    h = mix_number(h, mode);
    h = mix_number(h, (uint64_t)owner << 32 | group);
    h = mix_number(h, (uint64_t)flags << 32 | links);
    return mix(h, times, 32);
}

static uint64_t attribute_digest(const char *name, size_t name_len, const uint8_t *value,
                                 size_t len)
{
    return mix(mix(START, name, name_len), value, len);
}

struct parts {
    uint64_t fields;
    uint64_t contents;
    uint64_t attributes;
    uint64_t size;
};

static struct parts node_parts(const struct model *m, int at)
{
    const struct model_node *n = &m->node[at];
    const uint64_t times[4] = {n->create_time, n->mod_time, n->change_time, n->access_time};
    const uint32_t links = n->kind == DIRECTORY ? model_entries(m, at) : n->links;
    struct parts p = {0};
    uint32_t i;

    p.fields = fields_digest(n->ino, n->mode, n->owner, n->group, n->flags, links, times);
    if (n->kind == FILE_KIND) {
        p.size = n->size;
        p.contents = mix(START, n->data, (size_t)n->size);
    }
    for (i = 0; i < MODEL_ATTRIBUTES; i++) {
        if (n->attribute[i].exists)
            p.attributes +=
                attribute_digest(model_attribute_names[i], strlen(model_attribute_names[i]),
                                 n->attribute[i].value, n->attribute[i].len);
    }
    if (n->kind == SYMLINK)
        p.attributes += attribute_digest("com.apple.fs.symlink", 20, (const uint8_t *)n->target,
                                         (size_t)n->size + 1u);
    return p;
}

struct xattrs {
    const struct apfs_volume *vol;
    uint64_t ino;
    uint64_t sum;
};

static int add_xattr(const char *name, uint32_t len, void *arg)
{
    struct xattrs *x = arg;
    uint64_t size = 0;
    size_t got = 0;
    uint8_t *value;
    uint8_t probe;
    int rc = apfs_volume_readxattr(x->vol, x->ino, name, len, 0, &probe, 1, &got, &size);

    if (rc != APFS_ERR_OK)
        return rc;
    value = must(malloc((size_t)size + 1u));
    rc = apfs_volume_readxattr(x->vol, x->ino, name, len, 0, value, (size_t)size, &got, &size);
    if (rc == APFS_ERR_OK && got != size)
        rc = APFS_ERR_CORRUPT;
    x->sum += attribute_digest(name, len, value, got);
    free(value);
    return rc;
}

static int volume_parts(const struct apfs_volume *vol, uint64_t ino, struct parts *p)
{
    struct xattrs x = {vol, ino, 0};
    struct apfs_file_info info;
    uint64_t times[4];
    int rc = apfs_volume_stat(vol, ino, &info);

    memset(p, 0, sizeof(*p));
    if (rc != APFS_ERR_OK)
        return rc;
    times[0] = info.create_time;
    times[1] = info.mod_time;
    times[2] = info.change_time;
    times[3] = info.access_time;
    p->fields =
        fields_digest(ino, info.mode, info.owner, info.group, info.bsd_flags, info.links, times);
    if (KIND_OF(info.mode) == FILE_KIND) {
        uint8_t *data = must(malloc((size_t)info.size + 1u));
        size_t done = 0;

        p->size = info.size;
        while (rc == APFS_ERR_OK && done < info.size) {
            size_t got = 0;

            rc = apfs_volume_read(vol, ino, done, data + done, (size_t)info.size - done, &got);
            if (rc == APFS_ERR_OK && got == 0)
                rc = APFS_ERR_CORRUPT;
            done += got;
        }
        p->contents = mix(START, data, done);
        free(data);
    }
    if (rc == APFS_ERR_OK)
        rc = apfs_volume_listxattr(vol, ino, add_xattr, &x);
    p->attributes = x.sum;
    return rc;
}

/* The links of a file, each of them by its number and by its name. */
static int links_sound(const struct apfs_volume *vol, uint64_t ino, uint32_t links)
{
    uint8_t name[APFS_NAME_BYTES];
    struct apfs_link link;
    struct apfs_drec d;
    uint64_t from = 0;
    uint64_t file = 0;
    uint32_t n = 0;
    int rc;

    while ((rc = apfs_volume_link_from(vol, ino, from, &link, name, sizeof(name))) == APFS_ERR_OK) {
        if (link.id < from || apfs_volume_link_file(vol, link.id, &file) != APFS_ERR_OK ||
            file != ino ||
            apfs_volume_lookup(vol, link.parent_id, name, link.name_len, &d) != APFS_ERR_OK ||
            d.file_id != ino || d.link != link.id)
            return 0;
        from = link.id + 1;
        n++;
    }
    /* One that never had a second name has no numbers for them. */
    return rc == APFS_ERR_NOTFOUND && (n == links || (n == 0 && links == 1)) &&
           apfs_volume_link_file(vol, ino, &file) == APFS_ERR_NOTFOUND;
}

static uint64_t parts_digest(const struct parts *p)
{
    return mix(START, p, sizeof(*p));
}

uint64_t model_digest(const struct model *m)
{
    uint64_t sum = 0;
    int i;

    for (i = 0; i < (int)MODEL_NODES; i++) {
        if (m->node[i].ino != 0 && m->node[i].links != 0) {
            const struct parts p = node_parts(m, i);

            sum += parts_digest(&p);
        }
    }
    for (i = 0; i < (int)MODEL_NAMES; i++) {
        const struct model_name *n = &m->name[i];

        if (n->node >= 0)
            sum += name_digest(m->node[n->dir].ino, n->name, n->len, m->node[n->node].ino,
                               m->node[n->node].kind);
    }
    return sum;
}

struct tree {
    const struct apfs_volume *vol;
    uint64_t dir;
    uint64_t sum;
    uint64_t *seen; /* files with several names count once */
    size_t seen_n;
    uint64_t *todo;
    size_t todo_n;
};

static uint64_t *grow(uint64_t *list, size_t n)
{
    return (n & (n - 1u)) != 0 && n != 0 ? list : must(realloc(list, (n * 2u + 1u) * 8u));
}

static int add_entry(const uint8_t *name, uint32_t len, const struct apfs_drec *d, void *arg)
{
    struct tree *t = arg;
    struct parts p;
    size_t i;
    int rc;

    t->sum += name_digest(t->dir, name, len, d->file_id, d->flags & 0xfu);
    for (i = 0; i < t->seen_n && t->seen[i] != d->file_id; i++)
        ;
    if (i < t->seen_n)
        return 0;
    t->seen = grow(t->seen, t->seen_n);
    t->seen[t->seen_n++] = d->file_id;
    rc = volume_parts(t->vol, d->file_id, &p);
    if (rc != APFS_ERR_OK)
        return rc;
    t->sum += parts_digest(&p);
    if ((d->flags & 0xfu) == DIRECTORY) {
        t->todo = grow(t->todo, t->todo_n);
        t->todo[t->todo_n++] = d->file_id;
    }
    return 0;
}

uint64_t volume_digest(const struct apfs_volume *vol)
{
    struct tree t = {.vol = vol};
    struct parts p;
    int rc = volume_parts(vol, 2, &p);

    t.sum = parts_digest(&p);
    t.todo = grow(NULL, 0);
    t.todo[t.todo_n++] = 2;
    while (rc == APFS_ERR_OK && t.todo_n != 0) {
        t.dir = t.todo[--t.todo_n];
        rc = apfs_volume_listdir(vol, t.dir, add_entry, &t);
    }
    free(t.todo);
    free(t.seen);
    return rc == APFS_ERR_OK ? t.sum : 0;
}

/* ---- comparing ---- */

struct names {
    const struct model *m;
    int dir;
    uint32_t n;
    char *text;
    size_t cap;
};

static int check_entry(const uint8_t *name, uint32_t len, const struct apfs_drec *d, void *arg)
{
    struct names *c = arg;
    const int at = model_find(c->m, c->dir, name, len);

    c->n++;
    if (at < 0 || c->m->name[at].len != len || memcmp(c->m->name[at].name, name, len) != 0 ||
        c->m->node[c->m->name[at].node].ino != d->file_id ||
        c->m->node[c->m->name[at].node].kind != (d->flags & 0xfu)) {
        snprintf(c->text, c->cap, "directory %llu: entry %.*s of %llu",
                 (unsigned long long)c->m->node[c->dir].ino, (int)len, (const char *)name,
                 (unsigned long long)d->file_id);
        return 1;
    }
    return 0;
}

/* The first byte of a file that is not what the model has. */
static uint64_t first_difference(const struct model_node *n, const struct apfs_volume *vol)
{
    uint8_t block[4096];
    uint64_t at = 0;

    while (at < n->size) {
        size_t got = 0;
        size_t i;

        if (apfs_volume_read(vol, n->ino, at, block, sizeof(block), &got) != APFS_ERR_OK ||
            got == 0)
            break;
        for (i = 0; i < got && at + i < n->size; i++) {
            if (block[i] != n->data[at + i])
                return at + i;
        }
        at += got;
    }
    return at;
}

void model_compare(const struct model *m, const struct apfs_volume *vol, char *text, size_t cap)
{
    int i;

    text[0] = '\0';
    for (i = 0; i < (int)MODEL_NODES && text[0] == '\0'; i++) {
        const struct model_node *n = &m->node[i];
        struct names c = {m, i, 0, text, cap};
        struct parts want;
        struct parts got;
        int rc;

        if (n->ino == 0 || n->links == 0)
            continue;
        want = node_parts(m, i);
        rc = volume_parts(vol, n->ino, &got);
        if (rc == APFS_ERR_OK && n->kind == DIRECTORY)
            rc = apfs_volume_listdir(vol, n->ino, check_entry, &c);
        if (text[0] != '\0')
            return;
        if (rc != APFS_ERR_OK)
            snprintf(text, cap, "inode %llu: error %d", (unsigned long long)n->ino, rc);
        else if (n->kind == DIRECTORY && c.n != model_entries(m, i))
            snprintf(text, cap, "directory %llu: %u entries", (unsigned long long)n->ino, c.n);
        else if (n->kind != DIRECTORY && !links_sound(vol, n->ino, n->links))
            snprintf(text, cap, "inode %llu: links", (unsigned long long)n->ino);
        else if (want.fields != got.fields)
            snprintf(text, cap, "inode %llu: fields", (unsigned long long)n->ino);
        else if (want.size != got.size)
            snprintf(text, cap, "inode %llu: size %llu, not %llu", (unsigned long long)n->ino,
                     (unsigned long long)got.size, (unsigned long long)want.size);
        else if (want.contents != got.contents)
            snprintf(text, cap, "inode %llu: contents at %llu of %llu", (unsigned long long)n->ino,
                     (unsigned long long)first_difference(n, vol), (unsigned long long)n->size);
        else if (want.attributes != got.attributes)
            snprintf(text, cap, "inode %llu: attributes", (unsigned long long)n->ino);
    }
}

/* ---- loading ---- */

struct loading {
    struct model *m;
    const struct apfs_volume *vol;
    int dir;
    int node;
};

static int load_xattr(const char *name, uint32_t len, void *arg)
{
    struct loading *l = arg;
    struct model_node *n = &l->m->node[l->node];
    struct model_attribute *a = n->attribute;
    uint64_t size = 0;
    size_t got = 0;
    uint8_t probe;
    uint32_t i;
    int rc;

    if (n->kind == SYMLINK && len == 20 && memcmp(name, "com.apple.fs.symlink", 20) == 0) {
        rc = apfs_volume_getxattr(l->vol, n->ino, name, len, n->target, sizeof(n->target), &got);
        n->size = got == 0 ? 0 : got - 1u;
        return rc;
    }
    for (i = 0; i < MODEL_ATTRIBUTES && (strlen(model_attribute_names[i]) != len ||
                                         memcmp(model_attribute_names[i], name, len) != 0);
         i++)
        ;
    if (i == MODEL_ATTRIBUTES)
        return APFS_ERR_UNSUPPORTED;
    a += i;
    rc = apfs_volume_readxattr(l->vol, n->ino, name, len, 0, &probe, 1, &got, &size);
    if (rc != APFS_ERR_OK)
        return rc;
    a->exists = 1;
    a->len = (uint32_t)size;
    a->value = must(malloc((size_t)size + 1u));
    return apfs_volume_readxattr(l->vol, n->ino, name, len, 0, a->value, (size_t)size, &got, &size);
}

static int load_node(struct loading *l, uint64_t ino, int at)
{
    struct model_node *n = &l->m->node[at];
    struct apfs_file_info info;
    size_t done = 0;
    int rc = apfs_volume_stat(l->vol, ino, &info);

    if (rc != APFS_ERR_OK)
        return rc;
    n->ino = ino;
    n->kind = KIND_OF(info.mode);
    n->links = 0;
    n->mode = info.mode;
    n->owner = info.owner;
    n->group = info.group;
    n->flags = info.bsd_flags;
    n->create_time = info.create_time;
    n->mod_time = info.mod_time;
    n->change_time = info.change_time;
    n->access_time = info.access_time;
    l->node = at;
    if (n->kind == FILE_KIND) {
        n->size = info.size;
        n->data = must(malloc((size_t)info.size + 1u));
        while (done < info.size) {
            size_t got = 0;

            rc =
                apfs_volume_read(l->vol, ino, done, n->data + done, (size_t)info.size - done, &got);
            if (rc != APFS_ERR_OK || got == 0)
                return rc != APFS_ERR_OK ? rc : APFS_ERR_CORRUPT;
            done += got;
        }
    }
    return apfs_volume_listxattr(l->vol, ino, load_xattr, l);
}

static int load_entry(const uint8_t *name, uint32_t len, const struct apfs_drec *d, void *arg)
{
    struct loading *l = arg;
    int at;
    int rc;

    for (at = 0; at < (int)MODEL_NODES && l->m->node[at].ino != d->file_id; at++)
        ;
    if (at == (int)MODEL_NODES) {
        for (at = 0; at < (int)MODEL_NODES && l->m->node[at].ino != 0; at++)
            ;
        if (at == (int)MODEL_NODES)
            return APFS_ERR_OVERFLOW;
        rc = load_node(l, d->file_id, at);
        if (rc != APFS_ERR_OK)
            return rc;
    }
    l->m->node[at].links++;
    put_name(l->m, l->dir, name, len, at);
    return 0;
}

int model_load(struct model *m, const struct apfs_volume *vol)
{
    struct loading l = {m, vol, 0, 0};
    uint8_t *done = must(calloc(MODEL_NODES, 1));
    struct apfs_file_info root;
    int more = 1;
    int rc = apfs_volume_stat(vol, 2, &root);

    model_init(m, (vol->incompat_flags & APFS_INCOMPAT_CASE_INSENSITIVE) != 0, &root);
    if (rc == APFS_ERR_OK)
        rc = load_node(&l, 2, 0);
    m->node[0].links = 1;
    while (rc == APFS_ERR_OK && more) {
        more = 0;
        for (l.dir = 0; l.dir < (int)MODEL_NODES && rc == APFS_ERR_OK; l.dir++) {
            if (m->node[l.dir].kind != DIRECTORY || done[l.dir])
                continue;
            done[l.dir] = 1;
            more = 1;
            rc = apfs_volume_listdir(vol, m->node[l.dir].ino, load_entry, &l);
        }
    }
    free(done);
    return rc;
}
