/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */
/*
 * The operations that change a volume (apfs/edit.h), against a model of it.
 *
 *   files model <image> <operations>     random operations; after each commit the disk is judged by
 *                                        inspect.c, which does not use the library's readers, and
 *                                        by the checker of fsck_apfs
 *   files save <image> <operations> <out>   the same, and the disk is written out for Apple's tools
 *   files cuts <image> <operations>      the power goes, at every barrier and in between
 *   files storm <image> <cuts>           cut, recover, go on, cut again
 *   files faults <image> <rounds>        the device or the memory fails in the middle
 *   files speed <image> <files>          how the time grows with the number of files and extents
 *   files list <image> <listing>         writes down what the image holds
 *   files compare <listing> <directory>  whether a mounted volume holds the same (macOS)
 *   files expand <image>                 compressed files become plain ones
 *
 * FILES_SEED in the environment is a number that gives other operations.
 */

#include "../apfs_crash/inspect.h"
#include "check.h"
#include "listing.h"
#include "workload.h"

#include <apfs/apfs.h>
#include <apfs/format.h>
#include <apfs/txn.h>

#include <time.h>

static struct inspector *g_inspector;

static void print(void *arg, const struct apfs_check_message *m)
{
    (void)arg;
    if (m->line == APFS_CHECK_ERROR || m->line == APFS_CHECK_WARNING)
        fprintf(stderr, "%s\n", m->text);
}

static void judge(struct workload *w)
{
    const struct apfs_check_options options = {
        .device = "disk", .volumes = "disks", .bytes = w->disk->blocks * BLOCK, .print = print};
    struct apfs_check_result result;
    struct inspection seen;
    const int sound = inspect(g_inspector, w->disk->image, &seen);
    int rc;

    CHECK(sound);
    if (!sound)
        fprintf(stderr, "after %ld: %s\n", w->done, seen.problem);
    rc = apfs_check(&w->device, &options, &result);
    CHECK(rc == APFS_CHECK_CLEAN && result.errors == 0 && result.repairs == 0);
    if (rc != APFS_CHECK_CLEAN || result.errors != 0 || result.repairs != 0)
        fprintf(stderr, "after %ld: the checker says %d: %s\n", w->done, rc, result.problem);
}

static void same(struct workload *w)
{
    char text[400];

    model_compare(w->m, &w->vol, text, sizeof(text));
    CHECK(text[0] == '\0');
    if (text[0] != '\0')
        fprintf(stderr, "after %ld: %s\n", w->done, text);
    CHECK(model_digest(w->m) == volume_digest(&w->vol));
}

/* Everything goes, and the volume has as many blocks as it had. */
static void empty(struct workload *w, uint64_t blocks)
{
    int i;

    for (i = 0; i < (int)MODEL_ATTRIBUTES; i++) {
        const char *name = model_attribute_names[i];
        int rc;

        if (!w->m->node[0].attribute[i].exists)
            continue;
        REPEAT(w, rc, apfs_volume_removexattr(&w->vol, 2, name, strlen(name), ++w->time));
        CHECK(rc == model_set_attribute(w->m, 0, (uint32_t)i, NULL, 0, 0, w->time));
    }
    for (i = 0; i < 100000 && failures == 0; i++) {
        uint32_t left = 0;
        uint32_t k;

        for (k = 0; k < MODEL_NAMES; k++)
            left += w->m->name[k].node >= 0;
        if (left == 0)
            break;
        work_remove(w);
    }
    CHECK(i < 100000);
    CHECK(work_recover(w) == APFS_ERR_OK);
    CHECK(commit(w) == APFS_ERR_OK);
    same(w);
    CHECK(w->vol.info.alloc_count == blocks);
    if (w->vol.info.alloc_count != blocks)
        fprintf(stderr, "%llu blocks, not %llu: %llu nodes, %llu of the map, %llu records\n",
                (unsigned long long)w->vol.info.alloc_count, (unsigned long long)blocks,
                (unsigned long long)w->vol.tree.node_count,
                (unsigned long long)w->vol.omap.tree.node_count,
                (unsigned long long)w->vol.tree.key_count);
    CHECK(w->vol.info.files == 0 && w->vol.info.directories == 0 && w->vol.info.symlinks == 0 &&
          w->vol.info.others == 0);
}

struct old {
    struct workload *w;
    uint64_t file;
    uint32_t kind;
    uint32_t len;
    uint8_t name[MODEL_NAME_BYTES];
};

static int old_entry(const uint8_t *name, uint32_t len, const struct apfs_drec *d, void *arg)
{
    struct old *o = arg;

    o->file = d->file_id;
    o->kind = d->flags & 0xfu;
    o->len = len;
    memcpy(o->name, name, len);
    return 1;
}

static int old_xattr(const char *name, uint32_t len, void *arg)
{
    struct old *o = arg;

    o->len = len;
    memcpy(o->name, name, len);
    return 1;
}

static int remove_old_xattrs(struct workload *w)
{
    struct old o = {.w = w};
    int rc;

    while ((rc = apfs_volume_listxattr(&w->vol, 2, old_xattr, &o)) == APFS_ERR_OK && o.len != 0) {
        REPEAT(w, rc, apfs_volume_removexattr(&w->vol, 2, (const char *)o.name, o.len, ++w->time));
        if (rc != APFS_ERR_OK)
            return rc;
        o.len = 0;
    }
    return rc;
}

/* The image comes with files that the model does not know. */
static int remove_old(struct workload *w, uint64_t dir)
{
    struct old o = {.w = w};
    uint64_t left;
    int rc;

    while ((rc = apfs_volume_listdir(&w->vol, dir, old_entry, &o)) == APFS_ERR_OK && o.len != 0) {
        if (o.kind == 4)
            rc = remove_old(w, o.file);
        if (rc == APFS_ERR_OK && o.kind == 4)
            REPEAT(w, rc, apfs_volume_rmdir(&w->vol, dir, o.name, o.len, 0, ++w->time, &left));
        else if (rc == APFS_ERR_OK)
            REPEAT(w, rc, apfs_volume_unlink(&w->vol, dir, o.name, o.len, 0, ++w->time, &left));
        if (rc != APFS_ERR_OK)
            return rc;
        o.len = 0;
    }
    return rc;
}

static void run(const char *path, long operations, const char *out)
{
    static struct model model;
    struct disk d = disk_load(path);
    struct workload w = {.disk = &d, .device = host_on(&d), .m = &model, .cache = 64u + rnd(2000)};
    struct apfs_file_info root;
    uint64_t blocks;
    long i;
    int rc;

    w.time = 1700000000000000000u;
    w.committed = judge;
    g_inspector = inspector_new(d.blocks);
    w.open_modes = out != NULL;
    rc = work_open(&w);
    CHECK(rc == APFS_ERR_OK);
    if (rc != APFS_ERR_OK) {
        fprintf(stderr, "open: %d\n", rc);
        return;
    }
    rc = remove_old(&w, 2);
    if (rc == APFS_ERR_OK)
        rc = remove_old_xattrs(&w);
    CHECK(rc == APFS_ERR_OK && work_recover(&w) == APFS_ERR_OK && commit(&w) == APFS_ERR_OK);
    CHECK(apfs_volume_stat(&w.vol, 2, &root) == APFS_ERR_OK);
    model_init(&model, (w.vol.incompat_flags & APFS_INCOMPAT_CASE_INSENSITIVE) != 0, &root);
    blocks = w.vol.info.alloc_count;
    for (i = 0; i < operations && failures == 0; i++) {
        work(&w);
        if (rnd(64) == 0)
            same(&w);
        if (rnd(200) == 0 || (apfs_container_due(w.c) && rnd(4) == 0))
            CHECK(commit(&w) == APFS_ERR_OK);
        if (rnd(3000) == 0) {
            CHECK(work_recover(&w) == APFS_ERR_OK);
            CHECK(work_close(&w) == APFS_ERR_OK);
            w.cache = 64u + rnd(2000);
            CHECK(work_open(&w) == APFS_ERR_OK);
            if (w.c == NULL)
                return;
            same(&w);
        }
    }
    CHECK(commit(&w) == APFS_ERR_OK);
    same(&w);
    if (out == NULL && failures == 0)
        empty(&w, blocks);
    CHECK(work_recover(&w) == APFS_ERR_OK);
    CHECK(work_close(&w) == APFS_ERR_OK);
    if (out != NULL)
        disk_save(&d, out);
    printf("files model: %ld operations, %ld refused, %ld times full, %ld commits asked for: "
           "%ld checks passed, %d failed\n",
           w.done, w.refused, w.full, w.again, checks - failures, failures);
    model_free(&model);
    inspector_free(g_inspector);
    disk_free(&d);
}

/* ---- power cuts ---- */

#define COMMITS 512u
#define EACH 24u

struct history {
    uint32_t n;
    uint64_t xid[COMMITS];
    uint64_t digest[COMMITS]; /* of the container's metadata, by inspect.c */
    uint64_t tree[COMMITS];   /* of the files, by the library's reader */
    uint64_t epoch[COMMITS];  /* that began when the commit returned */
};

static struct history g_history;
static char g_place[96];

static void remember(struct workload *w)
{
    struct history *h = &g_history;
    struct inspection seen;
    const int sound = inspect(g_inspector, w->disk->image, &seen);

    CHECK(sound);
    if (!sound)
        fprintf(stderr, "after %ld, no cut: %s\n", w->done, seen.problem);
    if (h->n == COMMITS)
        exit(2);
    h->xid[h->n] = seen.xid;
    h->digest[h->n] = seen.metadata;
    h->tree[h->n] = w->vol.edit != NULL ? volume_digest(&w->vol) : h->tree[h->n - 1u];
    /* An unmount has written block 0 since, with a barrier of its own. */
    h->epoch[h->n] = w->disk->epoch - (w->vol.edit != NULL ? 0 : 1u);
    h->n++;
}

/* What this disk holds is all of one commit: the last that returned, or the next if its superblock
   was on the way. Returns its place in the history. */
static uint32_t judge_cut(struct disk *d, uint64_t fs_oid, uint32_t safe, int next, int thorough)
{
    static struct model model;
    const struct history *h = &g_history;
    struct workload w = {.disk = d, .device = host_on(d), .m = &model, .cache = 64};
    struct apfs_volume vol;
    struct inspection seen;
    struct apfs_nx nx;
    const int before = failures;
    uint32_t at = safe;

    CHECK(inspect(g_inspector, d->image, &seen));
    if (next && safe + 1u < h->n && seen.xid == h->xid[safe + 1u])
        at = safe + 1u;
    CHECK(seen.xid == h->xid[at] && seen.metadata == h->digest[at]);
    if (failures != before)
        fprintf(stderr, "%s: transaction %llu, not %llu; %s\n", g_place,
                (unsigned long long)seen.xid, (unsigned long long)h->xid[at], seen.problem);
    memset(&nx, 0, sizeof(nx));
    memset(&vol, 0, sizeof(vol));
    CHECK(apfs_nx_open(&w.device, &nx) == APFS_ERR_OK && nx.xid == seen.xid && nx.fallbacks == 0);
    if (failures == before && apfs_volume_open(&w.device, &nx, fs_oid, &vol) == APFS_ERR_OK) {
        CHECK(volume_digest(&vol) == h->tree[at]);
        apfs_volume_close(&vol);
    }
    if (thorough && failures == before) {
        struct disk part = disk_copy(d);
        uint32_t i;

        w.disk = &part;
        w.device = host_on(&part);
        w.fs_oid = fs_oid;
        w.time = 1800000000000000000u;
        judge(&w);
        CHECK(work_open(&w) == APFS_ERR_OK);
        if (w.c != NULL) {
            CHECK(work_recover(&w) == APFS_ERR_OK);
            CHECK(volume_digest(&w.vol) == h->tree[at]);
            CHECK(model_load(&model, &w.vol) == APFS_ERR_OK);
            CHECK(model_digest(&model) == h->tree[at]);
            for (i = 0; i < 10 && failures == before; i++)
                work(&w);
            CHECK(work_close(&w) == APFS_ERR_OK);
            judge(&w);
        }
        model_free(&model);
        disk_free(&part);
    }
    if (failures != before)
        fprintf(stderr, "%s: failed\n", g_place);
    return at;
}

struct cut {
    const struct write *w;
    uint32_t n;
    const struct disk *before;
    struct disk *disk;
    uint8_t *mask;
    uint64_t fs_oid;
    uint64_t epoch;
    uint32_t safe;
    int next;
    long cuts;
    long advanced;
};

/* Block 0 says where everything else is, and an unmount changes its first sector, no more. A drive
   writes one sector whole or not at all; one that leaves junk there would lose any container. */
static void apply_cut(struct disk *d, const struct write *e, uint32_t mask, enum loss loss)
{
    if (e->paddr == 0)
        CHECK(memcmp(d->image + SECTOR, e->data + SECTOR, BLOCK - SECTOR) == 0);
    apply(d, e, mask, e->paddr == 0 ? LOST : loss);
}

static void cut_here(struct cut *c, enum loss loss, const char *kind, uint32_t which)
{
    uint32_t i;

    snprintf(g_place, sizeof(g_place), "cut after barrier %llu, %s %u",
             (unsigned long long)c->epoch, kind, which);
    for (i = 0; i < c->n; i++) {
        if (c->mask[i] != 0 || loss == JUNK)
            apply_cut(c->disk, &c->w[i], c->mask[i], c->mask[i] == 0 ? LOST : loss);
    }
    c->advanced += judge_cut(c->disk, c->fs_oid, c->safe, c->next, c->cuts % 32 == 0) != c->safe;
    c->cuts++;
    for (i = 0; i < c->n; i++)
        memcpy(c->disk->image + c->w[i].paddr * BLOCK, c->before->image + c->w[i].paddr * BLOCK,
               BLOCK);
}

static void random_mask(struct cut *c)
{
    const uint32_t share = rnd(17);
    uint32_t i;

    for (i = 0; i < c->n; i++) {
        c->mask[i] = rnd(16) < share ? WHOLE : 0;
        if (rnd(8) == 0)
            c->mask[i] = (uint8_t)rnd(256);
    }
}

static void cut_epoch(struct cut *c)
{
    uint32_t i;
    uint32_t j;

    memset(c->mask, 0, c->n);
    cut_here(c, LOST, "nothing", 0);
    memset(c->mask, (int)WHOLE, c->n);
    cut_here(c, LOST, "everything", 0);
    for (j = 0; j < c->n && j < EACH && failures == 0; j++) {
        i = c->n <= EACH ? j : rnd(c->n);
        memset(c->mask, 0, c->n);
        memset(c->mask, (int)WHOLE, i);
        cut_here(c, LOST, "up to write", i);
        memset(c->mask, (int)WHOLE, c->n);
        c->mask[i] = (uint8_t)rnd(WHOLE);
        cut_here(c, rnd(2) ? JUNK : LOST, "torn write", i);
    }
    for (i = 0; i < 8 && failures == 0; i++) {
        random_mask(c);
        cut_here(c, rnd(2) ? JUNK : LOST, "random part", i);
    }
}

/* A volume with nothing in it but what a workload made. */
static int start(struct workload *w, struct disk *d, struct model *m, long operations)
{
    int rc;

    w->disk = d;
    w->device = host_on(d);
    w->m = m;
    w->cache = 64u + rnd(500);
    w->time = 1700000000000000000u;
    rc = work_open(w);
    if (rc == APFS_ERR_OK)
        rc = remove_old(w, 2);
    if (rc == APFS_ERR_OK)
        rc = remove_old_xattrs(w);
    if (rc == APFS_ERR_OK)
        rc = model_load(m, &w->vol);
    while (rc == APFS_ERR_OK && operations-- > 0 && failures == 0)
        work(w);
    if (rc == APFS_ERR_OK)
        rc = commit(w);
    CHECK(rc == APFS_ERR_OK);
    return rc;
}

static uint32_t safe_at(const struct history *h, uint64_t epoch)
{
    uint32_t i;

    for (i = 0; i + 1u < h->n && h->epoch[i + 1u] <= epoch; i++)
        ;
    return i;
}

static void test_cuts(const char *path, long operations)
{
    static struct model model;
    struct disk d = disk_load(path);
    struct workload w = {.aligned = 1};
    struct disk before;
    struct disk disk;
    struct cut c = {.before = &before, .disk = &disk};
    size_t from = 0;
    long i;

    g_inspector = inspector_new(d.blocks);
    if (start(&w, &d, &model, 300) != APFS_ERR_OK)
        return;
    before = disk_copy(&d);
    disk = disk_copy(&d);
    c.fs_oid = w.fs_oid;
    log_start(&d);
    w.committed = remember;
    remember(&w);
    for (i = 0; i < operations && failures == 0; i++) {
        work(&w);
        if (rnd(12) == 0)
            CHECK(commit(&w) == APFS_ERR_OK);
    }
    CHECK(work_close(&w) == APFS_ERR_OK);
    c.mask = malloc(d.n + 1u);
    if (c.mask == NULL)
        exit(2);
    for (c.epoch = 0; c.epoch <= d.epoch && failures == 0; c.epoch++) {
        uint32_t k;

        c.w = d.log + from;
        for (c.n = 0; from + c.n < d.n && c.w[c.n].epoch == c.epoch;)
            c.n++;
        c.safe = safe_at(&g_history, c.epoch);
        c.next = c.safe + 1u < g_history.n && g_history.epoch[c.safe + 1u] == c.epoch + 1u;
        if (c.n != 0)
            cut_epoch(&c);
        for (k = 0; k < c.n; k++) {
            apply(&before, &c.w[k], WHOLE, LOST);
            apply(&disk, &c.w[k], WHOLE, LOST);
        }
        from += c.n;
    }
    CHECK(failures != 0 || (from == d.n && c.advanced >= (long)g_history.n - 2));
    printf("files cuts: %u commits, %zu writes, %ld cuts, %ld held the new state: "
           "%ld checks passed, %d failed\n",
           g_history.n - 1u, d.n, c.cuts, c.advanced, checks - failures, failures);
    free(c.mask);
    model_free(&model);
    disk_free(&before);
    disk_free(&disk);
    disk_free(&d);
    inspector_free(g_inspector);
}

static void test_storm(const char *path, long cuts)
{
    static struct model model;
    struct disk d = disk_load(path);
    struct workload w = {.aligned = 1};
    struct disk before;
    long done;
    long hidden = 0;

    g_inspector = inspector_new(d.blocks);
    if (start(&w, &d, &model, 200) != APFS_ERR_OK)
        return;
    CHECK(work_close(&w) == APFS_ERR_OK);
    before = disk_copy(&d);
    for (done = 0; done < cuts && failures == 0; done++) {
        struct cut c = {0};
        uint32_t steps = rnd(60) + 1u;
        uint64_t ino;
        size_t from = 0;

        g_history.n = 0;
        log_start(&d);
        w.committed = remember;
        CHECK(work_open(&w) == APFS_ERR_OK);
        if (w.c == NULL)
            break;
        remember(&w);
        hidden += apfs_volume_next_hidden(&w.vol, 0, &ino) == APFS_ERR_OK;
        CHECK(work_recover(&w) == APFS_ERR_OK);
        model_free(&model);
        CHECK(model_load(&model, &w.vol) == APFS_ERR_OK);
        while (steps-- > 0 && failures == 0) {
            work(&w);
            if (rnd(12) == 0)
                CHECK(commit(&w) == APFS_ERR_OK);
        }
        if (rnd(3) == 0) {
            CHECK(work_close(&w) == APFS_ERR_OK);
        }
        else {
            /* The machine stops: nothing is written any more. */
            w.committed = NULL;
            apfs_volume_detach(&w.vol, w.time);
            apfs_container_close(w.c);
            w.c = NULL;
        }
        if (d.n == 0)
            continue;
        c.epoch = d.log[rnd((uint32_t)d.n)].epoch;
        while (from < d.n && d.log[from].epoch < c.epoch)
            apply(&before, &d.log[from++], WHOLE, LOST);
        c.w = d.log + from;
        while (from + c.n < d.n && c.w[c.n].epoch == c.epoch)
            c.n++;
        c.mask = malloc(c.n + 1u);
        if (c.mask == NULL)
            exit(2);
        random_mask(&c);
        for (from = 0; from < c.n; from++)
            apply_cut(&before, &c.w[from], c.mask[from], rnd(4) == 0 ? JUNK : LOST);
        free(c.mask);
        snprintf(g_place, sizeof(g_place), "storm, cut %ld", done);
        c.safe = safe_at(&g_history, c.epoch);
        /* A commit after the last one that was remembered can only come from the detach above. */
        c.next = c.safe + 1u < g_history.n && g_history.epoch[c.safe + 1u] == c.epoch + 1u;
        if (c.safe + 1u == g_history.n && c.epoch > g_history.epoch[c.safe]) {
            struct inspection seen;

            CHECK(inspect(g_inspector, before.image, &seen));
        }
        else {
            judge_cut(&before, w.fs_oid, c.safe, c.next, 0);
        }
        memcpy(d.image, before.image, (size_t)d.blocks * BLOCK);
    }
    printf("files storm: %ld cuts, %ld times something was hidden: %ld checks passed, %d failed\n",
           done, hidden, checks - failures, failures);
    model_free(&model);
    disk_free(&before);
    disk_free(&d);
    inspector_free(g_inspector);
}

/* ---- faults ---- */

static long g_allocations; /* until one fails; 0: none does */
static long g_reads;

static void *failing_alloc(size_t n)
{
    if (g_allocations > 0 && --g_allocations == 0)
        return NULL;
    return heap_alloc(n);
}

static int failing_read(void *dev, uint64_t paddr, uint32_t count, void *buf)
{
    if (g_reads > 0 && --g_reads == 0)
        return 1;
    return disk_read(dev, paddr, count, buf);
}

static void test_faults(const char *path, long rounds)
{
    static const char *const kinds[] = {"write", "read", "allocation"};
    static struct model model;
    struct disk base = disk_load(path);
    struct workload w = {.aligned = 1};
    long stopped = 0;
    long refused = 0;
    long at_rest;
    long i;

    g_inspector = inspector_new(base.blocks);
    if (start(&w, &base, &model, 150) != APFS_ERR_OK)
        return;
    CHECK(work_close(&w) == APFS_ERR_OK);
    for (i = 0; i < rounds && failures == 0; i++) {
        struct disk d = disk_copy(&base);
        const uint32_t kind = (uint32_t)(i % 3);
        const long at = 1 + (long)rnd(rnd(3) == 0 ? 2000 : 100);
        struct inspection seen;
        long steps;
        int hit = 0;

        w.disk = &d;
        w.device = host_on(&d);
        w.device.alloc = failing_alloc;
        w.device.read_blocks = failing_read;
        w.committed = remember;
        w.cache = 64;
        g_history.n = 0;
        CHECK(work_open(&w) == APFS_ERR_OK && work_recover(&w) == APFS_ERR_OK);
        model_free(&model);
        CHECK(model_load(&model, &w.vol) == APFS_ERR_OK);
        remember(&w);
        snprintf(g_place, sizeof(g_place), "%s %ld fails", kinds[kind], at);
        g_allocations = kind == 2 ? at : 0;
        g_reads = kind == 1 ? at : 0;
        d.fail = kind == 0 ? (int)at : 0;
        for (steps = 0; steps < 200 && !hit && failures == 0; steps++) {
            const long passed = checks;

            /* What the operation says while the fault comes is not what the model expects. */
            failures = 100;
            work(&w);
            if (rnd(12) == 0)
                CHECK(commit(&w) == APFS_ERR_OK);
            hit = g_allocations == 0 && g_reads == 0 && d.fail == 0;
            if (!hit && failures != 100)
                fprintf(stderr, "%s: too early\n", g_place);
            failures = hit ? 0 : failures - 100;
            checks = hit ? passed : checks;
        }
        g_allocations = g_reads = d.fail = 0;
        CHECK(hit || steps == 200);
        if (apfs_container_error(w.c) != APFS_ERR_OK) {
            const struct apfs_new_file file = {.mode = 0100644};
            uint64_t ino;

            stopped++;
            CHECK(apfs_volume_make(&w.vol, 2, "after", 5, &file, &ino) ==
                  apfs_container_error(w.c));
            CHECK(apfs_container_commit(w.c) == apfs_container_error(w.c));
            volume_digest(&w.vol);
            apfs_volume_detach(&w.vol, w.time);
            apfs_container_close(w.c);
        }
        else {
            /* Nothing happened, and it goes on. */
            refused++;
            CHECK(commit(&w) == APFS_ERR_OK);
            CHECK(volume_digest(&w.vol) != 0);
            CHECK(work_close(&w) == APFS_ERR_OK);
        }
        w.c = NULL;
        CHECK(inspect(g_inspector, d.image, &seen));
        if (seen.problem[0] != '\0')
            fprintf(stderr, "%s: %s\n", g_place, seen.problem);
        /* A superblock that was written, but whose barrier failed, may be there. */
        CHECK(seen.xid == g_history.xid[g_history.n - 1u] ||
              (kind == 0 && seen.xid == g_history.xid[g_history.n - 1u] + 1u));
        if (seen.xid == g_history.xid[g_history.n - 1u])
            judge_cut(&d, w.fs_oid, g_history.n - 1u, 0, 1);
        else
            judge(&(struct workload){.disk = &d, .device = host_on(&d)});
        disk_free(&d);
    }
    /* A barrier that fails when nothing waits for a commit loses contents all the same. */
    w.disk = &base;
    w.device = host_on(&base);
    w.committed = NULL;
    CHECK(work_open(&w) == APFS_ERR_OK && apfs_container_barrier(w.c) == APFS_ERR_OK);
    base.fail_barrier = 1;
    CHECK(apfs_container_barrier(w.c) == APFS_ERR_IO && apfs_container_error(w.c) == APFS_ERR_IO);
    CHECK(apfs_container_barrier(w.c) == APFS_ERR_IO);
    apfs_volume_detach(&w.vol, w.time);
    apfs_container_close(w.c);
    /* What an unmount leaves on the disk. Whichever of its writes fails, the caller hears of it
     * while the volume is still attached; and once it is there, nothing is written a second time.
     */
    for (at_rest = 1; at_rest < 1000; at_rest++) {
        struct disk d = disk_copy(&base);
        struct apfs_space space;
        int left;
        int rc;

        w.disk = &d;
        w.device = host_on(&d);
        CHECK(work_open(&w) == APFS_ERR_OK);
        REPEAT(&w, rc, apfs_volume_set_name(&w.vol, "at rest", ++w.time));
        CHECK(rc == APFS_ERR_OK && commit(&w) == APFS_ERR_OK);
        d.fail = (int)at_rest;
        rc = apfs_volume_rest(&w.vol, ++w.time);
        left = d.fail;
        CHECK((rc == APFS_ERR_OK) == (left != 0));
        CHECK(apfs_volume_space(&w.vol, &space) == APFS_ERR_OK);
        CHECK((rc == APFS_ERR_OK) == (apfs_container_error(w.c) == APFS_ERR_OK));
        CHECK(apfs_volume_rest(&w.vol, ++w.time) == rc && d.fail == left);
        CHECK(apfs_volume_detach(&w.vol, ++w.time) == rc && d.fail == left);
        apfs_container_close(w.c);
        disk_free(&d);
        if (rc == APFS_ERR_OK)
            break;
    }
    CHECK(at_rest > 3 && at_rest < 1000);
    printf("files faults: %ld faults, %ld stopped the container, %ld were refused: "
           "%ld checks passed, %d failed\n",
           i, stopped, refused, checks - failures, failures);
    model_free(&model);
    disk_free(&base);
    inspector_free(g_inspector);
}

/* ---- compressed files ---- */

#define COMPRESSED 0x20u
#define DECMPFS "com.apple.decmpfs"
/* The header of a compressed file: "fpmc", the kind of compression, and a size above any file's. */
static const uint8_t no_size[16] = {'f', 'p', 'm', 'c', 3, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x80};

struct compressed {
    uint64_t file[256];
    uint32_t n;
};

static int find_compressed(const struct apfs_volume_entry *r, void *arg)
{
    struct compressed *c = arg;

    if (r->type == APFS_INODE && r->val_len >= sizeof(struct apfs_inode_val) &&
        (apfs_le32(r->val + offsetof(struct apfs_inode_val, bsd_flags)) & COMPRESSED) != 0 &&
        c->n < 256)
        c->file[c->n++] = r->obj_id;
    return 0;
}

static uint8_t *contents(struct workload *w, uint64_t ino, uint64_t *size)
{
    struct apfs_file_info info;
    uint8_t *data;
    size_t done = 0;

    CHECK(apfs_volume_stat(&w->vol, ino, &info) == APFS_ERR_OK);
    *size = info.size;
    data = malloc((size_t)info.size + 1u);
    if (data == NULL)
        exit(2);
    while (done < info.size) {
        size_t got = 0;

        CHECK(apfs_volume_read(&w->vol, ino, done, data + done, (size_t)info.size - done, &got) ==
              APFS_ERR_OK);
        if (got == 0)
            break;
        done += got;
    }
    CHECK(done == info.size);
    return data;
}

static int xattr_there(struct workload *w, uint64_t ino, const char *name)
{
    uint64_t size;
    uint8_t byte;
    size_t got;

    return apfs_volume_readxattr(&w->vol, ino, name, strlen(name), 0, &byte, 1, &got, &size) ==
           APFS_ERR_OK;
}

/*
 * A resource fork with a hole is not one that Apple's tools or ours make. Writing to it is refused
 * before anything has changed, so the volume goes on as it was.
 */
static void fork_with_a_hole(struct disk *d, uint64_t ino)
{
    struct workload w = {.disk = d, .device = host_on(d), .cache = 200};
    uint8_t value[24];
    uint64_t block;
    uint64_t at;
    unsigned holes = 0;
    int rc;

    for (block = 0; block < d->blocks; block++) {
        const uint8_t *contents = d->image + block * 4096u;

        if (memcmp(contents, no_size, 5) != 0 || memcmp(contents + 5, no_size, 5) != 0)
            continue;
        apfs_put_le64(value, 4096);
        apfs_put_le64(value + 8, block);
        apfs_put_le64(value + 16, 0);
        for (at = 0; at + sizeof(value) <= d->blocks * 4096u; at++) {
            uint8_t *node = d->image + at / 4096u * 4096u;

            if (memcmp(d->image + at, value, sizeof(value)) != 0 ||
                apfs_obj_verify(node, 4096) != APFS_ERR_OK)
                continue;
            apfs_put_le64(d->image + at + 8, 0);
            memset(node, 0, 8);
            apfs_put_le64(node, apfs_fletcher64(node, 4096));
            holes++;
        }
    }
    CHECK(holes != 0);
    w.time = 1800000000000000000u;
    CHECK(work_open(&w) == APFS_ERR_OK);
    if (w.c == NULL)
        return;
    CHECK(apfs_volume_write_fork(&w.vol, ino, 0, no_size, 5, ++w.time) == APFS_ERR_UNSUPPORTED);
    REPEAT(&w, rc, apfs_volume_setxattr(&w.vol, ino, "after", 5, no_size, 5, 0, ++w.time));
    CHECK(rc == APFS_ERR_OK && commit(&w) == APFS_ERR_OK);
    CHECK(work_close(&w) == APFS_ERR_OK);
}

static void test_expand(const char *path)
{
    struct disk d = disk_load(path);
    struct workload w = {.disk = &d, .device = host_on(&d), .cache = 200};
    static struct compressed c;
    struct apfs_file_info info;
    uint64_t bytes = 0;
    uint32_t i;
    int rc;

    g_inspector = inspector_new(d.blocks);
    w.time = 1700000000000000000u;
    w.committed = judge;
    CHECK(work_open(&w) == APFS_ERR_OK);
    if (w.c == NULL)
        return;
    CHECK(apfs_volume_walk(&w.vol, find_compressed, &c) == APFS_ERR_OK && c.n != 0);
    for (i = 0; i < c.n && failures == 0; i++) {
        struct apfs_file_change change = {.set = APFS_SET_FLAGS, .bsd_flags = 0};
        struct apfs_expansion state = {0};
        uint64_t size;
        uint64_t again;
        uint8_t *was = contents(&w, c.file[i], &size);
        uint8_t *now;

        /* Without the flag the file is empty, and with it as before (probes I.4). */
        REPEAT(&w, rc, apfs_volume_setattr(&w.vol, c.file[i], &change));
        CHECK(rc == APFS_ERR_OK && apfs_volume_stat(&w.vol, c.file[i], &info) == APFS_ERR_OK &&
              info.size == 0 && info.bsd_flags == 0);
        change.bsd_flags = COMPRESSED;
        REPEAT(&w, rc, apfs_volume_setattr(&w.vol, c.file[i], &change));
        CHECK(rc == APFS_ERR_OK && apfs_volume_stat(&w.vol, c.file[i], &info) == APFS_ERR_OK &&
              info.size == size && info.bsd_flags == COMPRESSED);
        /* What says how large the file is stays while the flag is there. */
        CHECK(apfs_volume_removexattr(&w.vol, c.file[i], DECMPFS, strlen(DECMPFS), ++w.time) ==
              APFS_ERR_PERM);
        CHECK(apfs_volume_setxattr(&w.vol, c.file[i], DECMPFS, strlen(DECMPFS), no_size,
                                   sizeof(no_size), 0, ++w.time) == APFS_ERR_PERM);
        CHECK(apfs_volume_stat(&w.vol, c.file[i], &info) == APFS_ERR_OK && info.size == size);
        if (rnd(2) == 0)
            CHECK(commit(&w) == APFS_ERR_OK);
        do
            REPEAT(&w, rc, apfs_volume_expand(&w.vol, c.file[i], &state, ++w.time));
        while (rc == APFS_ERR_OK && state.hidden != 0);
        CHECK(rc == APFS_ERR_OK);
        now = contents(&w, c.file[i], &again);
        CHECK(again == size && memcmp(was, now, (size_t)size) == 0);
        CHECK(apfs_volume_stat(&w.vol, c.file[i], &info) == APFS_ERR_OK && info.bsd_flags == 0);
        CHECK(!xattr_there(&w, c.file[i], "com.apple.decmpfs"));
        CHECK(!xattr_there(&w, c.file[i], "com.apple.ResourceFork"));
        bytes += size;
        free(was);
        free(now);
        CHECK(commit(&w) == APFS_ERR_OK);
    }
    if (c.n != 0 && failures == 0) {
        /* A header with a size that no file has does not make a file compressed: it would be one
         * that nobody can look at, open or remove. */
        struct apfs_file_change change = {.set = APFS_SET_FLAGS, .bsd_flags = COMPRESSED};

        REPEAT(&w, rc, apfs_volume_truncate(&w.vol, c.file[0], 0, ++w.time));
        CHECK(rc == APFS_ERR_OK);
        REPEAT(&w, rc,
               apfs_volume_setxattr(&w.vol, c.file[0], DECMPFS, strlen(DECMPFS), no_size,
                                    sizeof(no_size), 0, ++w.time));
        CHECK(rc == APFS_ERR_OK);
        REPEAT(&w, rc, apfs_volume_setattr(&w.vol, c.file[0], &change));
        CHECK(rc == APFS_ERR_OK && apfs_volume_stat(&w.vol, c.file[0], &info) == APFS_ERR_OK &&
              info.size == 0 && info.bsd_flags == 0);
        REPEAT(&w, rc,
               apfs_volume_removexattr(&w.vol, c.file[0], DECMPFS, strlen(DECMPFS), ++w.time));
        CHECK(rc == APFS_ERR_OK && commit(&w) == APFS_ERR_OK);
        /* A fork is written where it is or where it ends, and not further on. */
        CHECK(apfs_volume_write_fork(&w.vol, c.file[0], 1, no_size, 5, ++w.time) == APFS_ERR_RANGE);
        REPEAT(&w, rc, apfs_volume_write_fork(&w.vol, c.file[0], 0, no_size, 5, ++w.time));
        CHECK(rc == APFS_ERR_OK);
        CHECK(apfs_volume_write_fork(&w.vol, c.file[0], 6, no_size, 5, ++w.time) == APFS_ERR_RANGE);
        REPEAT(&w, rc, apfs_volume_write_fork(&w.vol, c.file[0], 5, no_size, 5, ++w.time));
        CHECK(rc == APFS_ERR_OK && commit(&w) == APFS_ERR_OK);
    }
    CHECK(work_recover(&w) == APFS_ERR_OK && commit(&w) == APFS_ERR_OK);
    CHECK(work_close(&w) == APFS_ERR_OK);
    if (c.n != 0 && failures == 0)
        fork_with_a_hole(&d, c.file[0]);
    printf("files expand: %u files, %llu bytes: %ld checks passed, %d failed\n", i,
           (unsigned long long)bytes, checks - failures, failures);
    disk_free(&d);
    inspector_free(g_inspector);
}

/* ---- speed ---- */

static double seconds(void)
{
    struct timespec t;

    clock_gettime(CLOCK_MONOTONIC, &t);
    return (double)t.tv_sec + (double)t.tv_nsec / 1e9;
}

static void go_on(struct workload *w)
{
    if (apfs_container_due(w->c))
        CHECK(apfs_container_commit(w->c) == APFS_ERR_OK);
}

enum step { MAKE, WRITE, LOOK, REMOVE, EXTENTS, OVERWRITE, PUNCH, TRUNCATE, STEPS };

/* The time for n of each. The same is done with fewer first: when each takes the same time, the
   two are as far apart as the numbers. */
static void time_steps(struct workload *w, long n, double out[STEPS])
{
    const struct apfs_new_file file = {.mode = 0100644, .time = 1};
    char name[32];
    uint64_t *ino = calloc((size_t)n, sizeof(*ino));
    uint64_t one = 0;
    uint64_t left;
    uint64_t length;
    size_t done;
    double from;
    long i;
    int rc = APFS_ERR_OK;

    if (ino == NULL)
        exit(2);
    fill(BLOCK);
    from = seconds();
    for (i = 0; i < n && rc == APFS_ERR_OK; i++, go_on(w)) {
        const int len = snprintf(name, sizeof(name), "f%ld", i);

        REPEAT(w, rc, apfs_volume_make(&w->vol, 2, name, (size_t)len, &file, &ino[i]));
    }
    CHECK(rc == APFS_ERR_OK && commit(w) == APFS_ERR_OK);
    out[MAKE] = seconds() - from;
    from = seconds();
    for (i = 0; i < n && rc == APFS_ERR_OK; i++, go_on(w))
        REPEAT(w, rc, apfs_volume_write(&w->vol, ino[i], 0, g_data, BLOCK, 2, &done));
    CHECK(rc == APFS_ERR_OK && commit(w) == APFS_ERR_OK);
    out[WRITE] = seconds() - from;
    from = seconds();
    for (i = 0; i < n && rc == APFS_ERR_OK; i++) {
        const int len = snprintf(name, sizeof(name), "f%ld", rnd((uint32_t)n) + 0L);
        struct apfs_file_info info;
        struct apfs_drec d;

        rc = apfs_volume_lookup(&w->vol, 2, (const uint8_t *)name, (size_t)len, &d);
        if (rc == APFS_ERR_OK)
            rc = apfs_volume_stat(&w->vol, d.file_id, &info);
    }
    CHECK(rc == APFS_ERR_OK);
    out[LOOK] = seconds() - from;
    from = seconds();
    for (i = 0; i < n && rc == APFS_ERR_OK; i++, go_on(w)) {
        const int len = snprintf(name, sizeof(name), "f%ld", i);

        REPEAT(w, rc, apfs_volume_unlink(&w->vol, 2, name, (size_t)len, 0, 3, &left));
    }
    CHECK(rc == APFS_ERR_OK && commit(w) == APFS_ERR_OK);
    out[REMOVE] = seconds() - from;

    /* One file whose every second block is a hole. */
    from = seconds();
    REPEAT(w, rc, apfs_volume_make(&w->vol, 2, "one", 3, &file, &one));
    for (i = 0; i < n && rc == APFS_ERR_OK; i++, go_on(w))
        REPEAT(w, rc,
               apfs_volume_write(&w->vol, one, (uint64_t)i * 2u * BLOCK, g_data, BLOCK, 2, &done));
    CHECK(rc == APFS_ERR_OK && commit(w) == APFS_ERR_OK);
    out[EXTENTS] = seconds() - from;
    from = seconds();
    for (i = 0; i < n && rc == APFS_ERR_OK; i++, go_on(w))
        REPEAT(w, rc,
               apfs_volume_write(&w->vol, one, (uint64_t)rnd((uint32_t)n) * 2u * BLOCK, g_data,
                                 BLOCK, 2, &done));
    CHECK(rc == APFS_ERR_OK && commit(w) == APFS_ERR_OK);
    out[OVERWRITE] = seconds() - from;
    from = seconds();
    length = (uint64_t)n * 2u * BLOCK;
    REPEAT(w, rc, apfs_volume_punch(&w->vol, one, 0, length / 2u / BLOCK * BLOCK));
    CHECK(rc == APFS_ERR_OK && commit(w) == APFS_ERR_OK);
    out[PUNCH] = seconds() - from;
    from = seconds();
    REPEAT(w, rc, apfs_volume_truncate(&w->vol, one, 0, 4));
    CHECK(rc == APFS_ERR_OK && commit(w) == APFS_ERR_OK);
    out[TRUNCATE] = seconds() - from;
    REPEAT(w, rc, apfs_volume_unlink(&w->vol, 2, "one", 3, 0, 5, &left));
    CHECK(rc == APFS_ERR_OK && commit(w) == APFS_ERR_OK);
    free(ino);
}

static void test_speed(const char *path, long n)
{
    static const char *const names[STEPS] = {"create",  "write 4 KiB", "look up", "delete",
                                             "extents", "overwrite",   "punch",   "truncate"};
    struct disk d = disk_load(path);
    struct workload w = {.disk = &d, .device = host_on(&d), .cache = 8192};
    double few[STEPS];
    double many[STEPS];
    double from;
    int i;

    CHECK(work_open(&w) == APFS_ERR_OK);
    if (w.c == NULL)
        return;
    time_steps(&w, n / 8, few);
    time_steps(&w, n, many);
    from = seconds();
    CHECK(work_close(&w) == APFS_ERR_OK);
    for (i = 0; i < STEPS; i++) {
        printf("files speed: %-11s %7.0f in a second with %ld, %7.0f with %ld\n", names[i],
               (double)(n / 8) / few[i], n / 8, (double)n / many[i], n);
        /* Eight times as many take eight times as long; trees grow, and clocks are not exact. */
        CHECK(many[i] < 0.05 || many[i] < few[i] * 8 * 4);
    }
    printf("files speed: unmount %.3f s: %ld checks passed, %d failed\n", seconds() - from,
           checks - failures, failures);
    disk_free(&d);
}

/* ---- promises of blocks ---- */

#define PIECES 512u /* of a file with holes: one block each, and a hole before each */
#define VOLUMES 10u
#define SHARED 16384u /* blocks that they have together */

/* A volume of the container, and the file that it is filling. */
struct side {
    struct apfs_volume *vol;
    uint64_t ino;
    uint32_t in_file;
    long files;
    int full;
};

struct piece {
    struct side *side;
    uint64_t ino;
    uint64_t offset;
};

enum order { FORWARDS, BACKWARDS, ANYHOW, ORDERS };

/* Gives every promised piece its blocks, as a mount does at a sync. */
static long keep_promises(struct workload *w, struct piece *p, long n, enum order order)
{
    struct apfs_extent x;
    long refused = 0;
    long i;
    int fresh;
    int rc;

    for (i = n - 1; order == ANYHOW && i > 0; i--) {
        const long j = (long)rnd((uint32_t)i + 1u);
        const struct piece t = p[i];

        p[i] = p[j];
        p[j] = t;
    }
    for (i = 0; i < n; i++, go_on(w)) {
        const struct piece *at = &p[order == BACKWARDS ? n - 1 - i : i];

        REPEAT(w, rc,
               apfs_volume_allocate(at->side->vol, at->ino, at->offset, BLOCK, at->offset + BLOCK,
                                    1, &x, &fresh));
        CHECK(rc == APFS_ERR_OK || rc == APFS_ERR_NOSPACE);
        if (rc != APFS_ERR_OK) {
            apfs_volume_unreserve(at->side->vol, 1);
            refused++;
        }
    }
    return refused;
}

/*
 * Files of so many pieces in each of the volumes, in turn, until not one more block is promised to
 * any. The promises are kept when there are `most` of them, or when no more are given, and then it
 * goes on. Each has to be kept, and all that was made can be deleted on the full container, which
 * then takes as much again. They have `blocks` to share.
 *
 * So many empty files are there before, and get a size when all promises are given. That is no
 * promise of blocks, but it makes their inodes larger: it may be refused, and may not take what
 * was promised.
 */
static void fill_by_promises(struct workload *w, struct side *sides, uint32_t volumes,
                             uint64_t blocks, uint32_t pieces, long most, enum order order,
                             long empty)
{
    const struct apfs_new_file file = {.mode = 0100644, .time = 1};
    uint64_t *grows = calloc((size_t)empty + 1u, sizeof(*grows));
    long grown = 0;
    struct piece *p = calloc((size_t)blocks, sizeof(*p));
    struct apfs_space space;
    char name[32];
    uint64_t left;
    long outstanding = 0;
    long kept = 0;
    long refused = 0;
    uint32_t turn = 0;
    uint32_t full = 0;
    uint32_t v;
    long i;
    int done = 0;
    int rc = APFS_ERR_OK;

    if (p == NULL || grows == NULL)
        exit(2);
    for (i = 0; i < empty; i++, go_on(w)) {
        const int len = snprintf(name, sizeof(name), "g%ld", i);

        REPEAT(w, rc, apfs_volume_make(sides[0].vol, 2, name, (size_t)len, &file, &grows[i]));
        CHECK(rc == APFS_ERR_OK);
    }
    for (v = 0; v < volumes; v++) {
        sides[v].files = 0;
        sides[v].in_file = pieces;
        sides[v].full = 0;
    }
    while (!done) {
        struct side *side = &sides[turn++ % volumes];

        if (full < volumes && side->full)
            continue;
        rc = full < volumes ? APFS_ERR_OK : APFS_ERR_NOSPACE;
        if (rc == APFS_ERR_OK && side->in_file == pieces) {
            const int len = snprintf(name, sizeof(name), "p%ld", side->files);

            REPEAT(w, rc, apfs_volume_make(side->vol, 2, name, (size_t)len, &file, &side->ino));
            if (rc == APFS_ERR_OK) {
                side->files++;
                side->in_file = 0;
            }
        }
        if (rc == APFS_ERR_OK)
            rc = apfs_volume_reserve(side->vol, 1);
        if (rc == APFS_ERR_OK) {
            p[outstanding++] =
                (struct piece){side, side->ino, (2u * side->in_file++ + 1u) * (uint64_t)BLOCK};
            if (outstanding < most)
                continue;
        }
        CHECK(rc == APFS_ERR_OK || rc == APFS_ERR_NOSPACE);
        if (rc != APFS_ERR_OK && full < volumes) {
            side->full = 1;
            if (++full < volumes)
                continue;
        }
        done = outstanding == 0;
        for (i = 0; rc != APFS_ERR_OK && i < empty && grows[i] != 0; i++, go_on(w)) {
            REPEAT(w, rc, apfs_volume_truncate(sides[0].vol, grows[i], 3u * BLOCK, 2));
            CHECK(rc == APFS_ERR_OK || rc == APFS_ERR_NOSPACE);
            grown += rc == APFS_ERR_OK;
            grows[i] = 0;
            rc = APFS_ERR_NOSPACE;
        }
        refused += keep_promises(w, p, outstanding, order);
        kept += outstanding;
        outstanding = 0;
        CHECK(refused == 0);
        if (refused != 0)
            break;
        for (v = 0, full = 0; v < volumes; v++)
            sides[v].full = 0;
    }
    CHECK(commit(w) == APFS_ERR_OK && apfs_volume_space(sides[0].vol, &space) == APFS_ERR_OK);
    printf("files promises: %u volumes, %u to a file, %ld at once, order %d: %ld kept, %ld not, "
           "%llu blocks free then, %ld of %ld empty files grew\n",
           volumes, pieces, most, (int)order, kept, refused, (unsigned long long)space.free, grown,
           empty);
    for (i = 0; i < empty; i++, go_on(w)) {
        const int len = snprintf(name, sizeof(name), "g%ld", i);

        REPEAT(w, rc, apfs_volume_unlink(sides[0].vol, 2, name, (size_t)len, 0, 3, &left));
        if (rc == APFS_ERR_OK && left != 0)
            REPEAT(w, rc, apfs_volume_reap(sides[0].vol, left));
        CHECK(rc == APFS_ERR_OK);
    }
    for (v = 0; v < volumes; v++) {
        for (i = 0; i < sides[v].files; i++, go_on(w)) {
            const int len = snprintf(name, sizeof(name), "p%ld", i);

            REPEAT(w, rc, apfs_volume_unlink(sides[v].vol, 2, name, (size_t)len, 0, 3, &left));
            if (rc == APFS_ERR_OK && left != 0)
                REPEAT(w, rc, apfs_volume_reap(sides[v].vol, left));
            CHECK(rc == APFS_ERR_OK);
        }
    }
    CHECK(commit(w) == APFS_ERR_OK);
    judge(w);
    CHECK((uint64_t)kept > (blocks - (uint64_t)empty / 8u) / 4u * 3u && (uint64_t)kept <= blocks);
    free(grows);
    free(p);
}

/*
 * A container that may hold so many volumes has 512 MiB for each (probes B.7). It is made here, in
 * memory that nothing touches but what is written, and all but `room` blocks of it go to one file
 * of the first volume.
 */
static struct disk many_volumes(uint32_t volumes, uint64_t room)
{
    const struct apfs_container_options made = {
        .block_size = BLOCK, .blocks = volumes * (512ull << 20) / BLOCK, .uuid = {0x4d}};
    const struct apfs_new_file file = {.mode = 0100644, .time = 1};
    struct disk d = {.blocks = made.blocks, .image = calloc((size_t)made.blocks, BLOCK)};
    struct workload w = {.disk = &d, .device = host_on(&d), .cache = 8192};
    struct apfs_writer *writer = NULL;
    struct apfs_txn *t = NULL;
    struct apfs_space space;
    uint64_t ino;
    uint32_t index;
    uint32_t i;
    int rc;

    if (d.image == NULL)
        exit(2);
    rc = apfs_container_create(&w.device, &made, &writer);
    /* A transaction takes one. */
    for (i = 0; rc == APFS_ERR_OK && i < volumes; i++) {
        char name[16];
        struct apfs_volume_options options = {
            .name = name, .formatted_by = "files", .mode = 0755, .time = 1};

        snprintf(name, sizeof(name), "side %u", i);
        memset(options.uuid, (int)(i + 1u), sizeof(options.uuid));
        rc = apfs_txn_begin(writer, &t);
        if (rc == APFS_ERR_OK)
            rc = apfs_volume_create(t, &options, &index);
        if (rc == APFS_ERR_OK)
            rc = apfs_txn_commit(t);
    }
    if (rc == APFS_ERR_OK)
        rc = apfs_writer_write_block0(writer);
    CHECK(rc == APFS_ERR_OK);
    if (writer != NULL)
        apfs_writer_close(writer);
    CHECK(work_open(&w) == APFS_ERR_OK);
    if (w.c == NULL)
        exit(2);
    CHECK(apfs_volume_space(&w.vol, &space) == APFS_ERR_OK && space.free > room);
    REPEAT(&w, rc, apfs_volume_make(&w.vol, 2, "ballast", 7, &file, &ino));
    CHECK(rc == APFS_ERR_OK);
    REPEAT(&w, rc, apfs_volume_preallocate(&w.vol, ino, (space.free - room) * BLOCK, 1));
    CHECK(rc == APFS_ERR_OK);
    CHECK(work_close(&w) == APFS_ERR_OK);
    return d;
}

static void test_promises(const char *path)
{
    static const struct {
        uint32_t pieces;
        long most;
        enum order order;
    } rounds[] = {
        {1, 1000000, FORWARDS},      {1, 500, FORWARDS},        {1, 1000000, ANYHOW},
        {PIECES, 1000000, FORWARDS}, {PIECES, 1000000, ANYHOW}, {PIECES, 1000000, BACKWARDS},
        {PIECES, 700, BACKWARDS},    {1, 1000000, FORWARDS},
    };
    struct disk d = disk_load(path);
    struct workload w = {.disk = &d, .device = host_on(&d), .cache = 8192};
    struct apfs_volume others[VOLUMES];
    struct side sides[VOLUMES] = {{.vol = &w.vol}};
    uint32_t i;

    g_inspector = inspector_new(d.blocks);
    CHECK(work_open(&w) == APFS_ERR_OK);
    if (w.c == NULL)
        return;
    for (i = 0; i < sizeof(rounds) / sizeof(rounds[0]); i++)
        fill_by_promises(&w, sides, 1, d.blocks, rounds[i].pieces, rounds[i].most, rounds[i].order,
                         0);
    /* A quota is a full volume too. */
    w.vol.info.quota_count = d.blocks / 2u;
    fill_by_promises(&w, sides, 1, d.blocks / 2u, 1, 1000000, FORWARDS, 0);
    fill_by_promises(&w, sides, 1, d.blocks / 2u, PIECES, 1000000, ANYHOW, 0);
    w.vol.info.quota_count = 0;
    fill_by_promises(&w, sides, 1, d.blocks, PIECES, 1000000, ANYHOW, 40000);
    fill_by_promises(&w, sides, 1, d.blocks, 1, 1000000, FORWARDS, 40000);
    CHECK(work_close(&w) == APFS_ERR_OK);
    inspector_free(g_inspector);
    disk_free(&d);

    /* What one volume is promised, the trees of all the others must not take. */
    d = many_volumes(VOLUMES, SHARED);
    w = (struct workload){.disk = &d, .device = host_on(&d), .cache = 8192};
    g_inspector = inspector_new(d.blocks);
    CHECK(work_open(&w) == APFS_ERR_OK);
    if (w.c == NULL)
        return;
    for (i = 1; i < VOLUMES; i++) {
        CHECK(apfs_volume_attach(w.c, apfs_container_nx(w.c)->fs_oid[i], &others[i]) ==
              APFS_ERR_OK);
        sides[i].vol = &others[i];
    }
    for (i = 0; i < sizeof(rounds) / sizeof(rounds[0]); i++)
        fill_by_promises(&w, sides, VOLUMES, SHARED, rounds[i].pieces, rounds[i].most,
                         rounds[i].order, 0);
    for (i = 1; i < VOLUMES; i++)
        CHECK(apfs_volume_detach(&others[i], ++w.time) == APFS_ERR_OK);
    CHECK(work_close(&w) == APFS_ERR_OK);
    inspector_free(g_inspector);
    printf("files promises: %ld checks passed, %d failed\n", checks - failures, failures);
    disk_free(&d);
}

static int list(const char *path, const char *to)
{
    static struct model model;
    struct disk d = disk_load(path);
    struct apfs_host host = host_on(&d);
    struct apfs_volume vol;
    struct apfs_nx nx;
    int rc;

    memset(&nx, 0, sizeof(nx));
    memset(&vol, 0, sizeof(vol));
    rc = apfs_nx_open(&host, &nx);
    if (rc == APFS_ERR_OK)
        rc = apfs_volume_open(&host, &nx, nx.fs_oid[0], &vol);
    if (rc == APFS_ERR_OK)
        rc = model_load(&model, &vol);
    if (rc != APFS_ERR_OK) {
        fprintf(stderr, "%s: error %d\n", path, rc);
        return 1;
    }
    rc = listing_write(&model, to);
    model_free(&model);
    apfs_volume_close(&vol);
    disk_free(&d);
    return rc;
}

/* A name of 255 units, and the same one spelled with 256: it is the file that is there. A new name
   of 256 units is too long. Neither call changes anything. */
static void test_spellings(const char *path)
{
    struct disk d = disk_load(path);
    struct workload w = {.disk = &d, .device = host_on(&d), .cache = 200};
    const struct apfs_new_file file = {.mode = 0100644, .time = 1800000000000000000u};
    const uint64_t root = 2;
    const size_t size = (size_t)d.blocks * BLOCK;
    uint8_t *before = malloc(size);
    char composed[256] = "\xc3\xa9";
    char apart[257] = "e\xcc\x81";
    uint64_t ino = 0;
    uint64_t other = 0;
    int rc;

    if (before == NULL)
        exit(2);
    memset(composed + 2, 'x', 254);
    memset(apart + 3, 'x', 254);
    w.time = file.time;
    CHECK(work_open(&w) == APFS_ERR_OK);
    if (w.c == NULL)
        exit(1);
    REPEAT(&w, rc, apfs_volume_make(&w.vol, root, composed, 256, &file, &ino));
    CHECK(rc == APFS_ERR_OK && ino != 0 && commit(&w) == APFS_ERR_OK);
    memcpy(before, d.image, size);
    CHECK(apfs_volume_make(&w.vol, root, apart, 257, &file, &other) == APFS_ERR_EXIST);
    apart[256] = 'y';
    CHECK(apfs_volume_make(&w.vol, root, apart, 257, &file, &other) == APFS_ERR_NAMETOOLONG);
    CHECK(other == 0 && commit(&w) == APFS_ERR_OK);
    CHECK(memcmp(before, d.image, size) == 0);
    CHECK(work_close(&w) == APFS_ERR_OK);
    free(before);
    disk_free(&d);
}

int main(int argc, char **argv)
{
    const char *seed = getenv("FILES_SEED");
    const char *what = argc > 2 ? argv[1] : "";
    const long n = argc > 3 ? strtol(argv[3], NULL, 10) : 0;

    if (seed != NULL)
        g_seed += strtoull(seed, NULL, 10) * 0x2545f4914f6cdd1du;
    if (argc == 4 && strcmp(what, "list") == 0)
        return list(argv[2], argv[3]);
    if (argc == 4 && strcmp(what, "compare") == 0)
        return listing_compare(argv[2], argv[3]);
    if (argc == 4 && strcmp(what, "model") == 0) {
        const uint64_t operations = g_seed;

        test_spellings(argv[2]);
        g_seed = operations;
        run(argv[2], n, NULL);
    }
    else if (argc == 5 && strcmp(what, "save") == 0) {
        run(argv[2], n, argv[4]);
    }
    else if (argc == 4 && strcmp(what, "cuts") == 0) {
        test_cuts(argv[2], n);
    }
    else if (argc == 4 && strcmp(what, "storm") == 0) {
        test_storm(argv[2], n);
    }
    else if (argc == 4 && strcmp(what, "faults") == 0) {
        test_faults(argv[2], n);
    }
    else if (argc == 4 && strcmp(what, "speed") == 0) {
        test_speed(argv[2], n);
    }
    else if (argc == 3 && strcmp(what, "promises") == 0) {
        test_promises(argv[2]);
    }
    else if (argc == 3 && strcmp(what, "expand") == 0) {
        test_expand(argv[2]);
    }
    else {
        fprintf(stderr, "usage: files model|cuts|storm|faults|speed <image> <number>\n"
                        "       files save <image> <operations> <out>\n"
                        "       files expand|promises <image>\n"
                        "       files list <image> <listing>\n"
                        "       files compare <listing> <directory>\n");
        return 2;
    }
    return failures != 0;
}
