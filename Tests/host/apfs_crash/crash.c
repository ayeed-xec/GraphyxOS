/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */
/*
 * Power cuts (Docs/design/apfs/test-plan.md, section 3). A disk in memory logs every write and
 * every barrier of a workload. Then the disk is put together as a power cut can leave it: all that
 * was written before the last barrier, and of what came after it any part, in sectors of 512
 * bytes, where a sector that was being written can hold anything.
 *
 * On each such disk inspect.c has to find a whole checkpoint: the last one whose commit returned,
 * or, when its superblock was on the way, the next. The library has to open the same one, with
 * nothing to pass over, and go on writing.
 *
 *   crash cuts <image> <file> [transactions]    every write lost, kept and torn, and random parts
 *   crash storm <image> <file> [cuts]           cut, open, change, cut again
 *   crash images <image> <file> <prefix>        writes some of the disks out, for Apple's tools
 *   crash compare <file> <expected>             the attributes of a mounted file (macOS)
 *
 * CRASH_SEED in the environment is a number that gives another workload and other cuts.
 */

#include "../apfs_core/volume_edit.h"
#include "check.h"
#include "inspect.h"

#include <stdlib.h>
#ifdef __APPLE__
#include <sys/xattr.h>
#endif

#define SECTORS 8u
#define SECTOR (BLOCK / SECTORS)
#define WHOLE 0xffu
#define OBJECTS 128u
#define OBJECT_BLOCKS 48u
#define EACH 64u /* writes of one epoch that are lost, kept and torn one by one */
#define MAX_COMMITS 256u
#define VERSIONS 5u

static int failures;
static long checks;
static uint64_t g_seed = 0x9e3779b97f4a7c15u;

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        checks++;                                                                                  \
        if (!(cond)) {                                                                             \
            failures++;                                                                            \
            if (failures < 20)                                                                     \
                fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);                    \
        }                                                                                          \
    } while (0)

static uint32_t rnd(uint32_t below)
{
    g_seed ^= g_seed << 13;
    g_seed ^= g_seed >> 7;
    g_seed ^= g_seed << 17;
    return (uint32_t)((g_seed >> 32) % below);
}

/* ---- the disk ---- */

struct write {
    uint64_t paddr;
    uint64_t epoch; /* barriers before it */
    uint8_t data[BLOCK];
};

struct disk {
    uint8_t *image;
    uint64_t blocks;
    struct write *log; /* NULL: not logging */
    size_t n;
    size_t cap;
    uint64_t epoch;
    uint64_t early;   /* blocks written before the first barrier */
    int fail;         /* the write or barrier that fails, counted from 1; 0: none */
    int fail_barrier; /* the same, but only barriers count */
};

static int disk_read(void *dev, uint64_t paddr, uint32_t count, void *buf)
{
    const struct disk *d = dev;

    if (paddr > d->blocks || count > d->blocks - paddr)
        return 1;
    memcpy(buf, d->image + paddr * BLOCK, (size_t)count * BLOCK);
    return 0;
}

static int disk_write(void *dev, uint64_t paddr, uint32_t count, const void *buf)
{
    struct disk *d = dev;
    uint32_t i;

    if (paddr > d->blocks || count > d->blocks - paddr || (d->fail > 0 && --d->fail == 0))
        return 1;
    memcpy(d->image + paddr * BLOCK, buf, (size_t)count * BLOCK);
    if (d->epoch == 0)
        d->early += count;
    for (i = 0; i < count && d->log != NULL; i++) {
        if (d->n == d->cap) {
            d->cap *= 2;
            d->log = realloc(d->log, d->cap * sizeof(*d->log));
            if (d->log == NULL)
                exit(2);
        }
        d->log[d->n].paddr = paddr + i;
        d->log[d->n].epoch = d->epoch;
        memcpy(d->log[d->n].data, (const uint8_t *)buf + (size_t)i * BLOCK, BLOCK);
        d->n++;
    }
    return 0;
}

static int disk_barrier(void *dev)
{
    struct disk *d = dev;

    if ((d->fail > 0 && --d->fail == 0) || (d->fail_barrier > 0 && --d->fail_barrier == 0))
        return 1;
    d->epoch++;
    return 0;
}

static void log_start(struct disk *d)
{
    if (d->log == NULL) {
        d->cap = 256;
        d->log = malloc(d->cap * sizeof(*d->log));
        if (d->log == NULL)
            exit(2);
    }
    d->n = 0;
    d->epoch = 0;
    d->early = 0;
}

static void *heap_alloc(size_t n)
{
    void *p = malloc(n);

    if (p != NULL)
        memset(p, 0xa5, n);
    return p;
}

static void heap_free(void *p, size_t n)
{
    (void)n;
    free(p);
}

static struct apfs_host host_on(struct disk *d)
{
    struct apfs_host h;

    memset(&h, 0, sizeof(h));
    h.dev = d;
    h.block_size = BLOCK;
    h.read_blocks = disk_read;
    h.write_blocks = disk_write;
    h.barrier = disk_barrier;
    h.alloc = heap_alloc;
    h.free = heap_free;
    return h;
}

static struct disk disk_load(const char *path)
{
    struct disk d;
    FILE *f = fopen(path, "rb");
    off_t size;

    memset(&d, 0, sizeof(d));
    if (f == NULL || fseeko(f, 0, SEEK_END) != 0 || (size = ftello(f)) < (off_t)BLOCK) {
        perror(path);
        exit(2);
    }
    rewind(f);
    d.blocks = (uint64_t)size / BLOCK;
    d.image = malloc((size_t)size);
    if (d.image == NULL || fread(d.image, 1, (size_t)size, f) != (size_t)size)
        exit(2);
    fclose(f);
    return d;
}

static struct disk disk_copy(const struct disk *from)
{
    struct disk d;

    memset(&d, 0, sizeof(d));
    d.blocks = from->blocks;
    d.image = malloc((size_t)d.blocks * BLOCK);
    if (d.image == NULL)
        exit(2);
    memcpy(d.image, from->image, (size_t)d.blocks * BLOCK);
    return d;
}

static void disk_free(struct disk *d)
{
    free(d->image);
    free(d->log);
    memset(d, 0, sizeof(*d));
}

/* Zeros become holes. */
static void disk_save(const struct disk *d, const char *path)
{
    static const uint8_t zeros[BLOCK];
    FILE *f = fopen(path, "wbx");
    uint64_t i;

    if (f == NULL) {
        perror(path);
        exit(2);
    }
    for (i = 0; i < d->blocks; i++) {
        const uint8_t *b = d->image + i * BLOCK;

        if (memcmp(b, zeros, BLOCK) == 0 && i + 1u < d->blocks)
            continue;
        if (fseeko(f, (off_t)(i * BLOCK), SEEK_SET) != 0 || fwrite(b, BLOCK, 1, f) != 1)
            exit(2);
    }
    if (fclose(f) != 0)
        exit(2);
}

/* ---- the workload, and what the container should hold after it ---- */

struct object {
    uint64_t oid; /* 0: none */
    uint32_t blocks;
};

struct model {
    uint8_t version[ATTRIBUTES]; /* 0: not there, else one more than that of the value */
    struct object o[OBJECTS];
};

struct target {
    uint64_t volume;
    uint64_t file;
    int objects; /* also change objects of the container, which Apple's tools would refuse */
};

static int change_objects(struct apfs_txn *t, struct model *m, uint32_t n)
{
    static uint8_t buf[OBJECT_BLOCKS * BLOCK];
    int rc = APFS_ERR_OK;

    while (n-- > 0 && rc == APFS_ERR_OK) {
        struct object *o = &m->o[rnd(OBJECTS)];
        uint32_t i;

        if (o->oid != 0 && rnd(5) < 2) {
            rc = apfs_txn_delete_object(t, o->oid);
            o->oid = 0;
            continue;
        }
        if (o->oid == 0)
            rc = apfs_txn_new_oid(t, &o->oid);
        o->blocks = rnd(4) == 0 ? rnd(OBJECT_BLOCKS) + 1u : rnd(3) + 1u;
        for (i = 0; i < o->blocks * BLOCK / 8u; i++)
            apfs_put_le64(buf + 8u * i, g_seed + i);
        if (rc == APFS_ERR_OK)
            rc = apfs_txn_set_object(t, o->oid, o->blocks * BLOCK, buf, NULL);
    }
    return rc;
}

static int change_volume(struct apfs_host *host, struct apfs_writer *w, struct apfs_txn *t,
                         const struct target *at, struct model *m, uint32_t n)
{
    struct apfs_txn_virtual store;
    struct volume v;
    uint64_t nodes;
    /* The number of attributes goes up and down, so that nodes split and merge. */
    const uint32_t add = rnd(3) == 0 ? 1u : 3u;
    int rc;

    memset(&v, 0, sizeof(v));
    v.oid = at->volume;
    rc = open_volume(host, w, &store, t, &v);
    nodes = v.tree.node_count + v.omap.tree.node_count;
    while (n-- > 0 && rc == APFS_ERR_OK) {
        const uint32_t i = rnd(ATTRIBUTES);

        if (m->version[i] != 0 && rnd(4) >= add) {
            rc = remove_attribute(&v, &store, at->file, i);
            m->version[i] = 0;
        }
        else {
            m->version[i] = (uint8_t)(rnd(VERSIONS) + 1u);
            rc = set_attribute(&v, &store, at->file, i, m->version[i] - 1u,
                               APFS_BTREE_INSERT_REPLACE);
        }
    }
    if (rc == APFS_ERR_OK)
        rc = close_volume(t, &v, nodes);
    return rc;
}

/* One commit, with the odd transaction before it that is taken back; what that one wrote is on its
   way to the disk all the same. A full container is not a failure: then something goes. */
/* The commit reports result: a barrier can be set to fail in it. */
static void commit_changes(struct apfs_host *host, struct apfs_writer *w, const struct target *at,
                           struct model *m, uint32_t *full, int result)
{
    uint32_t tries;

    for (tries = 0; tries < 64; tries++) {
        struct model next = *m;
        struct apfs_txn *t = NULL;
        int rc = apfs_txn_begin(w, &t);

        CHECK(rc == APFS_ERR_OK);
        if (rc != APFS_ERR_OK)
            return;
        if (tries > 0) {
            const uint32_t gone = rnd(OBJECTS);

            if (next.o[gone].oid != 0)
                rc = apfs_txn_delete_object(t, next.o[gone].oid);
            next.o[gone].oid = 0;
        }
        else {
            const uint32_t kind = rnd(8);

            /* One in eight is empty: a checkpoint with nothing new in it. */
            if (kind != 0)
                rc = change_volume(host, w, t, at, &next, kind == 1 ? 120u : rnd(12) + 1u);
            if (rc == APFS_ERR_OK && at->objects && kind > 2)
                rc = change_objects(t, &next, rnd(8) + 1u);
        }
        if (rc == APFS_ERR_OK && rnd(6) != 0) {
            rc = apfs_txn_commit(t);
            CHECK(rc == result);
            *m = next;
            return;
        }
        apfs_txn_abort(t);
        CHECK(rc == APFS_ERR_OK || rc == APFS_ERR_NOSPACE);
        if (rc == APFS_ERR_NOSPACE)
            ++*full;
        else
            tries--;
    }
    CHECK(tries < 64);
}

/* ---- judging a disk ---- */

struct history {
    uint64_t first; /* xid of digest[0] and model[0] */
    uint32_t n;
    uint64_t digest[MAX_COMMITS + 1u];
    struct model model[MAX_COMMITS + 1u];
};

static struct history g_history;
static struct inspector *g_inspector;
static char g_place[96]; /* which disk is judged, for a failure */

static void record(struct history *h, const struct disk *d, const struct model *m)
{
    struct inspection seen;

    const int sound = inspect(g_inspector, d->image, &seen);

    CHECK(sound);
    if (!sound)
        fprintf(stderr, "%s, no cut: %s\n", g_place, seen.problem);
    if (h->n == 0)
        h->first = seen.xid;
    CHECK(h->n <= MAX_COMMITS && seen.xid == h->first + h->n);
    if (h->n > MAX_COMMITS)
        exit(2);
    h->digest[h->n] = seen.digest;
    h->model[h->n] = *m;
    h->n++;
}

/* The volume through the library's reader. */
static int holds(struct apfs_host *host, const struct apfs_nx *nx, const struct target *at,
                 const struct model *m)
{
    struct apfs_volume vol;
    uint32_t i;
    int ok = 1;

    memset(&vol, 0, sizeof(vol));
    if (apfs_volume_open(host, nx, at->volume, &vol) != APFS_ERR_OK)
        return 0;
    for (i = 0; i < ATTRIBUTES && ok; i++) {
        uint8_t want[1024];
        uint8_t got[1024];
        char name[64];
        const uint32_t n = attribute_name(i, name);
        size_t len = 0;
        const int rc = apfs_volume_getxattr(&vol, at->file, name, n, got, sizeof(got), &len);

        if (m->version[i] == 0)
            ok = rc == APFS_ERR_NOTFOUND;
        else
            ok = rc == APFS_ERR_OK && len == attribute_value(i, m->version[i] - 1u, want) &&
                 memcmp(got, want, len) == 0;
    }
    apfs_volume_close(&vol);
    return ok;
}

/* fsck_apfs says the same of it: this checkpoint, and nothing wrong. */
static void check_print(void *arg, const struct apfs_check_message *m)
{
    (void)arg;
    if (m->line == APFS_CHECK_ERROR)
        fprintf(stderr, "%s: %s\n", g_place, m->text);
}

static int passes_fsck(struct disk *d, uint64_t xid)
{
    const struct apfs_check_options options = {
        .device = "disk", .volumes = "rdisks", .bytes = d->blocks * BLOCK, .print = check_print};
    struct apfs_check_result result;
    struct apfs_host host = host_on(d);

    return apfs_check(&host, &options, &result) == APFS_CHECK_CLEAN && result.xid == xid &&
           result.errors + result.repairs == 0;
}

/* The disk holds checkpoint safe, or the next one when that can be complete. Returns the xid. */
static uint64_t judge(struct disk *d, const struct target *at, const struct history *h,
                      uint64_t safe, int next, int thorough)
{
    struct apfs_host host = host_on(d);
    struct apfs_writer *w = NULL;
    struct inspection seen;
    struct apfs_nx nx;
    const int before = failures;
    const int sound = inspect(g_inspector, d->image, &seen);

    CHECK(sound);
    if (!sound) {
        fprintf(stderr, "%s: %s\n", g_place, seen.problem);
        return 0;
    }
    CHECK(seen.xid == safe || (next && seen.xid == safe + 1u));
    if (seen.xid < h->first || seen.xid - h->first >= h->n)
        return 0;
    CHECK(seen.digest == h->digest[seen.xid - h->first]);
    memset(&nx, 0, sizeof(nx));
    CHECK(apfs_nx_open(&host, &nx) == APFS_ERR_OK && nx.xid == seen.xid && nx.fallbacks == 0);
    if (thorough) {
        CHECK(holds(&host, &nx, at, &h->model[seen.xid - h->first]));
        CHECK(apfs_writer_open(&host, &w) == APFS_ERR_OK);
        if (w != NULL)
            CHECK(apfs_spaceman_check(apfs_writer_spaceman(w)) == APFS_ERR_OK);
        apfs_writer_close(w);
        CHECK(passes_fsck(d, seen.xid));
    }
    if (failures != before)
        fprintf(stderr, "%s: failed\n", g_place);
    return seen.xid;
}

/* ---- cuts ---- */

/* The checkpoint that is safe when the power goes in an epoch of a workload, and whether the
   next one can be there: its superblock is written in the even epochs after the first. */
static uint64_t safe_at(const struct history *h, uint64_t epoch)
{
    return h->first + (epoch == 0 ? 0 : (epoch - 1u) / 2u);
}

static int next_at(uint64_t epoch)
{
    return epoch != 0 && epoch % 2u == 0;
}

enum loss { LOST = 0, JUNK = 1 }; /* what the sectors that did not make it hold */

/* Writes the sectors of the mask, and perhaps junk in one of the others. */
static void apply(struct disk *d, const struct write *e, uint32_t mask, enum loss loss)
{
    uint8_t *b = d->image + e->paddr * BLOCK;
    uint32_t i;

    for (i = 0; i < SECTORS; i++) {
        if ((mask >> i & 1u) != 0)
            memcpy(b + i * SECTOR, e->data + i * SECTOR, SECTOR);
        else if (loss == JUNK) {
            uint32_t k;

            for (k = 0; k < SECTOR; k++)
                b[i * SECTOR + k] = (uint8_t)rnd(256);
            loss = LOST;
        }
    }
}

/* The writes of one epoch, and the disk before them. */
struct epoch {
    const struct write *w;
    uint32_t n;
    const struct disk *before;
    struct disk *cut; /* like before, but while a cut is judged */
    uint8_t *mask;
    uint64_t number;
    long cuts;
    long advanced; /* cuts that held the new checkpoint */
};

static void cut_here(struct epoch *e, const struct target *at, const struct history *h,
                     enum loss loss, const char *kind, uint32_t which)
{
    const uint64_t safe = safe_at(h, e->number);
    uint32_t i;

    snprintf(g_place, sizeof(g_place), "cut after barrier %llu, %s %u",
             (unsigned long long)e->number, kind, which);
    for (i = 0; i < e->n; i++) {
        if (e->mask[i] != 0 || loss == JUNK)
            apply(e->cut, &e->w[i], e->mask[i], e->mask[i] == 0 ? LOST : loss);
    }
    if (judge(e->cut, at, h, safe, next_at(e->number), e->cuts % 16 == 0) == safe + 1u)
        e->advanced++;
    e->cuts++;
    for (i = 0; i < e->n; i++)
        memcpy(e->cut->image + e->w[i].paddr * BLOCK, e->before->image + e->w[i].paddr * BLOCK,
               BLOCK);
}

static void set_masks(struct epoch *e, uint32_t mask)
{
    memset(e->mask, (int)mask, e->n);
}

static void cut_everywhere(struct epoch *e, const struct target *at, const struct history *h,
                           uint32_t random)
{
    uint32_t i;
    uint32_t j;
    uint32_t k;

    set_masks(e, 0);
    cut_here(e, at, h, LOST, "nothing", 0);
    set_masks(e, WHOLE);
    cut_here(e, at, h, LOST, "everything", 0);
    if (e->n == 1) {
        /* The superblock: every way to tear it. */
        for (i = 1; i < WHOLE; i++) {
            e->mask[0] = (uint8_t)i;
            cut_here(e, at, h, LOST, "sectors", i);
            cut_here(e, at, h, JUNK, "sectors and junk", i);
        }
        return;
    }
    for (j = 0; j < e->n && j < EACH && failures < 20; j++) {
        i = e->n <= EACH ? j : rnd(e->n);
        set_masks(e, 0);
        e->mask[i] = WHOLE;
        cut_here(e, at, h, LOST, "only write", i);
        for (k = 0; k < i; k++)
            e->mask[k] = WHOLE;
        cut_here(e, at, h, LOST, "up to write", i);
        set_masks(e, WHOLE);
        e->mask[i] = 0;
        cut_here(e, at, h, LOST, "all but write", i);
        e->mask[i] = (uint8_t)(rnd(WHOLE - 1u) + 1u);
        cut_here(e, at, h, rnd(2) ? JUNK : LOST, "torn write", i);
    }
    for (i = 0; i < random && failures < 20; i++) {
        const uint32_t share = rnd(17);

        for (k = 0; k < e->n; k++) {
            e->mask[k] = rnd(16) < share ? WHOLE : 0;
            if (rnd(8) == 0)
                e->mask[k] = (uint8_t)rnd(256);
        }
        cut_here(e, at, h, rnd(2) ? JUNK : LOST, "random part", i);
    }
}

struct control {
    long disks;
    long noticed;
    long opened;
};

/* What a disk that does not keep to barriers does: the superblock is there, and one of the blocks
   that it needs never came. The inspection has to notice, or it would prove nothing above. */
static void ignore_barrier(struct epoch *e, const struct write *superblock, const struct history *h,
                           struct control *c)
{
    struct apfs_host host = host_on(e->cut);
    struct inspection seen;
    struct apfs_nx nx;
    uint32_t i;
    uint32_t k;

    for (i = 0; i < e->n; i++) {
        for (k = 0; k < i && e->w[k].paddr != e->w[i].paddr;)
            k++;
        if (k < i)
            continue; /* a block that had its turn */
        for (k = 0; k < e->n; k++) {
            if (e->w[k].paddr != e->w[i].paddr)
                apply(e->cut, &e->w[k], WHOLE, LOST);
        }
        apply(e->cut, superblock, WHOLE, LOST);
        c->disks++;
        /* Nothing refers to a block of an aborted transaction, or to one freed again. */
        if (!inspect(g_inspector, e->cut->image, &seen) ||
            seen.digest != h->digest[seen.xid - h->first]) {
            c->noticed++;
            memset(&nx, 0, sizeof(nx));
            if (apfs_nx_open(&host, &nx) == APFS_ERR_OK && nx.fallbacks == 0)
                c->opened++;
        }
        for (k = 0; k < e->n; k++)
            memcpy(e->cut->image + e->w[k].paddr * BLOCK, e->before->image + e->w[k].paddr * BLOCK,
                   BLOCK);
        memcpy(e->cut->image + superblock->paddr * BLOCK,
               e->before->image + superblock->paddr * BLOCK, BLOCK);
    }
}

static void find_target(const struct disk *base, const char *name, struct target *at)
{
    struct disk d = *base;
    struct apfs_host h = host_on(&d);

    at->file = find_file(&h, name, &at->volume);
    if (at->file == 0) {
        fprintf(stderr, "crash: no file %s\n", name);
        exit(2);
    }
}

/* The first transaction after an open has a barrier before it, and may clear superblocks that are
   newer than the checkpoint first: returns how many. Then each commit has two barriers. */
static uint64_t run_workload(struct disk *d, const struct target *at, struct history *h,
                             struct model *m, uint32_t transactions, uint32_t *full)
{
    const uint64_t start = d->epoch;
    struct apfs_host host = host_on(d);
    struct apfs_writer *w = NULL;
    uint32_t i;

    snprintf(g_place, sizeof(g_place), "workload");
    CHECK(apfs_writer_open(&host, &w) == APFS_ERR_OK);
    for (i = 0; i < transactions && w != NULL && failures == 0; i++) {
        commit_changes(&host, w, at, m, full, APFS_ERR_OK);
        CHECK(d->epoch == start + 1u + 2u * (i + 1u));
        record(h, d, m);
    }
    apfs_writer_close(w);
    return d->early;
}

static void test_cuts(const struct disk *base, const struct target *at, uint32_t transactions)
{
    struct disk d = disk_copy(base);
    struct disk before = disk_copy(base);
    struct disk cut = disk_copy(base);
    struct model m;
    struct epoch e = {.before = &before, .cut = &cut};
    uint32_t full = 0;
    struct control control = {0};
    size_t from = 0;

    memset(&m, 0, sizeof(m));
    g_history.n = 0;
    record(&g_history, &d, &m);
    log_start(&d);
    CHECK(run_workload(&d, at, &g_history, &m, transactions, &full) == 0);
    e.mask = malloc(d.n);
    if (e.mask == NULL)
        exit(2);
    for (e.number = 1; e.number < d.epoch && failures < 20; e.number++) {
        uint32_t i;

        e.w = d.log + from;
        for (e.n = 0; from + e.n < d.n && e.w[e.n].epoch == e.number;)
            e.n++;
        CHECK(e.n > 0 && (!next_at(e.number) || e.n == 1));
        cut_everywhere(&e, at, &g_history, 40);
        if (!next_at(e.number))
            ignore_barrier(&e, e.w + e.n, &g_history, &control);
        for (i = 0; i < e.n; i++) {
            apply(&before, &e.w[i], WHOLE, LOST);
            apply(&cut, &e.w[i], WHOLE, LOST);
        }
        from += e.n;
    }
    CHECK(from == d.n && memcmp(before.image, d.image, (size_t)d.blocks * BLOCK) == 0);
    /* Each superblock arrives whole once; torn, it counts only where the lost sectors are the
       same as those that were there. */
    CHECK(e.advanced >= (long)transactions);
    /* The rest of the lost blocks were of an aborted transaction, or freed again. */
    CHECK(control.noticed > control.disks / 4);
    printf("crash cuts: %u transactions, %u times full, %zu writes, %ld cuts: "
           "%ld checks passed, %d failed\n",
           transactions, full, d.n, e.cuts, checks - failures, failures);
    printf(
        "crash cuts: a disk that ignores barriers broke the checkpoint %ld times in %ld, and the "
        "library opened %ld of these\n",
        control.noticed, control.disks, control.opened);
    free(e.mask);
    disk_free(&d);
    disk_free(&before);
    disk_free(&cut);
}

/* The next checkpoint of a history is not the one that was made after it, but the one whose
   superblock was torn before. */
static void put_torn(struct history *h, uint64_t digest, const struct model *m)
{
    h->n = 2;
    h->digest[1] = digest;
    h->model[1] = *m;
}

/* A superblock is torn, and then the next one, which arrives only where the first did not. The two
   have the same place and transaction id: together they must not make the first one whole, whose
   blocks are used again. */
static void test_twice(const struct disk *base, const struct target *at)
{
    static struct history torn;
    struct disk first = disk_copy(base);
    struct disk start = disk_copy(base);
    struct model m;
    uint32_t full = 0;
    uint32_t s;
    size_t k;

    memset(&m, 0, sizeof(m));
    record(&torn, &first, &m);
    log_start(&first);
    run_workload(&first, at, &torn, &m, 1, &full);
    for (k = 0; k < first.n && first.log[k].epoch < 2; k++)
        apply(&start, &first.log[k], WHOLE, LOST);
    CHECK(k + 1u == first.n);
    for (s = 1; s < SECTORS && failures == 0; s++) {
        struct disk second = disk_copy(&start);
        struct disk cut;
        uint32_t mask;
        size_t n;

        apply(&second, &first.log[k], WHOLE & ~(1u << s), JUNK);
        cut = disk_copy(&second);
        /* A clearing that fails, in its write or in its barrier, stops the writer. */
        for (mask = 1; mask <= 2; mask++) {
            struct disk part = disk_copy(&second);
            struct apfs_host host = host_on(&part);
            struct apfs_writer *w = NULL;
            struct apfs_txn *t = NULL;

            CHECK(apfs_writer_open(&host, &w) == APFS_ERR_OK);
            part.fail = (int)mask;
            CHECK(apfs_txn_begin(w, &t) == APFS_ERR_IO && t == NULL && part.fail == 0);
            CHECK(apfs_txn_begin(w, &t) == APFS_ERR_IO && t == NULL);
            apfs_writer_close(w);
            disk_free(&part);
        }
        m = torn.model[0];
        g_history.n = 0;
        record(&g_history, &second, &m);
        log_start(&second);
        CHECK(run_workload(&second, at, &g_history, &m, 1, &full) == 1);
        /* The clearing itself can make the first one whole, and then all of it is there. */
        put_torn(&g_history, torn.digest[1], &torn.model[1]);
        for (mask = 0; mask <= WHOLE; mask++) {
            struct disk part = disk_copy(&cut);

            for (n = 0; n < second.n && second.log[n].epoch == 0; n++)
                apply(&part, &second.log[n], mask, LOST);
            snprintf(g_place, sizeof(g_place), "twice, sector %u, clearing %u", s, mask);
            judge(&part, at, &g_history, g_history.first, 1, mask % 16u == 0);
            disk_free(&part);
        }
        for (n = 0; n < second.n; n++)
            apply(&cut, &second.log[n], second.log[n].epoch < 2 ? WHOLE : 1u << s, LOST);
        snprintf(g_place, sizeof(g_place), "twice, sector %u", s);
        judge(&cut, at, &g_history, g_history.first, 0, 1);
        disk_free(&cut);
        disk_free(&second);
    }
    printf("crash twice: %u superblocks torn, and the next one too: %ld checks passed, "
           "%d failed\n",
           s - 1u, checks - failures, failures);
    disk_free(&first);
    disk_free(&start);
}

/* The barrier behind a superblock fails, and the container is opened again (ADR-212). The disk
   still reads the superblock back, but has not kept it: until the next barrier it may be lost, so
   what the checkpoint before it needs must not be written over. */
static void test_reopen(const struct disk *base, const struct target *at, uint32_t rounds)
{
    struct disk d = disk_copy(base);
    struct disk before = disk_copy(base);
    struct model m;
    uint32_t full = 0;
    uint32_t lost = 0;
    uint32_t i;

    memset(&m, 0, sizeof(m));
    for (i = 0; i < rounds && failures < 20; i++) {
        struct apfs_host host = host_on(&d);
        struct apfs_writer *w = NULL;
        uint32_t c;
        size_t k;

        g_history.n = 0;
        record(&g_history, &d, &m);
        log_start(&d);
        d.fail_barrier = 3;
        CHECK(apfs_writer_open(&host, &w) == APFS_ERR_OK);
        commit_changes(&host, w, at, &m, &full, APFS_ERR_IO);
        apfs_writer_close(w);
        CHECK(d.fail_barrier == 0 && d.epoch == 2);
        record(&g_history, &d, &m);
        run_workload(&d, at, &g_history, &m, 2, &full);
        for (k = 0; k < d.n && d.log[k].epoch < 2; k++)
            apply(&before, &d.log[k], WHOLE, LOST);
        /* The superblock has the epoch for itself: nothing is written until a barrier worked. */
        CHECK(k + 1u < d.n && d.log[k].epoch == 2 && d.log[k + 1u].epoch == 3);
        for (c = 0; c < 4 && failures < 20; c++) {
            struct disk cut = disk_copy(&before);
            size_t n;

            /* The first of them is the superblock. */
            for (n = k; n < d.n && d.log[n].epoch == 2; n++) {
                if (n == k ? c == 3 : c == 0 || rnd(2) == 0)
                    apply(&cut, &d.log[n], WHOLE, LOST);
            }
            snprintf(g_place, sizeof(g_place), "reopen %u, cut %u", i, c);
            lost += judge(&cut, at, &g_history, g_history.first, 1, 1) == g_history.first;
            disk_free(&cut);
        }
        memcpy(before.image, d.image, (size_t)d.blocks * BLOCK);
    }
    CHECK(lost >= rounds);
    printf("crash reopen: %u barriers failed behind a superblock, %u of them lost: "
           "%ld checks passed, %d failed\n",
           i, lost, checks - failures, failures);
    disk_free(&d);
    disk_free(&before);
}

static uint64_t superblock_of(const struct disk *d, uint64_t xid)
{
    const uint64_t desc =
        apfs_le64(d->image + offsetof(struct apfs_nx_superblock, nx_xp_desc_base));
    const uint32_t n = apfs_le32(d->image + offsetof(struct apfs_nx_superblock, nx_xp_desc_blocks));
    uint32_t i;

    for (i = 0; i < n; i++) {
        const uint8_t *b = d->image + (desc + i) * BLOCK;

        if ((apfs_le32(b + 24) & APFS_OBJ_TYPE_MASK) == APFS_TYPE_NX_SUPERBLOCK &&
            apfs_le64(b + 16) == xid)
            return desc + i;
    }
    fprintf(stderr, "crash: no superblock %llu\n", (unsigned long long)xid);
    exit(2);
}

/* Damage, not a cut: the newest superblocks, or the maps that they need, have a wrong byte. One
   step back is sound; the blocks of what lies further back may be in use again, so the writer
   refuses, and leaves the disk as it is. */
static void test_damaged(const struct disk *base, const struct target *at)
{
    /* In the checksum, the type, the magic number, and the last sector. */
    static const uint32_t bytes[] = {0, 24, 32, 4000};
    struct disk d = disk_copy(base);
    struct model m;
    uint32_t full = 0;
    uint32_t kind;
    uint32_t steps;
    uint32_t tried = 0;
    uint64_t newest;

    memset(&m, 0, sizeof(m));
    g_history.n = 0;
    record(&g_history, &d, &m);
    log_start(&d);
    /* Until the ring holds nothing but these. */
    run_workload(&d, at, &g_history, &m, 6, &full);
    newest = g_history.first + 6u;
    for (steps = 1; steps <= 3; steps++) {
        for (kind = 0; kind <= sizeof(bytes) / sizeof(bytes[0]) && failures < 20; kind++) {
            struct disk part = disk_copy(&d);
            struct apfs_host host = host_on(&part);
            struct apfs_writer *w = NULL;
            uint32_t i;
            int rc;

            for (i = 0; i < steps; i++) {
                const uint64_t sb = superblock_of(&part, newest - i);
                const uint64_t map = superblock_of(&d, newest - i) - 1u; /* always one map */

                if (kind < sizeof(bytes) / sizeof(bytes[0]))
                    part.image[sb * BLOCK + bytes[kind]] ^= 0x40;
                else
                    part.image[map * BLOCK + 2000] ^= 0x40;
            }
            snprintf(g_place, sizeof(g_place), "%u damaged, kind %u", steps, kind);
            log_start(&part);
            rc = apfs_writer_open(&host, &w);
            CHECK(rc == (steps == 1 ? APFS_ERR_OK : APFS_ERR_UNSUPPORTED));
            CHECK(part.n == 0);
            if (rc != (steps == 1 ? APFS_ERR_OK : APFS_ERR_UNSUPPORTED))
                fprintf(stderr, "%s: open returned %d\n", g_place, rc);
            if (steps == 1 && w != NULL) {
                const uint64_t at_first = newest - 1u - g_history.first;
                struct history *h = calloc(1, sizeof(*h));
                struct disk cut = disk_copy(&part);
                size_t k;

                if (h == NULL)
                    exit(2);
                h->first = newest - 1u;
                h->n = 1;
                h->digest[0] = g_history.digest[at_first];
                h->model[0] = g_history.model[at_first];
                m = h->model[0];
                run_workload(&part, at, h, &m, 1, &full);
                /* The next commit is cut off before its superblock: the damaged one must not be
                   found in its stead. */
                for (k = 0; k < part.n && part.log[k].epoch < 2; k++)
                    apply(&cut, &part.log[k], WHOLE, LOST);
                judge(&cut, at, h, h->first, 0, 1);
                disk_free(&cut);
                free(h);
            }
            apfs_writer_close(w);
            disk_free(&part);
            tried++;
        }
    }
    printf("crash damaged: %u disks: %ld checks passed, %d failed\n", tried, checks - failures,
           failures);
    disk_free(&d);
}

/* Each cut starts from what the one before left, junk and all. */
static void test_storm(const struct disk *base, const struct target *at, uint32_t cuts)
{
    struct disk before = disk_copy(base);
    struct disk d = disk_copy(base);
    static struct model torn; /* of the last superblock that was cut */
    uint64_t torn_digest = 0;
    struct model m;
    uint32_t full = 0;
    uint32_t cleared = 0;
    uint32_t lost = 0;
    uint32_t i;

    memset(&m, 0, sizeof(m));
    for (i = 0; i < cuts && failures == 0; i++) {
        const uint32_t transactions = rnd(3) + 1u;
        const uint32_t share = rnd(17);
        uint64_t clear;
        uint64_t epoch;
        uint64_t safe;
        int next;
        uint64_t xid;
        size_t k;

        g_history.n = 0;
        record(&g_history, &d, &m);
        log_start(&d);
        clear = run_workload(&d, at, &g_history, &m, transactions, &full);
        CHECK(clear <= 1);
        cleared += (uint32_t)clear;
        epoch = rnd(2u * transactions + 1u);
        safe = safe_at(&g_history, epoch);
        next = next_at(epoch);
        if (epoch == 0 && clear != 0) {
            put_torn(&g_history, torn_digest, &torn);
            next = 1;
        }
        for (k = 0; k < d.n && d.log[k].epoch <= epoch; k++) {
            uint32_t mask = WHOLE;

            if (d.log[k].epoch == epoch) {
                mask = rnd(16) < share ? WHOLE : 0;
                if (rnd(next ? 2 : 8) == 0)
                    mask = rnd(256);
            }
            if (mask != 0)
                apply(&before, &d.log[k], mask, rnd(4) == 0 ? JUNK : LOST);
        }
        snprintf(g_place, sizeof(g_place), "storm %u, after barrier %llu", i,
                 (unsigned long long)epoch);
        xid = judge(&before, at, &g_history, safe, next, 1);
        if (xid == 0)
            break;
        if (next) {
            torn_digest = g_history.digest[safe + 1u - g_history.first];
            torn = g_history.model[safe + 1u - g_history.first];
        }
        lost += g_history.n - 1u - (uint32_t)(xid - g_history.first);
        m = g_history.model[xid - g_history.first];
        memcpy(d.image, before.image, (size_t)d.blocks * BLOCK);
    }
    CHECK(lost > 0); /* that a torn superblock is cleared is up to test_twice, not to chance */
    printf("crash storm: %u cuts, one after the other, %u transactions lost, %u times full, "
           "%u torn superblocks cleared: "
           "%ld checks passed, %d failed\n",
           i, lost, full, cleared, checks - failures, failures);
    disk_free(&d);
    disk_free(&before);
}

/* ---- disks for Apple's tools ---- */

static void save(const struct disk *d, const char *prefix, const char *name, const struct model *m)
{
    char path[1024];
    FILE *f;

    snprintf(path, sizeof(path), "%s%s.raw", prefix, name);
    disk_save(d, path);
    snprintf(path, sizeof(path), "%s%s.expected", prefix, name);
    f = fopen(path, "wbx");
    if (f == NULL || fwrite(m->version, sizeof(m->version), 1, f) != 1 || fclose(f) != 0)
        exit(2);
}

/* The last transaction is cut in six ways. From each the container also goes on: the again-
   image has four more transactions and no cut. */
static void make_images(const struct disk *base, const struct target *at, const char *prefix)
{
    enum { TRANSACTIONS = 10 };
    static const char *const names[] = {"data-none", "data-half",       "data-torn",
                                        "data-all",  "superblock-torn", "superblock-all"};
    struct disk d = disk_copy(base);
    struct model m;
    uint32_t full = 0;
    uint32_t c;

    memset(&m, 0, sizeof(m));
    g_history.n = 0;
    record(&g_history, &d, &m);
    log_start(&d);
    CHECK(run_workload(&d, at, &g_history, &m, TRANSACTIONS, &full) == 0);
    for (c = 0; c < sizeof(names) / sizeof(names[0]) && failures == 0; c++) {
        const uint64_t epoch = 2u * TRANSACTIONS - (c < 4 ? 1u : 0u);
        struct disk cut = disk_copy(base);
        struct model after;
        char name[64];
        uint64_t xid;
        size_t k;

        for (k = 0; k < d.n && d.log[k].epoch <= epoch; k++) {
            uint32_t mask = WHOLE;

            if (d.log[k].epoch == epoch) {
                if (c == 0)
                    mask = 0;
                else if (c == 1)
                    mask = rnd(2) ? WHOLE : 0;
                else if (c == 2)
                    mask = rnd(256);
                else if (c == 4)
                    mask = WHOLE >> 1; /* what looks like a superblock, with junk at its end */
            }
            if (mask != 0)
                apply(&cut, &d.log[k], mask, c == 2 || c == 4 ? JUNK : LOST);
        }
        snprintf(g_place, sizeof(g_place), "image %s", names[c]);
        xid = judge(&cut, at, &g_history, safe_at(&g_history, epoch), next_at(epoch), 1);
        if (xid == 0)
            break;
        CHECK((xid - g_history.first == TRANSACTIONS) == (c == 5));
        after = g_history.model[xid - g_history.first];
        save(&cut, prefix, names[c], &after);
        {
            struct history *more = calloc(1, sizeof(*more));

            if (more == NULL)
                exit(2);
            record(more, &cut, &after);
            CHECK(run_workload(&cut, at, more, &after, 4, &full) == (c == 4));
            free(more);
        }
        snprintf(name, sizeof(name), "again-%s", names[c]);
        save(&cut, prefix, name, &after);
        disk_free(&cut);
    }
    printf("crash images: %u disks with a cut, %s*: %ld checks passed, %d failed\n", c, prefix,
           checks - failures, failures);
    disk_free(&d);
}

static int compare_mounted(const char *file, const char *expected)
{
#ifdef __APPLE__
    uint8_t version[ATTRIBUTES];
    FILE *f = fopen(expected, "rb");
    uint32_t bad = 0;
    uint32_t there = 0;
    uint32_t i;

    if (f == NULL || fread(version, sizeof(version), 1, f) != 1) {
        perror(expected);
        return 2;
    }
    fclose(f);
    for (i = 0; i < ATTRIBUTES; i++) {
        uint8_t want[1024];
        uint8_t got[1024];
        char name[64];
        ssize_t len;

        attribute_name(i, name);
        len = getxattr(file, name, got, sizeof(got), 0, 0);
        if (version[i] == 0) {
            bad += len >= 0;
            continue;
        }
        there++;
        bad += len < 0 || (uint32_t)len != attribute_value(i, version[i] - 1u, want) ||
               memcmp(got, want, (size_t)len) != 0;
    }
    printf("crash compare: %u attributes expected, %u wrong\n", there, bad);
    return bad == 0 ? 0 : 1;
#else
    (void)file;
    (void)expected;
    fprintf(stderr, "crash compare: only macOS mounts the image\n");
    return 2;
#endif
}

int main(int argc, char **argv)
{
    struct target at = {0};
    struct disk base;

    if (argc == 4 && strcmp(argv[1], "compare") == 0)
        return compare_mounted(argv[2], argv[3]);
    if (argc < 4 || argc > 5) {
        fprintf(stderr, "usage: %s cuts|storm|images <image> <file> [count|prefix]\n", argv[0]);
        return 2;
    }
    if (getenv("CRASH_SEED") != NULL)
        g_seed += strtoul(getenv("CRASH_SEED"), NULL, 10) * 0x2545f4914f6cdd1du;
    base = disk_load(argv[2]);
    g_inspector = inspector_new(base.blocks);
    find_target(&base, argv[3], &at);
    at.objects = 1;
    if (strcmp(argv[1], "cuts") == 0) {
        const unsigned long n = argc > 4 ? strtoul(argv[4], NULL, 10) : 40u;

        if (n == 0 || n > MAX_COMMITS)
            return 2;
        test_cuts(&base, &at, (uint32_t)n);
    }
    else if (strcmp(argv[1], "storm") == 0) {
        test_damaged(&base, &at);
        test_twice(&base, &at);
        test_reopen(&base, &at, 60);
        test_storm(&base, &at, argc > 4 ? (uint32_t)strtoul(argv[4], NULL, 10) : 300u);
    }
    else if (strcmp(argv[1], "images") == 0 && argc > 4) {
        at.objects = 0;
        make_images(&base, &at, argv[4]);
    }
    else {
        return 2;
    }
    inspector_free(g_inspector);
    disk_free(&base);
    return failures == 0 ? 0 : 1;
}
