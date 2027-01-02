/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include <apfs/apfs.h>
#include <apfs/fs.h>
#include <apfs/hash.h>
#include <apfs/lzvn.h>
#include <apfs/omap.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define ROOT_DIR_INO 2ull

static int passed;
static int failed;

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (cond) {                                                                                \
            passed++;                                                                              \
        }                                                                                          \
        else {                                                                                     \
            failed++;                                                                              \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);                        \
        }                                                                                          \
    } while (0)

static void put_le32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xffu);
    p[1] = (uint8_t)((v >> 8) & 0xffu);
    p[2] = (uint8_t)((v >> 16) & 0xffu);
    p[3] = (uint8_t)((v >> 24) & 0xffu);
}

static void put_le64(uint8_t *p, uint64_t v)
{
    put_le32(p, (uint32_t)(v & 0xffffffffull));
    put_le32(p + 4, (uint32_t)(v >> 32));
}

static uint64_t ref_fletcher(const uint8_t *data, size_t len)
{
    uint64_t a = 0;
    uint64_t b = 0;
    uint64_t c1;
    uint64_t c2;
    size_t i;

    if (len == 8)
        return 0;
    for (i = 8; i + 4 <= len; i += 4) {
        uint32_t w = (uint32_t)data[i] | ((uint32_t)data[i + 1] << 8) |
                     ((uint32_t)data[i + 2] << 16) | ((uint32_t)data[i + 3] << 24);
        a = (a + (uint64_t)w) % 0xffffffffull;
        b = (b + a) % 0xffffffffull;
    }
    c1 = 0xffffffffull - (a + b) % 0xffffffffull;
    if (c1 == 0)
        c1 = 0xffffffffull;
    c2 = 0xffffffffull - (a + c1) % 0xffffffffull;
    if (c2 == 0)
        c2 = 0xffffffffull;
    return (c2 << 32) | c1;
}

struct mem_dev {
    const uint8_t *img;
    size_t len;
    uint32_t block_size;
};

static int mem_read(void *dev, uint64_t paddr, uint32_t count, void *buf)
{
    struct mem_dev *d = (struct mem_dev *)dev;
    uint64_t off;
    uint64_t bytes;

    if (d == NULL || buf == NULL || d->block_size == 0)
        return APFS_ERR_INVAL;
    if (count == 0)
        return APFS_ERR_OK;
    if (paddr > UINT64_MAX / d->block_size)
        return APFS_ERR_BOUNDS;
    off = paddr * (uint64_t)d->block_size;
    bytes = (uint64_t)count * (uint64_t)d->block_size;
    if (off > (uint64_t)d->len || bytes > (uint64_t)d->len - off)
        return APFS_ERR_BOUNDS;
    memcpy(buf, d->img + (size_t)off, (size_t)bytes);
    return APFS_ERR_OK;
}

static void *mem_alloc(size_t n)
{
    return malloc(n);
}

static void mem_free(void *p, size_t n)
{
    (void)n;
    free(p);
}

static void mem_host(struct apfs_host *h, struct mem_dev *d, const uint8_t *img, size_t len,
                     uint32_t block_size)
{
    memset(h, 0, sizeof(*h));
    d->img = img;
    d->len = len;
    d->block_size = block_size;
    h->dev = d;
    h->read_blocks = mem_read;
    h->alloc = mem_alloc;
    h->free = mem_free;
}

static void seal_block(uint8_t *blk, size_t len)
{
    memset(blk, 0, 8);
    put_le64(blk, apfs_fletcher64(blk, len));
}

static void make_sb_copy(uint8_t *blk, uint32_t block_size)
{
    memset(blk, 0, block_size);
    put_le64(blk + offsetof(struct apfs_obj_phys, o_oid), APFS_OID_NX_SUPERBLOCK);
    put_le64(blk + offsetof(struct apfs_obj_phys, o_xid), 1);
    put_le32(blk + offsetof(struct apfs_obj_phys, o_type),
             APFS_OBJ_EPHEMERAL | APFS_TYPE_NX_SUPERBLOCK);
    put_le32(blk + offsetof(struct apfs_obj_phys, o_subtype), 0);
    put_le32(blk + offsetof(struct apfs_nx_superblock, nx_magic), APFS_NX_MAGIC_DISK);
    put_le32(blk + offsetof(struct apfs_nx_superblock, nx_block_size), block_size);
    put_le64(blk + offsetof(struct apfs_nx_superblock, nx_block_count), 16);
    put_le64(blk + offsetof(struct apfs_nx_superblock, nx_incompatible_features),
             APFS_NX_INCOMPAT_VERSION2);
    put_le32(blk + offsetof(struct apfs_nx_superblock, nx_xp_desc_blocks), 4);
    put_le64(blk + offsetof(struct apfs_nx_superblock, nx_xp_desc_base), 1);
    put_le32(blk + offsetof(struct apfs_nx_superblock, nx_xp_data_blocks), 4);
    put_le64(blk + offsetof(struct apfs_nx_superblock, nx_xp_data_base), 5);
    put_le64(blk + offsetof(struct apfs_nx_superblock, nx_omap_oid), 0x401);
    put_le32(blk + offsetof(struct apfs_nx_superblock, nx_max_file_systems), 1);
    put_le64(blk + offsetof(struct apfs_nx_superblock, nx_fs_oid), 0x402);
    seal_block(blk, block_size);
}

static void fletcher_tests(void)
{
    uint8_t *zero = calloc(1, 4096);
    uint8_t *tail = calloc(1, 4096);
    uint8_t *pat = malloc(4096);
    uint8_t *flip = malloc(4096);
    size_t i;

    if (zero == NULL || tail == NULL || pat == NULL || flip == NULL) {
        free(zero);
        free(tail);
        free(pat);
        free(flip);
        CHECK(0);
        return;
    }
    put_le32(tail + 4088, 1);
    for (i = 0; i < 4096; i++)
        pat[i] = (uint8_t)((i * 37u + 11u) & 0xffu);
    CHECK(apfs_fletcher64(zero, 4096) == 0xffffffffffffffffull);
    CHECK(apfs_fletcher64(tail, 4096) == 0x00000002fffffffcull);
    CHECK(apfs_fletcher64(pat, 4096) == ref_fletcher(pat, 4096) &&
          apfs_fletcher64(pat, 64) == ref_fletcher(pat, 64));
    {
        uint8_t *ones = malloc(65536);
        if (ones != NULL) {
            memset(ones, 0xff, 65536);
            CHECK(apfs_fletcher64(ones, 65536) == ref_fletcher(ones, 65536));
            for (i = 0; i < 65536; i++)
                ones[i] = (uint8_t)(0xffu - ((i * 13u) & 0x3u));
            CHECK(apfs_fletcher64(ones, 65536) == ref_fletcher(ones, 65536));
            CHECK(apfs_fletcher64(ones, 16388) == ref_fletcher(ones, 16388));
        }
        free(ones);
    }
    CHECK(apfs_fletcher64(NULL, 4096) == 0);
    CHECK(apfs_fletcher64(zero, 4) == 0);
    CHECK(apfs_fletcher64(zero, 8) == 0);
    CHECK(apfs_fletcher64(zero, 10) == 0);
    memcpy(flip, zero, 4096);
    flip[100] ^= 0x01u;
    CHECK(apfs_fletcher64(flip, 4096) != apfs_fletcher64(zero, 4096));

    seal_block(flip, 4096);
    CHECK(apfs_obj_verify(flip, 4096) == APFS_ERR_OK);
    flip[100] ^= 0x01u;
    CHECK(apfs_obj_verify(flip, 4096) == APFS_ERR_CKSUM);
    flip[100] ^= 0x01u;
    flip[2] ^= 0x01u;
    CHECK(apfs_obj_verify(flip, 4096) == APFS_ERR_CKSUM);
    CHECK(apfs_obj_verify(flip, 16) == APFS_ERR_BOUNDS);
    free(zero);
    free(tail);
    free(pat);
    free(flip);
}

static int hash_ok(const char *s, int case_insensitive, uint32_t want)
{
    uint32_t h = 0;
    int rc = apfs_name_hash_utf8((const uint8_t *)s, strlen(s), case_insensitive, &h);

    if (rc != 0 || h != want) {
        fprintf(stderr, "hash(\"%s\", ci=%d) = 0x%06x rc %d, want 0x%06x\n", s, case_insensitive,
                (unsigned)h, rc, (unsigned)want);
        return 0;
    }
    return 1;
}

static int hash_same(const char *a, const char *b, int case_insensitive)
{
    uint32_t ha = 0;
    uint32_t hb = 0;
    int ra = apfs_name_hash_utf8((const uint8_t *)a, strlen(a), case_insensitive, &ha);
    int rb = apfs_name_hash_utf8((const uint8_t *)b, strlen(b), case_insensitive, &hb);

    return ra == 0 && rb == 0 && ha == hb;
}

static void hash_tests(void)
{
    uint32_t h1 = 0;
    uint32_t h2 = 0;
    int r1;
    int r2;

    CHECK(hash_ok("readme.txt", 0, 0x2fe184u));
    CHECK(hash_ok("a", 0, 0x1e55ecu));
    CHECK(hash_ok("", 0, 0x3fffffu));
    CHECK(hash_ok("README.TXT", 1, 0x2fe184u));
    CHECK(hash_ok("A", 1, 0x1e55ecu));
    r1 = apfs_name_hash_utf8((const uint8_t *)"\xc3\xa9", 2, 0, &h1);
    r2 = apfs_name_hash_utf8((const uint8_t *)"e\xcc\x81", 3, 0, &h2);
    CHECK(r1 == 0 && r2 == 0 && h1 == h2);
    r1 = apfs_name_hash_utf8((const uint8_t *)"\xc3\x89", 2, 1, &h1);
    r2 = apfs_name_hash_utf8((const uint8_t *)"\xc3\xa9", 2, 1, &h2);
    CHECK(r1 == 0 && r2 == 0 && h1 == h2);

    /* probes.md L.2: the hash is NFD(fold(NFD(name))), not NFD(fold(name)). */
    CHECK(hash_ok("\xcd\x85\xcd\x8b", 1, 0x231508u));
    CHECK(hash_ok("\xcd\x85\xcd\x8b", 0, 0x027473u));
    CHECK(hash_ok("a\xcd\x85\xcd\x8b", 1, 0x2e1685u));
    CHECK(hash_ok("\xcd\x85\xcd\x8b\xcc\x81", 1, 0x0182a6u));
    CHECK(hash_ok("\xc3\x9f", 1, 0x201e6bu));
    CHECK(hash_ok("\xef\xac\x81", 1, 0x3019cfu));

    /* probes.md L.3: names that are the same, and names that are not. */
    CHECK(hash_same("\xc3\x9f", "\xe1\xba\x9e", 1));
    CHECK(hash_same("\xc3\x9f", "ss", 1));
    CHECK(hash_same("\xef\xac\x81", "fi", 1));
    CHECK(hash_same("\xe2\x84\xaa", "k", 1));
    CHECK(hash_same("\xe2\x84\xa6", "\xcf\x89", 1));
    CHECK(hash_same("\xc2\xb5", "\xce\xbc", 1));
    CHECK(hash_same("\xc4\xb0", "i\xcc\x87", 1));
    CHECK(hash_same("\xe1\x8e\xa0", "\xea\xad\xb0", 1));
    CHECK(hash_same("\xea\x99\x8a", "\xe1\xb2\x88", 1));
    CHECK(hash_same("\xea\xb0\x80", "\xe1\x84\x80\xe1\x85\xa1", 1));
    CHECK(hash_same("\xe1\xbe\xb4", "\xce\xac\xce\xb9", 1));
    CHECK(!hash_same("\xc4\xb1", "i", 1));
    CHECK(!hash_same("\xef\xbc\xa1", "A", 1));
    CHECK(!hash_same("\xe2\x91\xa0", "1", 1));
    CHECK(!hash_same("a", "a\xe2\x80\x8d", 1));
    CHECK(!hash_same("a", "a\xef\xb8\x8f", 1));

    CHECK(apfs_crc32c("123456789", 9) == 0xe3069283u);
    CHECK(apfs_name_hash_utf8(NULL, 0, 0, &h1) == APFS_ERR_INVAL);
    CHECK(apfs_name_hash_utf8((const uint8_t *)"a", 1, 0, NULL) == APFS_ERR_INVAL);
}

static void name_create_tests(void)
{
    char buf[600];
    size_t pos;
    uint32_t h = 0;

    CHECK(apfs_name_create_check(NULL, 0) == APFS_ERR_INVAL);
    CHECK(apfs_name_create_check((const uint8_t *)"", 0) == APFS_ERR_INVAL);
    CHECK(apfs_name_create_check((const uint8_t *)"\0", 1) == APFS_ERR_INVAL);
    CHECK(apfs_name_create_check((const uint8_t *)"\\", 1) == APFS_ERR_OK);
    CHECK(apfs_name_create_check((const uint8_t *)":", 1) == APFS_ERR_OK);
    CHECK(apfs_name_create_check((const uint8_t *)"\n", 1) == APFS_ERR_OK);
    CHECK(apfs_name_create_check((const uint8_t *)"\x7f", 1) == APFS_ERR_OK);
    CHECK(apfs_name_create_check((const uint8_t *)"\xee\x80\x80", 3) == APFS_ERR_OK);

    /* probes.md L.1: assigned in Unicode 16.0 is accepted, 17.0 additions are refused. */
    CHECK(apfs_name_create_check((const uint8_t *)"\xe0\xa2\x97", 3) == APFS_ERR_OK);
    CHECK(apfs_name_create_check((const uint8_t *)"\xe1\xb2\x89", 3) == APFS_ERR_OK);
    CHECK(apfs_name_create_check((const uint8_t *)"\xf0\x90\xb5\x90", 4) == APFS_ERR_OK);
    CHECK(apfs_name_create_check((const uint8_t *)"\xf0\x9e\x97\x90", 4) == APFS_ERR_OK);
    CHECK(apfs_name_create_check((const uint8_t *)"\xe0\xa2\x8f", 3) == APFS_ERR_INVAL);
    CHECK(apfs_name_create_check((const uint8_t *)"\xe0\xb1\x9c", 3) == APFS_ERR_INVAL);
    CHECK(apfs_name_create_check((const uint8_t *)"\xe0\xb3\x9c", 3) == APFS_ERR_INVAL);
    CHECK(apfs_name_create_check((const uint8_t *)"\xe1\xab\x8f", 3) == APFS_ERR_INVAL);
    CHECK(apfs_name_create_check((const uint8_t *)"\xf0\x90\xa5\x80", 4) == APFS_ERR_INVAL);
    CHECK(apfs_name_create_check((const uint8_t *)"\xf0\x91\xad\xa0", 4) == APFS_ERR_INVAL);
    CHECK(apfs_name_create_check((const uint8_t *)"\xf0\x96\xba\xa0", 4) == APFS_ERR_INVAL);
    CHECK(apfs_name_create_check((const uint8_t *)"\xf0\x9e\x9b\x80", 4) == APFS_ERR_INVAL);
    CHECK(apfs_name_create_check((const uint8_t *)"\xef\xb7\x90", 3) == APFS_ERR_INVAL);
    CHECK(apfs_name_create_check((const uint8_t *)"\xef\xbf\xbe", 3) == APFS_ERR_INVAL);
    CHECK(apfs_name_create_check((const uint8_t *)"\xf3\xb0\x80\x80", 4) == APFS_ERR_INVAL);
    CHECK(apfs_name_create_check((const uint8_t *)"\xf4\x8f\xbf\xbd", 4) == APFS_ERR_INVAL);

    /* L.4: bad UTF-8 is EILSEQ, which is APFS_ERR_INVAL in the core. */
    CHECK(apfs_name_create_check((const uint8_t *)"\xc3", 1) == APFS_ERR_INVAL);
    CHECK(apfs_name_create_check((const uint8_t *)"\xc0\xaf", 2) == APFS_ERR_INVAL);
    CHECK(apfs_name_create_check((const uint8_t *)"\xed\xa0\x80", 3) == APFS_ERR_INVAL);
    CHECK(apfs_name_create_check((const uint8_t *)"\xf4\x90\x80\x80", 4) == APFS_ERR_INVAL);
    CHECK(apfs_name_create_check((const uint8_t *)"\x80", 1) == APFS_ERR_INVAL);

    /* Looking up a name does not apply the create rules: it still hashes and is not found. */
    CHECK(apfs_name_hash_utf8((const uint8_t *)"\xe0\xa2\x8f", 3, 1, &h) == APFS_ERR_OK);

    memset(buf, 'x', 255);
    buf[255] = '\0';
    CHECK(apfs_name_create_check((const uint8_t *)buf, 255) == APFS_ERR_OK);
    buf[255] = 'x';
    buf[256] = '\0';
    CHECK(apfs_name_create_check((const uint8_t *)buf, 256) == APFS_ERR_NAMETOOLONG);

    pos = 0;
    for (int i = 0; i < 127; i++) {
        buf[pos++] = 'e';
        buf[pos++] = (char)0xcc;
        buf[pos++] = (char)0x81;
    }
    buf[pos] = '\0';
    CHECK(apfs_name_create_check((const uint8_t *)buf, pos) == APFS_ERR_OK);

    pos = 0;
    for (int i = 0; i < 128; i++) {
        buf[pos++] = 'e';
        buf[pos++] = (char)0xcc;
        buf[pos++] = (char)0x81;
    }
    buf[pos] = '\0';
    CHECK(apfs_name_create_check((const uint8_t *)buf, pos) == APFS_ERR_NAMETOOLONG);

    pos = 0;
    for (int i = 0; i < 255; i++) {
        buf[pos++] = (char)0xce;
        buf[pos++] = (char)0x90;
    }
    buf[pos] = '\0';
    CHECK(apfs_name_create_check((const uint8_t *)buf, pos) == APFS_ERR_OK);

    pos = 0;
    for (int i = 0; i < 127; i++) {
        buf[pos++] = (char)0xf0;
        buf[pos++] = (char)0x9f;
        buf[pos++] = (char)0x98;
        buf[pos++] = (char)0x80;
    }
    buf[pos++] = 'a';
    buf[pos] = '\0';
    CHECK(apfs_name_create_check((const uint8_t *)buf, pos) == APFS_ERR_OK);

    pos = 0;
    for (int i = 0; i < 128; i++) {
        buf[pos++] = (char)0xf0;
        buf[pos++] = (char)0x9f;
        buf[pos++] = (char)0x98;
        buf[pos++] = (char)0x80;
    }
    buf[pos] = '\0';
    CHECK(apfs_name_create_check((const uint8_t *)buf, pos) == APFS_ERR_NAMETOOLONG);
}

static void lzvn_tests(void)
{
    static const uint8_t ok[] = {0xe3, 'a', 'b', 'c', 0x30, 3, 0x06, 0, 0, 0, 0, 0, 0, 0};
    static const uint8_t far[] = {0xe1, 'a', 0x30, 2, 0x06, 0, 0, 0, 0, 0, 0, 0};
    static const uint8_t noend[] = {0xe2, 'x', 'y'};
    static const uint8_t lrg[] = {0xe1, 'z', 0xf0, 4, 0x06, 0, 0, 0, 0, 0, 0, 0};
    uint8_t out[32];
    size_t n = 0;

    CHECK(apfs_lzvn_decode(ok, sizeof(ok), out, sizeof(out), &n) == APFS_ERR_OK && n == 12 &&
          memcmp(out, "abcabcabcabc", 12) == 0);
    CHECK(apfs_lzvn_decode(ok, sizeof(ok), out, 11, &n) == APFS_ERR_CORRUPT);
    CHECK(apfs_lzvn_decode(far, sizeof(far), out, sizeof(out), &n) == APFS_ERR_CORRUPT);
    CHECK(apfs_lzvn_decode(noend, sizeof(noend), out, sizeof(out), &n) == APFS_ERR_CORRUPT);
    CHECK(apfs_lzvn_decode(lrg, sizeof(lrg), out, sizeof(out), &n) == APFS_ERR_CORRUPT);
}

static void nx_reject_tests(void)
{
    uint8_t *img = calloc(16, 4096);
    uint8_t *blk = calloc(1, 4096);
    struct apfs_host host;
    struct mem_dev dev;
    struct apfs_nx nx;

    if (img == NULL || blk == NULL) {
        free(img);
        free(blk);
        CHECK(0);
        return;
    }
    mem_host(&host, &dev, img, 16u * 4096u, 4096);
    CHECK(apfs_nx_open(NULL, &nx) == APFS_ERR_INVAL);
    CHECK(apfs_nx_open(&host, NULL) == APFS_ERR_INVAL);
    host.read_blocks = NULL;
    CHECK(apfs_nx_open(&host, &nx) == APFS_ERR_INVAL);
    mem_host(&host, &dev, img, 16u * 4096u, 4096);
    CHECK(apfs_nx_open(&host, &nx) == APFS_ERR_MAGIC);
    put_le32(img + offsetof(struct apfs_nx_superblock, nx_magic), APFS_NX_MAGIC_DISK);
    CHECK(apfs_nx_open(&host, &nx) == APFS_ERR_CORRUPT);

    make_sb_copy(blk, 4096);
    memcpy(img, blk, 4096);
    CHECK(apfs_nx_open(&host, &nx) == APFS_ERR_CORRUPT);

    make_sb_copy(blk, 4096);
    put_le32(blk + offsetof(struct apfs_nx_superblock, nx_magic), 0x12345678u);
    seal_block(blk, 4096);
    memcpy(img, blk, 4096);
    CHECK(apfs_nx_open(&host, &nx) == APFS_ERR_MAGIC);

    make_sb_copy(blk, 4096);
    blk[64] ^= 0x01u;
    memcpy(img, blk, 4096);
    CHECK(apfs_nx_open(&host, &nx) == APFS_ERR_CKSUM);

    make_sb_copy(blk, 4096);
    put_le32(blk + offsetof(struct apfs_obj_phys, o_type), APFS_OBJ_EPHEMERAL | APFS_TYPE_FS);
    seal_block(blk, 4096);
    memcpy(img, blk, 4096);
    CHECK(apfs_nx_open(&host, &nx) == APFS_ERR_TYPE);

    make_sb_copy(blk, 4096);
    put_le64(blk + offsetof(struct apfs_obj_phys, o_oid), 2);
    seal_block(blk, 4096);
    memcpy(img, blk, 4096);
    CHECK(apfs_nx_open(&host, &nx) == APFS_ERR_TYPE);

    make_sb_copy(blk, 4096);
    put_le32(blk + offsetof(struct apfs_nx_superblock, nx_block_size), 3000);
    seal_block(blk, 4096);
    memcpy(img, blk, 4096);
    CHECK(apfs_nx_open(&host, &nx) == APFS_ERR_CORRUPT);

    {
        /* No version, version 1, a Fusion drive, and a feature nobody has defined. */
        static const uint64_t refused[] = {0, APFS_NX_INCOMPAT_VERSION1,
                                           APFS_NX_INCOMPAT_VERSION2 | APFS_NX_INCOMPAT_FUSION,
                                           APFS_NX_INCOMPAT_VERSION2 | 1ull << 40};

        for (size_t i = 0; i < sizeof(refused) / sizeof(refused[0]); i++) {
            make_sb_copy(blk, 4096);
            put_le64(blk + offsetof(struct apfs_nx_superblock, nx_incompatible_features),
                     refused[i]);
            seal_block(blk, 4096);
            memcpy(img, blk, 4096);
            CHECK(apfs_nx_open(&host, &nx) == APFS_ERR_UNSUPPORTED);
        }
    }

    make_sb_copy(blk, 4096);
    put_le64(blk + offsetof(struct apfs_nx_superblock, nx_block_count), 1);
    seal_block(blk, 4096);
    memcpy(img, blk, 4096);
    CHECK(apfs_nx_open(&host, &nx) == APFS_ERR_BOUNDS);

    make_sb_copy(blk, 4096);
    put_le64(blk + offsetof(struct apfs_nx_superblock, nx_xp_desc_base), 100);
    seal_block(blk, 4096);
    memcpy(img, blk, 4096);
    CHECK(apfs_nx_open(&host, &nx) == APFS_ERR_CORRUPT);

    free(img);
    free(blk);
}

struct walk_counts {
    int inodes;
    int drecs;
    int extents;
    int other;
};

static int count_cb(const struct apfs_volume_entry *e, void *arg)
{
    struct walk_counts *wc = (struct walk_counts *)arg;

    if (e->type == APFS_INODE)
        wc->inodes++;
    else if (e->type == APFS_DIR_REC)
        wc->drecs++;
    else if (e->type == APFS_FILE_EXTENT)
        wc->extents++;
    else
        wc->other++;
    return 0;
}

struct listed {
    char names[16][64];
    uint64_t ids[16];
    int count;
};

static int list_cb(const uint8_t *name, uint32_t name_len, const struct apfs_drec *drec, void *arg)
{
    struct listed *l = (struct listed *)arg;
    size_t n;

    if (l->count >= 16)
        return 1;
    n = name_len < (uint32_t)(sizeof(l->names[0]) - 1) ? (size_t)name_len : sizeof(l->names[0]) - 1;
    memcpy(l->names[l->count], name, n);
    l->names[l->count][n] = '\0';
    l->ids[l->count] = drec->file_id;
    l->count++;
    return 0;
}

static int listed_find(const struct listed *l, const char *name)
{
    int i;

    for (i = 0; i < l->count; i++) {
        if (strcmp(l->names[i], name) == 0)
            return i;
    }
    return -1;
}

static void image_tests(const char *path)
{
    struct apfs_host host;
    struct mem_dev dev;
    struct apfs_nx nx;
    struct apfs_omap comap;
    struct apfs_omap_val oval;
    struct apfs_volume vol;
    struct walk_counts wc;
    struct listed rootl;
    struct listed subl;
    struct apfs_drec dr;
    struct apfs_file_info info;
    struct apfs_file_info subinfo;
    uint8_t buf[64];
    size_t n = 0;
    uint32_t want_hash = 0;
    uint64_t sub_id = 0;
    uint64_t nested_id = 0;
    uint64_t hello_id = 0;
    int ci;
    int idx;
    int rc;
    FILE *f;
    long sz;
    uint8_t *img;

    memset(&nx, 0, sizeof(nx));
    memset(&comap, 0, sizeof(comap));
    memset(&oval, 0, sizeof(oval));
    memset(&vol, 0, sizeof(vol));
    memset(&wc, 0, sizeof(wc));
    memset(&rootl, 0, sizeof(rootl));
    memset(&subl, 0, sizeof(subl));
    memset(&dr, 0, sizeof(dr));
    memset(&info, 0, sizeof(info));
    memset(&subinfo, 0, sizeof(subinfo));

    f = fopen(path, "rb");
    CHECK(f != NULL);
    if (f == NULL)
        return;
    if (fseek(f, 0, SEEK_END) != 0) {
        fclose(f);
        CHECK(0);
        return;
    }
    sz = ftell(f);
    if (sz <= 0 || fseek(f, 0, SEEK_SET) != 0) {
        fclose(f);
        CHECK(0);
        return;
    }
    img = malloc((size_t)sz);
    if (img == NULL) {
        fclose(f);
        CHECK(0);
        return;
    }
    CHECK(fread(img, 1, (size_t)sz, f) == (size_t)sz);
    fclose(f);

    mem_host(&host, &dev, img, (size_t)sz, 4096);
    rc = apfs_nx_open(&host, &nx);
    CHECK(rc == APFS_ERR_OK);
    if (rc != APFS_ERR_OK) {
        free(img);
        return;
    }
    CHECK(nx.block_size == 4096);
    CHECK(nx.xid > 0);
    CHECK(nx.max_fs >= 1);
    CHECK(nx.fs_oid[0] != 0);
    CHECK(nx.omap_oid != 0);
    CHECK(apfs_omap_open(&host, nx.block_size, nx.block_count, nx.omap_oid, &comap) == APFS_ERR_OK);
    rc = apfs_omap_lookup(&comap, nx.fs_oid[0], nx.xid, &oval);
    CHECK(rc == APFS_ERR_OK);
    CHECK(oval.ov_size == 4096);
    CHECK(oval.ov_paddr != 0);
    rc = apfs_volume_open(&host, &nx, nx.fs_oid[0], &vol);
    CHECK(rc == APFS_ERR_OK);
    if (rc != APFS_ERR_OK) {
        free(img);
        return;
    }
    CHECK(apfs_volume_walk(&vol, count_cb, &wc) == APFS_ERR_OK);
    CHECK(wc.inodes > 0);
    CHECK(wc.drecs >= 3);
    CHECK(wc.extents > 0);

    ci = (vol.incompat_flags & APFS_INCOMPAT_CASE_INSENSITIVE) != 0;
    CHECK(ci == 1);
    rc = apfs_volume_lookup(&vol, ROOT_DIR_INO, (const uint8_t *)"hello.txt", 9, &dr);
    CHECK(rc == APFS_ERR_OK);
    CHECK(dr.name_len == 9);
    CHECK(dr.file_id != 0);
    hello_id = dr.file_id;
    CHECK(apfs_name_hash_utf8((const uint8_t *)"hello.txt", 9, ci, &want_hash) == APFS_ERR_OK);
    CHECK(dr.name_hash == want_hash);
    rc = apfs_volume_lookup(&vol, ROOT_DIR_INO, (const uint8_t *)"HELLO.TXT", 9, &dr);
    CHECK(rc == APFS_ERR_OK);
    CHECK(dr.file_id == hello_id);
    CHECK(apfs_volume_lookup(&vol, ROOT_DIR_INO, (const uint8_t *)"nope.txt", 8, &dr) ==
          APFS_ERR_NOTFOUND);
    CHECK(apfs_volume_lookup(&vol, ROOT_DIR_INO, (const uint8_t *)"nested.txt", 10, &dr) ==
          APFS_ERR_NOTFOUND);
    CHECK(apfs_volume_lookup(&vol, ROOT_DIR_INO, (const uint8_t *)"\xe0\xa2\x8f", 3, &dr) ==
          APFS_ERR_NOTFOUND);

    CHECK(apfs_volume_listdir(&vol, ROOT_DIR_INO, list_cb, &rootl) == APFS_ERR_OK);
    idx = listed_find(&rootl, "hello.txt");
    CHECK(idx >= 0);
    if (idx >= 0)
        CHECK(rootl.ids[idx] == hello_id);
    idx = listed_find(&rootl, "sub");
    CHECK(idx >= 0);
    if (idx >= 0)
        sub_id = rootl.ids[idx];
    CHECK(sub_id != 0);
    CHECK(apfs_volume_listdir(&vol, sub_id, list_cb, &subl) == APFS_ERR_OK);
    idx = listed_find(&subl, "nested.txt");
    CHECK(idx >= 0);
    if (idx >= 0)
        nested_id = subl.ids[idx];
    CHECK(nested_id != 0);

    CHECK(apfs_volume_stat(&vol, ROOT_DIR_INO, &info) == APFS_ERR_OK);
    CHECK((info.mode & 0170000u) == 0040000u);
    CHECK(apfs_volume_stat(&vol, hello_id, &info) == APFS_ERR_OK);
    CHECK(info.size == 16);
    CHECK((info.mode & 0170000u) == 0100000u);
    CHECK(info.parent_id == ROOT_DIR_INO);
    CHECK(apfs_volume_stat(&vol, sub_id, &subinfo) == APFS_ERR_OK);
    CHECK((subinfo.mode & 0170000u) == 0040000u);

    rc = apfs_volume_read(&vol, hello_id, 0, buf, sizeof(buf), &n);
    CHECK(rc == APFS_ERR_OK);
    CHECK(n == 16 && memcmp(buf, "hello apfs core\n", 16) == 0);
    rc = apfs_volume_read(&vol, hello_id, 6, buf, sizeof(buf), &n);
    CHECK(rc == APFS_ERR_OK);
    CHECK(n == 10 && memcmp(buf, "apfs core\n", 10) == 0);
    rc = apfs_volume_read(&vol, hello_id, 14, buf, sizeof(buf), &n);
    CHECK(rc == APFS_ERR_OK);
    CHECK(n == 2 && memcmp(buf, "e\n", 2) == 0);
    rc = apfs_volume_read(&vol, hello_id, 100, buf, sizeof(buf), &n);
    CHECK(rc == APFS_ERR_OK);
    CHECK(n == 0);
    rc = apfs_volume_read(&vol, hello_id, 0, buf, 0, &n);
    CHECK(rc == APFS_ERR_OK);
    CHECK(n == 0);
    rc = apfs_volume_read(&vol, nested_id, 0, buf, sizeof(buf), &n);
    CHECK(rc == APFS_ERR_OK);
    CHECK(n == 7 && memcmp(buf, "nested\n", 7) == 0);
    CHECK(apfs_volume_stat(&vol, 0xdeadbeefull, &info) == APFS_ERR_NOTFOUND);
    memset(&subl, 0, sizeof(subl));
    CHECK(apfs_volume_listdir(&vol, 0xdeadbeefull, list_cb, &subl) == APFS_ERR_OK);
    CHECK(subl.count == 0);
    {
        struct apfs_volume copy = vol;
        uint8_t again[64];
        size_t m = 0;
        CHECK(vol.tree.cache != NULL && vol.omap.tree.cache != NULL);
        CHECK(apfs_volume_read(&copy, hello_id, 0, again, sizeof(again), &m) == APFS_ERR_OK &&
              m == 16 && memcmp(again, "hello apfs core\n", 16) == 0);
    }
    apfs_volume_close(&vol);
    CHECK(vol.tree.cache == NULL && vol.omap.tree.cache == NULL);
    free(img);
}

int main(int argc, char **argv)
{
    fletcher_tests();
    hash_tests();
    name_create_tests();
    lzvn_tests();
    nx_reject_tests();
    if (argc > 1)
        image_tests(argv[1]);
    printf("apfs_core: %d passed, %d failed\n", passed, failed);
    return failed == 0 ? 0 : 1;
}
