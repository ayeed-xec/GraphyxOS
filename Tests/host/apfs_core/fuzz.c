/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include <apfs/apfs.h>
#include <apfs/fs.h>
#include <apfs/inflate.h>
#include <apfs/lzfse.h>
#include <apfs/lzvn.h>
#include <apfs/omap.h>

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define FUZZ_BLOCK 4096u
#define FUZZ_MAX_ENTRIES 256

struct fuzz_dev {
    const uint8_t *img;
    size_t len;
    uint32_t block_size;
};

struct fuzz_walk {
    int seen;
};

static int fuzz_read(void *dev, uint64_t paddr, uint32_t count, void *buf)
{
    struct fuzz_dev *d = (struct fuzz_dev *)dev;
    uint64_t off;
    uint64_t bytes;

    if (d == NULL || buf == NULL || d->block_size != FUZZ_BLOCK)
        return APFS_ERR_INVAL;
    if (count == 0)
        return APFS_ERR_OK;
    if (paddr > UINT64_MAX / FUZZ_BLOCK)
        return APFS_ERR_BOUNDS;
    off = paddr * (uint64_t)FUZZ_BLOCK;
    bytes = (uint64_t)count * (uint64_t)FUZZ_BLOCK;
    if (off > (uint64_t)d->len || bytes > (uint64_t)d->len - off)
        return APFS_ERR_BOUNDS;
    memcpy(buf, d->img + (size_t)off, (size_t)bytes);
    return APFS_ERR_OK;
}

static void *fuzz_alloc(size_t n)
{
    return malloc(n);
}

static void fuzz_free(void *p, size_t n)
{
    (void)n;
    free(p);
}

static uint64_t load_le64(const uint8_t *p)
{
    uint64_t v = 0;
    int i;

    for (i = 7; i >= 0; i--)
        v = (v << 8) | (uint64_t)p[i];
    return v;
}

static int fuzz_vol_cb(const struct apfs_volume_entry *e, void *arg)
{
    struct fuzz_walk *w = (struct fuzz_walk *)arg;

    (void)e;
    w->seen++;
    return w->seen >= FUZZ_MAX_ENTRIES ? 1 : 0;
}

static int fuzz_tree_cb(const struct apfs_btree_entry *e, void *arg)
{
    struct fuzz_walk *w = (struct fuzz_walk *)arg;

    (void)e;
    w->seen++;
    return w->seen >= FUZZ_MAX_ENTRIES ? 1 : 0;
}

static int fuzz_list_cb(const uint8_t *name, uint32_t name_len, const struct apfs_drec *drec,
                        void *arg)
{
    struct fuzz_walk *w = (struct fuzz_walk *)arg;

    (void)name;
    (void)name_len;
    (void)drec;
    w->seen++;
    return w->seen >= FUZZ_MAX_ENTRIES ? 1 : 0;
}

static void fuzz_volume(struct apfs_host *host, const struct apfs_nx *nx, const uint8_t *data,
                        size_t size)
{
    struct apfs_volume vol;
    struct apfs_file_info info;
    struct apfs_drec dr;
    struct fuzz_walk walk;
    uint8_t name[16];
    uint8_t buf[64];
    uint64_t ino;
    size_t name_len;
    size_t n = 0;
    uint64_t whole = 0;

    if (nx->fs_oid[0] == 0)
        return;
    if (apfs_volume_open(host, nx, nx->fs_oid[0], &vol) != APFS_ERR_OK)
        return;
    memset(&walk, 0, sizeof(walk));
    apfs_volume_walk(&vol, fuzz_vol_cb, &walk);
    memset(&walk, 0, sizeof(walk));
    apfs_volume_listdir(&vol, 2, fuzz_list_cb, &walk);
    name_len = size < sizeof(name) ? size : sizeof(name);
    if (name_len > 0) {
        memcpy(name, data, name_len);
        memset(&dr, 0, sizeof(dr));
        apfs_volume_lookup(&vol, 2, name, name_len, &dr);
        apfs_volume_lookup_name(&vol, 2, name, name_len, &dr, buf, sizeof(buf));
    }
    ino = size >= 8 ? load_le64(data) : 2;
    memset(&info, 0, sizeof(info));
    apfs_volume_stat(&vol, ino == 0 ? 2 : ino, &info);
    apfs_volume_stat(&vol, 2, &info);
    apfs_volume_read(&vol, 2, 0, buf, sizeof(buf), &n);
    if (ino != 0 && ino != 2)
        apfs_volume_read(&vol, ino, 0, buf, sizeof(buf), &n);
    apfs_volume_name(&vol, ino == 0 ? 2 : ino, buf, sizeof(buf), &n);
    apfs_volume_readxattr(&vol, ino == 0 ? 2 : ino, "com.apple.fs.symlink", 20, size % 97, buf,
                          sizeof(buf), &n, &whole);
    apfs_nx_free_blocks(nx, &whole);
    apfs_volume_close(&vol);
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    struct apfs_host host;
    struct fuzz_dev dev;
    struct apfs_nx nx;
    struct apfs_omap omap;
    struct apfs_omap_val oval;
    struct apfs_btree tree;
    struct fuzz_walk walk;
    uint64_t seed;
    uint64_t blocks;
    uint64_t pa;
    int rc;

    if (data == NULL || size == 0)
        return 0;
    {
        static uint8_t out[65536];
        static uint64_t scratch[8192];
        size_t got;
        size_t used;

        if (apfs_lzfse_scratch_size() <= sizeof(scratch))
            apfs_lzfse_decode(data, size, out, sizeof(out), &got, scratch);
        apfs_lzvn_decode(data, size, out, sizeof(out), &got);
        apfs_zlib_decode(data, size, out, sizeof(out), &got);
        apfs_inflate_raw(data, size, out, sizeof(out), &got, &used);
    }
    if (size >= 32)
        apfs_obj_verify(data, size < FUZZ_BLOCK ? (size & ~(size_t)3u) : FUZZ_BLOCK);
    memset(&host, 0, sizeof(host));
    dev.img = data;
    dev.len = size;
    dev.block_size = FUZZ_BLOCK;
    host.dev = &dev;
    host.read_blocks = fuzz_read;
    host.alloc = fuzz_alloc;
    host.free = fuzz_free;

    memset(&nx, 0, sizeof(nx));
    rc = apfs_nx_open(&host, &nx);
    if (rc == APFS_ERR_OK) {
        if (nx.omap_oid != 0 && nx.block_count > 0 &&
            apfs_omap_open(&host, nx.block_size, nx.block_count, nx.omap_oid, &omap) ==
                APFS_ERR_OK) {
            uint32_t i;
            for (i = 0; i < nx.max_fs && i < APFS_NX_MAX_FILE_SYSTEMS; i++) {
                if (nx.fs_oid[i] != 0) {
                    memset(&oval, 0, sizeof(oval));
                    apfs_omap_lookup(&omap, nx.fs_oid[i], nx.xid, &oval);
                }
            }
        }
        fuzz_volume(&host, &nx, data, size);
    }

    blocks = (uint64_t)(size / FUZZ_BLOCK) + 1;
    seed = size >= 8 ? load_le64(data) : 0;
    pa = seed % blocks;
    memset(&tree, 0, sizeof(tree));
    if (apfs_btree_open(&host, FUZZ_BLOCK, blocks, pa, (uint32_t)((seed >> 40) & 0x1fu), &tree) ==
        APFS_ERR_OK) {
        memset(&walk, 0, sizeof(walk));
        apfs_btree_walk(&tree, fuzz_tree_cb, &walk);
    }
    return 0;
}

#ifdef APFS_FUZZ_STANDALONE
static uint8_t *read_seed(const char *path, size_t *len_out)
{
    FILE *f = fopen(path, "rb");
    long sz;
    uint8_t *buf;

    if (f == NULL)
        return NULL;
    if (fseek(f, 0, SEEK_END) != 0) {
        fclose(f);
        return NULL;
    }
    sz = ftell(f);
    if (sz <= 0 || fseek(f, 0, SEEK_SET) != 0) {
        fclose(f);
        return NULL;
    }
    buf = malloc((size_t)sz);
    if (buf == NULL) {
        fclose(f);
        return NULL;
    }
    if (fread(buf, 1, (size_t)sz, f) != (size_t)sz) {
        free(buf);
        fclose(f);
        return NULL;
    }
    fclose(f);
    *len_out = (size_t)sz;
    return buf;
}

int main(int argc, char **argv)
{
    int i;

    for (i = 1; i < argc; i++) {
        size_t len = 0;
        uint8_t *buf = read_seed(argv[i], &len);
        if (buf == NULL) {
            fprintf(stderr, "fuzz_standalone: cannot read %s\n", argv[i]);
            return 1;
        }
        LLVMFuzzerTestOneInput(buf, len);
        free(buf);
    }
    return 0;
}
#endif
