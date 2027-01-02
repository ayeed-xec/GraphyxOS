/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */
/*
 * Fuzzing behind the checksums. The input is a list of patches to a sound image, which APFS_IMAGE
 * names; every patched object gets a good checksum again, so that the values themselves reach the
 * code. The reader walks the first volume and reads what a mount would: names, inodes, attributes
 * and contents. Then a writer opens the container, changes it, commits
 * and opens it again. Then the volume is opened for writing and its files are changed. Whatever the
 * patches say, nothing may crash, hang or leak, and a container that takes a commit has to open
 * afterwards, and the library holds no more memory than a few times the image.
 *
 * A patch is 8 bytes: object (2), offset (2), length less one (1, up to 4 values), 3 bytes used
 * as the value, repeated.
 */

#include <apfs/apfs.h>
#include <apfs/edit.h>
#include <apfs/hash.h>
#include <apfs/txn.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define BLOCK 4096u
#define PATCHES 32u
#define LEAVES 4096

#define ROOM 4u /* the memory the library may hold, in images */

int LLVMFuzzerInitialize(int *argc, char ***argv);
int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

/* Inputs that found something once; every run begins with them. */
static const uint8_t g_known[][16] = {
    /* on aged.raw: a block count in the superblock far beyond the image */
    {0x11, 0x99, 0x9a, 0x00, 0x2e, 0x0d, 0x0d, 0x0d, 0x01, 0x38, 0x20, 0x00, 0x05, 0x26, 0x12,
     0x00},
};

static uint8_t *g_base;
static uint64_t g_blocks;
static uint32_t *g_objects; /* the blocks of the image that hold an object */
static uint32_t g_nobjects;
/* What this run changed: for each block 0 or the place of its copy, plus one. */
static uint32_t *g_place;
static uint8_t (*g_copy)[BLOCK];
static uint32_t *g_changed;
static uint32_t g_ncopies;
static uint32_t g_copies_cap;
static long g_live;
static size_t g_held; /* the bytes the library holds */
static size_t g_room;

static uint8_t *change(uint64_t block)
{
    if (g_place[block] == 0) {
        if (g_ncopies == g_copies_cap) {
            g_copies_cap = g_copies_cap == 0 ? 256u : g_copies_cap * 2u;
            g_copy = realloc(g_copy, (size_t)g_copies_cap * BLOCK);
            g_changed = realloc(g_changed, (size_t)g_copies_cap * sizeof(*g_changed));
            if (g_copy == NULL || g_changed == NULL)
                abort();
        }
        memcpy(g_copy[g_ncopies], g_base + block * BLOCK, BLOCK);
        g_changed[g_ncopies++] = (uint32_t)block;
        g_place[block] = g_ncopies;
    }
    return g_copy[g_place[block] - 1u];
}

static int patched_read(void *dev, uint64_t paddr, uint32_t count, void *buf)
{
    uint32_t i;

    (void)dev;
    if (paddr > g_blocks || count > g_blocks - paddr)
        return 1;
    for (i = 0; i < count; i++) {
        const uint32_t at = g_place[paddr + i];

        memcpy((uint8_t *)buf + (size_t)i * BLOCK,
               at != 0 ? g_copy[at - 1u] : g_base + (paddr + i) * BLOCK, BLOCK);
    }
    return 0;
}

static int patched_write(void *dev, uint64_t paddr, uint32_t count, const void *buf)
{
    uint32_t i;

    (void)dev;
    if (paddr > g_blocks || count > g_blocks - paddr)
        return 1;
    for (i = 0; i < count; i++)
        memcpy(change(paddr + i), (const uint8_t *)buf + (size_t)i * BLOCK, BLOCK);
    return 0;
}

static int patched_barrier(void *dev)
{
    (void)dev;
    return 0;
}

/* No count in the image is a reason to hold more memory than a few times the image itself. */
static void *heap_alloc(size_t n)
{
    void *p;

    if (n > g_room - g_held) {
        fprintf(stderr, "fuzz_patch: %zu bytes asked for while %zu are held\n", n, g_held);
        abort();
    }
    p = malloc(n);
    if (p != NULL) {
        g_live++;
        g_held += n;
    }
    return p;
}

static void heap_free(void *p, size_t n)
{
    if (p != NULL) {
        g_live--;
        g_held -= n;
    }
    free(p);
}

static int count_cb(const struct apfs_volume_entry *e, void *arg)
{
    int *left = arg;

    (void)e;
    return --*left <= 0;
}

/* ---- what a mount reads ---- */

#define LOOKS 192 /* entries and attributes looked at in one run */
#define DIRS 16u

struct look {
    const struct apfs_volume *vol;
    uint64_t dir; /* the one that is read */
    uint64_t ino; /* the one whose attributes are listed */
    uint64_t dirs[DIRS];
    uint32_t ndirs;
    int left;
};

static int look_attribute(const char *name, uint32_t len, void *arg)
{
    static uint8_t value[2 * BLOCK];
    struct look *l = arg;
    uint64_t size = 0;
    size_t got = 0;

    if (l->left-- <= 0)
        return 1;
    (void)apfs_volume_getxattr(l->vol, l->ino, name, len, value, sizeof(value), &got);
    (void)apfs_volume_readxattr(l->vol, l->ino, name, len, 1000, value, sizeof(value), &got, &size);
    return 0;
}

/* Everything a lookup, a stat, a listing and a read take from an entry: names, inodes, attributes
 * (a link's target and the header of a compressed file are two of them) and contents. */
static int look_entry(const uint8_t *name, uint32_t len, const struct apfs_drec *d, void *arg)
{
    static uint8_t data[3 * BLOCK];
    static uint8_t stored[APFS_NAME_BYTES];
    struct look *l = arg;
    struct apfs_file_info info;
    struct apfs_extent x;
    struct apfs_drec again = {0};
    struct apfs_link link;
    uint64_t file;
    size_t got = 0;

    if (l->left-- <= 0)
        return 1;
    (void)apfs_volume_lookup_name(l->vol, l->dir, name, len, &again, stored, sizeof(stored));
    (void)apfs_volume_name(l->vol, d->file_id, stored, sizeof(stored), &got);
    (void)apfs_volume_link_from(l->vol, d->file_id, 0, &link, stored, sizeof(stored));
    (void)apfs_volume_link_file(l->vol, again.link, &file);
    if (apfs_volume_stat(l->vol, d->file_id, &info) != APFS_ERR_OK)
        return 0;
    l->ino = d->file_id;
    (void)apfs_volume_listxattr(l->vol, d->file_id, look_attribute, l);
    (void)apfs_volume_read(l->vol, d->file_id, 0, data, sizeof(data), &got);
    if (info.size > sizeof(data))
        (void)apfs_volume_read(l->vol, d->file_id, info.size - BLOCK - 1u, data, sizeof(data),
                               &got);
    (void)apfs_volume_extent(l->vol, info.private_id, 0, &x);
    if ((info.mode & 0170000u) == 0040000u && l->ndirs < DIRS)
        l->dirs[l->ndirs++] = d->file_id;
    return 0;
}

static void look_around(const struct apfs_volume *vol)
{
    struct look l = {.vol = vol, .dirs = {2}, .ndirs = 1, .left = LOOKS};
    uint32_t i;

    for (i = 0; i < l.ndirs && l.left > 0; i++) {
        uint64_t position = 0;
        uint64_t before;

        l.dir = l.dirs[i];
        do {
            before = position;
            if (apfs_volume_readdir(vol, l.dir, &position, look_entry, &l) != APFS_ERR_OK)
                break;
        } while (position != before && l.left > 0);
    }
}

static void read_volume(struct apfs_host *host)
{
    struct apfs_volume vol;
    struct apfs_nx nx;
    int left = LEAVES;

    memset(&vol, 0, sizeof(vol));
    memset(&nx, 0, sizeof(nx));
    if (apfs_nx_open(host, &nx) != APFS_ERR_OK || nx.fs_oid[0] == 0)
        return;
    if (apfs_volume_open(host, &nx, nx.fs_oid[0], &vol) != APFS_ERR_OK)
        return;
    (void)apfs_volume_walk(&vol, count_cb, &left);
    look_around(&vol);
    apfs_volume_close(&vol);
}

static int write_container(struct apfs_host *host)
{
    static uint8_t object[2 * BLOCK];
    struct apfs_writer *w = NULL;
    struct apfs_txn *t = NULL;
    uint64_t oid = 0;
    uint64_t paddr = 0;
    int rc = apfs_writer_open(host, &w);
    int k;

    for (k = 0; k < 3 && rc == APFS_ERR_OK; k++) {
        rc = apfs_txn_begin(w, &t);
        if (rc != APFS_ERR_OK)
            break;
        rc = apfs_txn_alloc(t, 3, 1, &paddr);
        if (rc == APFS_ERR_OK)
            rc = apfs_txn_free(t, paddr + 1u, 1);
        if (rc == APFS_ERR_OK && k == 0)
            rc = apfs_txn_new_oid(t, &oid);
        if (rc == APFS_ERR_OK)
            rc = apfs_txn_set_object(t, oid, sizeof(object), object, NULL);
        if (rc == APFS_ERR_OK && k != 1)
            rc = apfs_txn_commit(t);
        else
            apfs_txn_abort(t);
    }
    apfs_writer_close(w);
    return rc;
}

/* ---- the operations on files ---- */

struct first {
    uint64_t file; /* a file, and a directory, that the volume has */
    uint64_t dir;
    uint8_t name[2][256];
    uint32_t len[2];
    uint32_t n;
};

static int first_entry(const uint8_t *name, uint32_t len, const struct apfs_drec *d, void *arg)
{
    struct first *f = arg;

    if ((d->flags & 15u) == 4)
        f->dir = d->file_id;
    else
        f->file = d->file_id;
    if (f->n < 2 && len <= sizeof(f->name[0])) {
        memcpy(f->name[f->n], name, len);
        f->len[f->n++] = len;
    }
    return f->n == 2 && f->file != 0 && f->dir != 0;
}

/* The error of an operation is of no interest, only that all of them come back. */
static void change_files(struct apfs_container *c, struct apfs_volume *vol, uint32_t seed)
{
    static uint8_t data[5 * BLOCK];
    struct apfs_new_file file = {.mode = 0100644, .time = 5};
    struct apfs_file_change change = {.set = 0xff, .bsd_flags = 0x20, .mode = 0600};
    struct apfs_expansion state = {0};
    struct first f = {.file = 0};
    struct apfs_space space;
    uint64_t made = 0;
    uint64_t left = 0;
    uint64_t ino = 0;
    size_t done;
    uint32_t i;

    (void)apfs_volume_finish_truncations(vol);
    for (i = 0; i < 4 && apfs_volume_next_hidden(vol, ino, &ino) == APFS_ERR_OK; i++)
        (void)apfs_volume_reap(vol, ino);
    (void)apfs_volume_listdir(vol, 2, first_entry, &f);
    for (i = 0; i < 24; i++) {
        const uint64_t at = (uint64_t)(seed >> 8 & 63u) * 1000u;
        const uint64_t target = (seed & 64u) != 0 && made != 0 ? made : f.file;
        const uint64_t dir = (seed & 128u) != 0 && f.dir != 0 ? f.dir : 2;
        char name[16];
        const size_t len = (size_t)snprintf(name, sizeof(name), "new%u", i);
        int rc = APFS_ERR_OK;

        switch (seed % 16u) {
        case 0:
            rc = apfs_volume_make(vol, dir, name, len, &file, &made);
            break;
        case 1:
            rc = apfs_volume_link(vol, target, dir, name, len, 6);
            break;
        case 2:
            rc = apfs_volume_unlink(vol, 2, f.name[0], f.len[0], (seed >> 9) & 1, 7, &left);
            break;
        case 3:
            rc = apfs_volume_rmdir(vol, 2, f.name[1], f.len[1], 0, 7, &left);
            break;
        case 4:
            rc = apfs_volume_rename(vol, 2, f.name[0], f.len[0], dir, name, len, 0, 0, 8, &left);
            break;
        case 5:
            rc = apfs_volume_rename(vol, 2, f.name[0], f.len[0], 2, f.name[1], f.len[1],
                                    seed >> 9 & 1u, 0, 8, &left);
            break;
        case 6:
        case 7:
            rc = apfs_volume_write(vol, target, at, data, seed >> 16 & 0x3fffu, 9, &done);
            break;
        case 8:
            rc = apfs_volume_truncate(vol, target, at, 9);
            break;
        case 9:
            rc = apfs_volume_punch(vol, target, at / 1000u * BLOCK, 3 * BLOCK);
            break;
        case 10:
            rc = apfs_volume_preallocate(vol, target, at + 1u, 0);
            break;
        case 11:
            rc = apfs_volume_setattr(vol, target, &change);
            break;
        case 12:
            rc = apfs_volume_setxattr(vol, target, "org.example", 11, data, seed >> 16 & 0x3fffu, 0,
                                      10);
            break;
        case 13:
            rc = apfs_volume_removexattr(vol, target, "com.apple.ResourceFork", 22, 10);
            break;
        case 14:
            rc = apfs_volume_write_fork(vol, target, at, data, 5000, 10);
            if (rc == APFS_ERR_RANGE)
                rc = apfs_volume_write_fork(vol, target, 0, data, 5000, 10);
            break;
        default:
            rc = apfs_volume_expand(vol, target, &state, 11);
            break;
        }
        if (rc == APFS_ERR_AGAIN || (seed >> 12 & 7u) == 0)
            (void)apfs_container_commit(c);
        (void)apfs_volume_space(vol, &space);
        seed = seed * 1103515245u + 12345u;
        seed ^= seed >> 13;
    }
}

static void write_volume(struct apfs_host *host, uint32_t seed)
{
    const struct apfs_open_options options = {.cache_blocks = 64, .name = "fuzz"};
    struct apfs_container *c = NULL;
    struct apfs_volume vol;

    if (apfs_container_open(host, &options, &c) != APFS_ERR_OK)
        return;
    if (apfs_volume_attach(c, apfs_container_nx(c)->fs_oid[0], &vol) == APFS_ERR_OK) {
        change_files(c, &vol, seed);
        (void)apfs_volume_detach(&vol, 12);
    }
    apfs_container_close(c);
}

int LLVMFuzzerInitialize(int *argc, char ***argv)
{
    const char *path = getenv("APFS_IMAGE");
    FILE *f = path != NULL ? fopen(path, "rb") : NULL;
    long size;
    uint64_t i;

    (void)argc;
    (void)argv;
    if (f == NULL || fseek(f, 0, SEEK_END) != 0 || (size = ftell(f)) <= 0) {
        fprintf(stderr, "fuzz_patch: APFS_IMAGE has to name an image\n");
        exit(2);
    }
    rewind(f);
    g_blocks = (uint64_t)size / BLOCK;
    g_base = malloc((size_t)g_blocks * BLOCK);
    g_objects = malloc((size_t)g_blocks * sizeof(*g_objects));
    g_place = calloc((size_t)g_blocks, sizeof(*g_place));
    if (g_base == NULL || g_objects == NULL || g_place == NULL ||
        fread(g_base, BLOCK, (size_t)g_blocks, f) != g_blocks)
        exit(2);
    fclose(f);
    for (i = 0; i < g_blocks; i++) {
        if (apfs_le64(g_base + i * BLOCK) != 0 &&
            apfs_obj_verify(g_base + i * BLOCK, BLOCK) == APFS_ERR_OK)
            g_objects[g_nobjects++] = (uint32_t)i;
    }
    if (g_nobjects == 0)
        exit(2);
    g_room = (size_t)g_blocks * BLOCK * ROOM;
    for (i = 0; i < sizeof(g_known) / sizeof(g_known[0]); i++)
        LLVMFuzzerTestOneInput(g_known[i], sizeof(g_known[i]));
    return 0;
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    const uint32_t seed = size != 0 ? apfs_crc32c(data, size) : 0;
    struct apfs_host host;
    uint32_t i;

    memset(&host, 0, sizeof(host));
    host.dev = &host;
    host.block_size = BLOCK;
    host.read_blocks = patched_read;
    host.write_blocks = patched_write;
    host.barrier = patched_barrier;
    host.alloc = heap_alloc;
    host.free = heap_free;
    for (i = 0; i < PATCHES && size >= 8u; i++, data += 8, size -= 8) {
        const uint32_t which = apfs_le16(data) % g_nobjects;
        const uint32_t at = 8u + apfs_le16(data + 2) % (BLOCK - 8u);
        const uint32_t n = data[4] % 12u + 1u;
        uint8_t *b = change(g_objects[which]);
        uint32_t k;

        for (k = 0; k < n && at + k < BLOCK; k++)
            b[at + k] = data[5u + k % 3u];
        apfs_put_le64(b, apfs_fletcher64(b, BLOCK));
    }
    read_volume(&host);
    if (write_container(&host) == APFS_ERR_OK) {
        struct apfs_writer *w = NULL;

        if (apfs_writer_open(&host, &w) != APFS_ERR_OK)
            abort();
        apfs_writer_close(w);
    }
    write_volume(&host, seed);
    if (g_live != 0)
        abort();
    for (i = 0; i < g_ncopies; i++)
        g_place[g_changed[i]] = 0;
    g_ncopies = 0;
    return 0;
}

#ifdef APFS_FUZZ_STANDALONE
/* Without libFuzzer: random patches, [rounds] of them from [seed] on. */
int main(int argc, char **argv)
{
    const long rounds = argc > 1 ? strtol(argv[1], NULL, 10) : 2000;
    uint64_t seed = 88172645463325252u + (argc > 2 ? strtoull(argv[2], NULL, 10) << 20 : 0);
    long i;

    LLVMFuzzerInitialize(&argc, &argv);
    for (i = 0; i < rounds; i++) {
        uint8_t patch[32];
        size_t k;

        for (k = 0; k < sizeof(patch); k++) {
            seed ^= seed << 13;
            seed ^= seed >> 7;
            seed ^= seed << 17;
            patch[k] = (uint8_t)(seed >> 32);
        }
        LLVMFuzzerTestOneInput(patch, (size_t)(i % 4 + 1) * 8u);
    }
    return 0;
}
#endif
