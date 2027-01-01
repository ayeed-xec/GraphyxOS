/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef WORKLOAD_H
#define WORKLOAD_H

/* Random operations on a volume and on its model. For one program each: it has the disk. */

#include "../apfs_crash/disk.h"
#include "model.h"

#define DATA_MOST (300u * 1024u)

struct workload {
    struct disk *disk;
    struct apfs_host device;
    struct apfs_container *c;
    struct apfs_volume vol;
    uint64_t fs_oid;
    struct model *m;
    uint64_t time;
    uint32_t cache;
    int aligned;    /* contents are never written over in place, which a power cut would show */
    int tails;      /* the library leaves what is behind the ends of files to the workload */
    int open_modes; /* everybody can read everything, for a look through a mount */
    uint64_t hidden[MODEL_NODES]; /* removed, but kept */
    uint32_t hidden_n;
    long done;
    long refused;
    long full;
    long again;
    void (*committed)(struct workload *w);
};

static uint8_t g_data[DATA_MOST];

static int commit(struct workload *w)
{
    const int rc = apfs_container_commit(w->c);

    if (rc == APFS_ERR_OK && w->committed != NULL)
        w->committed(w);
    return rc;
}

/* Runs a call until it does not ask for a commit any more. */
#define REPEAT(w, rc, call)                                                                        \
    do {                                                                                           \
        uint32_t tries_ = 0;                                                                       \
                                                                                                   \
        while (((rc) = (call)) == APFS_ERR_AGAIN && tries_ < 1000u) {                              \
            tries_++;                                                                              \
            (w)->again++;                                                                          \
            if (((rc) = commit(w)) != APFS_ERR_OK)                                                 \
                break;                                                                             \
        }                                                                                          \
        CHECK(tries_ < 1000u);                                                                     \
    } while (0)

static int work_open(struct workload *w)
{
    const struct apfs_open_options options = {
        .cache_blocks = w->cache, .name = "files (1)", .clears_tails = w->tails = (int)rnd(2)};
    int rc = apfs_container_open(&w->device, &options, &w->c);

    if (rc != APFS_ERR_OK)
        return rc;
    if (w->fs_oid == 0)
        w->fs_oid = apfs_container_nx(w->c)->fs_oid[0];
    rc = apfs_volume_attach(w->c, w->fs_oid, &w->vol);
    if (rc != APFS_ERR_OK) {
        apfs_container_close(w->c);
        w->c = NULL;
    }
    return rc;
}

/* What a mount does after a crash, and with it all that is hidden goes. */
static int work_recover(struct workload *w)
{
    uint64_t ino = 0;
    int rc;

    REPEAT(w, rc, apfs_volume_finish_truncations(&w->vol));
    REPEAT(w, rc, apfs_volume_tidy(&w->vol));
    while (rc == APFS_ERR_OK && (rc = apfs_volume_next_hidden(&w->vol, ino, &ino)) == APFS_ERR_OK)
        REPEAT(w, rc, apfs_volume_reap(&w->vol, ino));
    w->hidden_n = 0;
    return rc == APFS_ERR_NOTFOUND ? APFS_ERR_OK : rc;
}

static int work_close(struct workload *w)
{
    int rc = commit(w);

    CHECK(rc == APFS_ERR_OK);
    rc = apfs_volume_detach(&w->vol, ++w->time);

    if (rc == APFS_ERR_OK && w->committed != NULL)
        w->committed(w);
    apfs_container_close(w->c);
    w->c = NULL;
    return rc;
}

static int any_node(const struct model *m, uint32_t kind)
{
    uint32_t tries;

    for (tries = 0; tries < 200; tries++) {
        const int i = (int)rnd(MODEL_NODES);

        if (m->node[i].ino != 0 && m->node[i].links != 0 && (kind == 0 || m->node[i].kind == kind))
            return i;
    }
    return 0;
}

/* The length in UTF-16, whose limit is 255; no name here has a character that takes two. */
static uint32_t units(const char *text)
{
    uint32_t n = 0;

    for (; *text != '\0'; text++)
        n += ((uint8_t)*text & 0xc0u) != 0x80u;
    return n;
}

static uint32_t any_name(uint8_t name[MODEL_NAME_BYTES])
{
    static const char *const shapes[] = {"file%u",
                                         "FILE%u",
                                         "File%u",
                                         "%u",
                                         "caf\xc3\xa9%u",
                                         "cafe\xcc\x81%u",
                                         "\xe6\x97\xa5\xe6\x9c\xac%u",
                                         "a longer name with spaces %u"};
    char text[MODEL_NAME_BYTES];
    uint32_t len;

    snprintf(text, sizeof(text), shapes[rnd(8)], rnd(40));
    len = (uint32_t)strlen(text);
    if (rnd(8) == 0) {
        while (units(text) < 255u) {
            text[len++] = 'x';
            text[len] = '\0';
        }
        if (rnd(4) == 0)
            text[len++] = 'x'; /* one too many */
    }
    memcpy(name, text, len);
    return len;
}

static int is_long(const uint8_t *name, uint32_t len)
{
    char text[MODEL_NAME_BYTES + 1u];

    memcpy(text, name, len);
    text[len] = '\0';
    return units(text) > 255u;
}

/* A name that is there, most often. */
static void pick_name(const struct model *m, int *dir, uint8_t name[MODEL_NAME_BYTES],
                      uint32_t *len)
{
    uint32_t tries;

    for (tries = 0; tries < 400 && rnd(20) != 0; tries++) {
        const struct model_name *n = &m->name[rnd(MODEL_NAMES)];

        if (n->node < 0)
            continue;
        *dir = n->dir;
        *len = n->len;
        memcpy(name, n->name, n->len);
        if (m->folds && rnd(6) == 0 && name[0] == 'f')
            name[0] = 'F';
        return;
    }
    *dir = any_node(m, 4);
    do
        *len = any_name(name);
    while (is_long(name, *len));
}

static uint32_t fill(uint32_t len)
{
    uint32_t i;
    uint64_t v = g_seed;

    for (i = 0; i + 8u <= len; i += 8u) {
        v = v * 0x9e3779b97f4a7c15u + 1u;
        memcpy(g_data + i, &v, 8);
    }
    for (; i < len; i++)
        g_data[i] = (uint8_t)(v >> (i % 8u) * 8u);
    return len;
}

static void removed(struct workload *w, int gone, int keep, uint64_t left)
{
    if (gone < 0) {
        CHECK(left == 0);
        return;
    }
    CHECK(left == 0 || left == w->m->node[gone].ino);
    CHECK(!keep || left != 0);
    if (left != 0)
        w->hidden[w->hidden_n++] = left;
    model_forget(w->m, gone);
}

/* The library may also say that the disk is full. Then nothing has changed. */
static int agreed(struct workload *w, const char *what, int rc, int want)
{
    if (rc == APFS_ERR_NOSPACE) {
        w->full++;
        return 0;
    }
    CHECK(rc == want);
    if (rc != want && failures < 20)
        fprintf(stderr, "%s after %ld: %d, not %d\n", what, w->done, rc, want);
    if (rc != APFS_ERR_OK)
        w->refused++;
    return rc == APFS_ERR_OK && want == APFS_ERR_OK;
}

static void work_make(struct workload *w)
{
    static const uint16_t kinds[] = {0100644, 0100600, 0100755, 0100644, 040755,
                                     040700,  0120755, 010600,  0140600, 0100644};
    struct apfs_new_file file = {.mode = kinds[rnd(10)],
                                 .owner = 500u + rnd(3),
                                 .group = 20u + rnd(3),
                                 .bsd_flags = rnd(8) == 0 ? 0x8000u : 0,
                                 .time = ++w->time};
    char target[1200];
    uint8_t name[MODEL_NAME_BYTES];
    const int dir = rnd(20) == 0 ? any_node(w->m, 0) : any_node(w->m, 4);
    const uint32_t len = any_name(name);
    uint64_t ino = 0;
    int want = APFS_ERR_OK;
    int rc;

    if (file.mode >> 12 == 10u) {
        file.target_len = rnd(5) == 0 ? 1020u + rnd(5) : rnd(80) + 1u;
        memset(target, 'a' + (int)rnd(26), sizeof(target));
        file.target = target;
    }
    /* A name that is there is found in any spelling, also in one that is too long for a new
       name: "e" and an accent are two units where the letter with the accent is one. */
    if (file.target_len > 1023u || (is_long(name, len) && model_find(w->m, dir, name, len) < 0))
        want = APFS_ERR_NAMETOOLONG;
    REPEAT(w, rc, apfs_volume_make(&w->vol, w->m->node[dir].ino, name, len, &file, &ino));
    if (want == APFS_ERR_NAMETOOLONG && w->m->node[dir].kind != 4 && file.target_len <= 1023u)
        want = APFS_ERR_NOTDIR;
    if (rc == APFS_ERR_NOSPACE)
        w->full++;
    else if (want == APFS_ERR_OK)
        agreed(w, "make", rc, model_make(w->m, dir, name, len, &file, ino));
    else
        agreed(w, "make", rc, want);
}

static void work_link(struct workload *w)
{
    const int node = any_node(w->m, rnd(10) == 0 ? 0 : 8);
    const int dir = any_node(w->m, rnd(20) == 0 ? 0 : 4);
    uint8_t name[MODEL_NAME_BYTES];
    uint32_t len;
    int rc;

    do
        len = any_name(name);
    while (is_long(name, len));
    w->time++;
    REPEAT(
        w, rc,
        apfs_volume_link(&w->vol, w->m->node[node].ino, w->m->node[dir].ino, name, len, w->time));
    if (rc == APFS_ERR_NOSPACE)
        w->full++;
    else
        agreed(w, "link", rc, model_link(w->m, node, dir, name, len, w->time));
}

static void work_remove(struct workload *w)
{
    const int keep = rnd(3) == 0;
    uint8_t name[MODEL_NAME_BYTES];
    uint64_t left = 0;
    uint32_t len;
    int directory;
    int gone;
    int dir;
    int at;
    int rc;

    pick_name(w->m, &dir, name, &len);
    at = model_find(w->m, dir, name, len);
    directory = at >= 0 && w->m->node[w->m->name[at].node].kind == 4;
    if (rnd(20) == 0)
        directory = !directory;
    w->time++;
    if (directory)
        REPEAT(w, rc,
               apfs_volume_rmdir(&w->vol, w->m->node[dir].ino, name, len, keep, w->time, &left));
    else
        REPEAT(w, rc,
               apfs_volume_unlink(&w->vol, w->m->node[dir].ino, name, len, keep, w->time, &left));
    CHECK(rc != APFS_ERR_NOSPACE); /* it has to work on a full disk */
    if (agreed(w, "remove", rc, model_remove(w->m, dir, name, len, directory, w->time, &gone)))
        removed(w, gone, keep, left);
}

static void work_rename(struct workload *w)
{
    static const uint32_t flags[] = {
        0, 0, 0, 0, APFS_RENAME_SWAP, APFS_RENAME_SWAP, APFS_RENAME_EXCL, 3};
    const uint32_t flag = flags[rnd(8)];
    const int keep = rnd(3) == 0;
    uint8_t from[MODEL_NAME_BYTES];
    uint8_t to[MODEL_NAME_BYTES];
    uint32_t from_len;
    uint32_t to_len;
    uint64_t left = 0;
    int from_dir;
    int to_dir;
    int gone;
    int rc;

    pick_name(w->m, &from_dir, from, &from_len);
    if (rnd(2) == 0) {
        pick_name(w->m, &to_dir, to, &to_len);
    }
    else {
        to_dir = rnd(2) == 0 ? from_dir : any_node(w->m, 4);
        to_len = any_name(to);
    }
    if (is_long(from, from_len) || is_long(to, to_len))
        return;
    w->time++;
    REPEAT(w, rc,
           apfs_volume_rename(&w->vol, w->m->node[from_dir].ino, from, from_len,
                              w->m->node[to_dir].ino, to, to_len, flag, keep, w->time, &left));
    if (rc == APFS_ERR_NOSPACE) {
        w->full++;
        return;
    }
    if (agreed(
            w, "rename", rc,
            model_rename(w->m, from_dir, from, from_len, to_dir, to, to_len, flag, w->time, &gone)))
        removed(w, gone, keep, left);
}

/* The run of a file at an offset, up to an end. */
static struct apfs_extent run_at(struct workload *w, const struct apfs_file_info *info,
                                 uint64_t offset, uint64_t end)
{
    struct apfs_extent x = {0};

    CHECK(apfs_volume_extent(&w->vol, info->private_id, offset, &x) == APFS_ERR_OK);
    CHECK(offset >= x.offset && offset - x.offset < x.length);
    if (x.paddr != 0)
        x.paddr += (offset - x.offset) / BLOCK;
    x.length -= offset - x.offset;
    x.offset = offset;
    if (x.length > end - offset)
        x.length = end - offset;
    return x;
}

/* What a caller with a cache of its own does before a file grows. */
static void clear_tail(struct workload *w, const struct model_node *n)
{
    struct apfs_file_info info;
    struct apfs_extent x;
    uint8_t block[BLOCK];
    const uint32_t from = (uint32_t)(n->size % BLOCK);

    if (from == 0)
        return;
    CHECK(apfs_volume_stat(&w->vol, n->ino, &info) == APFS_ERR_OK);
    if ((info.bsd_flags & 0x20u) != 0)
        return;
    x = run_at(w, &info, n->size - from, n->size - from + BLOCK);
    if (x.paddr == 0)
        return;
    CHECK(w->device.read_blocks(w->device.dev, x.paddr, 1, block) == 0);
    memset(block + from, 0, BLOCK - from);
    CHECK(w->device.write_blocks(w->device.dev, x.paddr, 1, block) == 0);
    apfs_volume_forget(&w->vol, x.paddr, 1);
}

/* Writes as the kernel does: space is set aside first, blocks come later, and the contents do not
   go through the library. */
static void work_place(struct workload *w)
{
    static uint8_t blocks[DATA_MOST + 2u * BLOCK];
    const int node = any_node(w->m, 8);
    struct model_node *n = &w->m->node[node];
    uint32_t len = rnd(4) == 0 ? rnd(DATA_MOST) + 1u : rnd(9000) + 1u;
    uint64_t offset = rnd(3) == 0 ? n->size : rnd(3) == 0 ? rnd(1u << 20) : rnd(20000);
    struct apfs_file_info info;
    struct apfs_extent x;
    uint64_t holes = 0;
    uint64_t first;
    uint64_t end;
    uint64_t at;
    int rc = APFS_ERR_OK;

    if (n->kind != 8)
        return;
    if (w->aligned) {
        len = len / BLOCK * BLOCK + (len < BLOCK ? BLOCK : 0);
        offset = n->size + (rnd(3) == 0 ? rnd(20) * BLOCK : 0);
    }
    CHECK(apfs_volume_stat(&w->vol, n->ino, &info) == APFS_ERR_OK);
    if ((info.bsd_flags & 0x20u) != 0)
        return;
    w->time++;
    if (offset > n->size) {
        /* Holes are not in info.allocated, so only the extents tell of blocks behind the end. */
        first = (n->size + BLOCK - 1u) / BLOCK * BLOCK;
        clear_tail(w, n);
        if (run_at(w, &info, first, first + BLOCK).paddr != 0) {
            REPEAT(w, rc, apfs_volume_truncate(&w->vol, n->ino, offset, w->time));
            if (!agreed(w, "truncate to write", rc, APFS_ERR_OK))
                return;
            model_resize(w->m, node, offset);
            n->mod_time = n->change_time = w->time;
        }
    }
    first = offset / BLOCK * BLOCK;
    end = (offset + len + BLOCK - 1u) / BLOCK * BLOCK;
    for (at = first; at < end; at += x.length) {
        x = run_at(w, &info, at, end);
        holes += x.paddr == 0 ? x.length / BLOCK : 0;
    }
    rc = apfs_volume_reserve(&w->vol, holes);
    if (!agreed(w, "reserve", rc, APFS_ERR_OK))
        return;
    fill(len);
    if (offset + len > n->size)
        model_resize(w->m, node, offset + len);
    memcpy(n->data + offset, g_data, len);
    memset(blocks, 0, (size_t)(end - first));
    memcpy(blocks, n->data + first, (size_t)((end < n->size ? end : n->size) - first));
    for (at = first; rc == APFS_ERR_OK && at < end; at += x.length) {
        int reserved;
        int fresh;

        x = run_at(w, &info, at, end);
        reserved = x.paddr == 0;
        REPEAT(w, rc,
               apfs_volume_allocate(&w->vol, n->ino, at, x.length, offset + len, reserved, &x,
                                    &fresh));
        CHECK(rc == APFS_ERR_OK && x.offset == at && (fresh || !reserved));
        if (rc != APFS_ERR_OK)
            break;
        CHECK(w->device.write_blocks(w->device.dev, x.paddr, (uint32_t)(x.length / BLOCK),
                                     blocks + (at - first)) == 0);
        apfs_volume_forget(&w->vol, x.paddr, x.length / BLOCK);
    }
    {
        const struct apfs_file_change change = {.set = APFS_SET_MOD_TIME | APFS_SET_CHANGE_TIME |
                                                       APFS_SET_WRITTEN,
                                                .mod_time = w->time,
                                                .change_time = w->time};

        REPEAT(w, rc, apfs_volume_setattr(&w->vol, n->ino, &change));
        CHECK(rc == APFS_ERR_OK);
    }
    n->mod_time = n->change_time = w->time;
}

static void work_write(struct workload *w)
{
    const int node = any_node(w->m, 8);
    struct model_node *n = &w->m->node[node];
    uint32_t len = rnd(4) == 0 ? rnd(DATA_MOST) + 1u : rnd(9000) + 1u;
    uint64_t offset = rnd(3) == 0 ? n->size : rnd(3) == 0 ? rnd(1u << 20) : rnd(20000);
    const uint64_t time = ++w->time;
    const uint64_t old = n->size;
    size_t all = 0;
    int rc;

    if (n->kind != 8)
        return;
    if (w->aligned) {
        len = (len + BLOCK - 1u) / BLOCK * BLOCK;
        offset = n->size + (rnd(3) == 0 ? rnd(20) * BLOCK : 0);
    }
    if (len > DATA_MOST)
        len = DATA_MOST;
    fill(len);
    if (w->tails && offset > n->size)
        clear_tail(w, n);
    for (;;) {
        size_t done = 0;

        rc = apfs_volume_write(&w->vol, n->ino, offset + all, g_data + all, len - all, time, &done);
        all += done;
        if (rc != APFS_ERR_AGAIN)
            break;
        w->again++;
        rc = commit(w);
        if (rc != APFS_ERR_OK)
            break;
    }
    CHECK(rc == APFS_ERR_OK || rc == APFS_ERR_NOSPACE);
    if (rc != APFS_ERR_OK && rc != APFS_ERR_NOSPACE && failures < 20)
        fprintf(stderr, "write after %ld: %d\n", w->done, rc);
    w->full += rc == APFS_ERR_NOSPACE;
    if (rc == APFS_ERR_OK || all != 0) {
        CHECK(rc != APFS_ERR_OK || all == len);
        if (offset + all > n->size)
            model_resize(w->m, node, offset + all);
        memcpy(n->data + offset, g_data, all);
        n->mod_time = n->change_time = time;
    }
    else {
        /* It may have grown up to the offset. */
        struct apfs_file_info info;

        CHECK(apfs_volume_stat(&w->vol, n->ino, &info) == APFS_ERR_OK);
        CHECK(info.size == old || info.size == offset);
        if (info.size != n->size)
            model_resize(w->m, node, info.size);
        n->mod_time = info.mod_time;
        n->change_time = info.change_time;
    }
}

static void work_truncate(struct workload *w)
{
    const int node = any_node(w->m, 8);
    struct model_node *n = &w->m->node[node];
    uint64_t size = rnd(3) == 0 ? 0 : rnd(3) == 0 ? rnd((uint32_t)n->size + 1u) : rnd(1u << 20);
    int rc;

    if (n->kind != 8)
        return;
    if (w->aligned)
        size = size / BLOCK * BLOCK;
    w->time++;
    if (w->tails && size > n->size)
        clear_tail(w, n);
    REPEAT(w, rc, apfs_volume_truncate(&w->vol, n->ino, size, w->time));
    CHECK(rc != APFS_ERR_NOSPACE || size > n->size);
    if (agreed(w, "truncate", rc, APFS_ERR_OK)) {
        model_resize(w->m, node, size);
        n->mod_time = n->change_time = w->time;
    }
}

static void work_punch(struct workload *w)
{
    const int node = any_node(w->m, 8);
    struct model_node *n = &w->m->node[node];
    const uint64_t offset = rnd((uint32_t)(n->size / BLOCK) + 2u) * (uint64_t)BLOCK;
    const uint64_t len = rnd(40) * (uint64_t)BLOCK;
    int rc;

    if (n->kind != 8)
        return;
    REPEAT(w, rc, apfs_volume_punch(&w->vol, n->ino, offset, len));
    if (agreed(w, "punch", rc, APFS_ERR_OK) && offset < n->size)
        memset(n->data + offset, 0, (size_t)(offset + len < n->size ? len : n->size - offset));
}

static void work_preallocate(struct workload *w)
{
    const int node = any_node(w->m, 8);
    int rc;

    if (w->m->node[node].kind != 8)
        return;
    REPEAT(w, rc,
           apfs_volume_preallocate(&w->vol, w->m->node[node].ino, rnd(100000) + 1u, rnd(2) == 0));
    agreed(w, "preallocate", rc, APFS_ERR_OK);
}

static void work_setattr(struct workload *w)
{
    const int node = any_node(w->m, 0);
    struct model_node *n = &w->m->node[node];
    struct apfs_file_change c = {.set = rnd(0x100),
                                 .mode = (uint16_t)rnd(07777),
                                 .owner = rnd(1000),
                                 .group = rnd(1000),
                                 .bsd_flags = rnd(4) * 0x8000u,
                                 .create_time = rnd(1u << 30),
                                 .mod_time = rnd(1u << 30),
                                 .change_time = ++w->time,
                                 .access_time = rnd(1u << 30)};
    int rc;

    if (w->open_modes)
        c.mode |= 0755;
    if (rnd(4) == 0) {
        c.set |= APFS_SET_FLAGS;
        c.bsd_flags |= 0x20u; /* UF_COMPRESSED, on what is not: it is not set (probes I.4) */
    }
    REPEAT(w, rc, apfs_volume_setattr(&w->vol, n->ino, &c));
    CHECK(rc != APFS_ERR_NOSPACE);
    if (!agreed(w, "setattr", rc, APFS_ERR_OK))
        return;
    if ((c.set & APFS_SET_MODE) != 0)
        n->mode = (uint16_t)((n->mode & 0170000) | c.mode);
    if ((c.set & APFS_SET_OWNER) != 0)
        n->owner = c.owner;
    if ((c.set & APFS_SET_GROUP) != 0)
        n->group = c.group;
    if ((c.set & APFS_SET_FLAGS) != 0)
        model_set_flags(w->m, node, c.bsd_flags & ~0x20u);
    if ((c.set & APFS_SET_CREATE_TIME) != 0)
        n->create_time = c.create_time;
    if ((c.set & APFS_SET_MOD_TIME) != 0)
        n->mod_time = c.mod_time;
    if ((c.set & APFS_SET_CHANGE_TIME) != 0)
        n->change_time = c.change_time;
    if ((c.set & APFS_SET_ACCESS_TIME) != 0)
        n->access_time = c.access_time;
}

static void work_xattr(struct workload *w)
{
    static const uint32_t most[MODEL_ATTRIBUTES] = {200, 3900, 60000, 5000, 33, 20000};
    const int node = any_node(w->m, 0);
    const uint32_t which = rnd(MODEL_ATTRIBUTES);
    const char *name = model_attribute_names[which];
    const uint32_t flags = rnd(4) < 2 ? 0 : rnd(2) + 1u;
    const uint32_t len = which == 4 && rnd(8) != 0 ? 32 : rnd(most[which]);
    int rc;

    w->time++;
    if (rnd(3) == 0) {
        REPEAT(w, rc,
               apfs_volume_removexattr(&w->vol, w->m->node[node].ino, name, strlen(name), w->time));
        CHECK(rc != APFS_ERR_NOSPACE);
        agreed(w, "removexattr", rc, model_set_attribute(w->m, node, which, NULL, 0, 0, w->time));
        return;
    }
    fill(len);
    if (which == 4 && len == 32 && rnd(3) == 0) {
        memset(g_data, 0, len); /* only that nobody is to see it */
        g_data[8] = 0x40;
    }
    REPEAT(w, rc,
           apfs_volume_setxattr(&w->vol, w->m->node[node].ino, name, strlen(name), g_data, len,
                                flags, w->time));
    if (rc == APFS_ERR_NOSPACE)
        w->full++;
    else
        agreed(w, "setxattr", rc,
               model_set_attribute(w->m, node, which, g_data, len, flags, w->time));
}

/* One part of the resource fork, in the fork or at its end. */
static int fork_part(struct workload *w, struct model_node *n, uint32_t offset, const uint8_t *data,
                     uint32_t len)
{
    struct model_attribute *a = &n->attribute[5];
    const uint32_t old = a->exists ? a->len : 0;
    int rc;

    REPEAT(w, rc, apfs_volume_write_fork(&w->vol, n->ino, offset, data, len, w->time));
    if (!agreed(w, "fork", rc, APFS_ERR_OK))
        return 0;
    if (offset + len > old) {
        a->value = realloc(a->value, offset + len + 1u);
        if (a->value == NULL)
            exit(2);
        a->len = offset + len;
    }
    a->exists = 1;
    memcpy(a->value + offset, data, len);
    n->change_time = w->time;
    return 1;
}

/* Writes into the resource fork, as through ..namedfork/rsrc. A fork has no holes, and the
 * library takes a part only where the fork is or ends: what lies before a part further on is
 * written as zeros first, as the file system does it. */
static void work_fork(struct workload *w)
{
    static const uint8_t zeros[BLOCK];
    const int node = any_node(w->m, 8);
    struct model_node *n = &w->m->node[node];
    const uint32_t old = n->attribute[5].exists ? n->attribute[5].len : 0;
    const uint32_t offset = rnd(3) != 0 ? old : rnd(30000);
    const uint32_t len = rnd(10000) + 1u;
    uint32_t at;

    if (n->kind != 8 || w->aligned || offset + len > DATA_MOST)
        return;
    w->time++;
    for (at = old; at < offset;) {
        const uint32_t part = offset - at < sizeof(zeros) ? offset - at : (uint32_t)sizeof(zeros);

        if (!fork_part(w, n, at, zeros, part))
            return;
        at += part;
    }
    fill(len);
    (void)fork_part(w, n, offset, g_data, len);
}

static void work_reap(struct workload *w)
{
    int rc;

    if (w->hidden_n == 0)
        return;
    REPEAT(w, rc, apfs_volume_reap(&w->vol, w->hidden[w->hidden_n - 1u]));
    CHECK(rc == APFS_ERR_OK);
    w->hidden_n--;
}

static void work(struct workload *w)
{
    static void (*const all[])(struct workload *) = {
        work_make,     work_make,  work_make,        work_link,    work_remove, work_remove,
        work_rename,   work_write, work_write,       work_write,   work_write,  work_truncate,
        work_truncate, work_punch, work_preallocate, work_setattr, work_xattr,  work_xattr,
        work_fork,     work_reap,  work_place,       work_place,   work_place};
    uint32_t which = rnd(23);

    if (w->m->names > 300u || w->hidden_n > 100u) /* it does not grow for ever */
        which = rnd(2) == 0 ? 4 : 19;
    all[which](w);
    w->done++;
}

#endif
