/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include <apfs/apfs.h>
#include <apfs/hash.h>

#include "unicode_tables.h"

#define APFS_HASH_MASK 0x003fffffu
#define APFS_PENDING_MAX 32

/* CRC-32C (Castagnoli, reflected polynomial 0x82f63b78), one byte per step. */
static const uint32_t crc32c_table[256] = {
    0x00000000, 0xf26b8303, 0xe13b70f7, 0x1350f3f4, 0xc79a971f, 0x35f1141c, 0x26a1e7e8, 0xd4ca64eb,
    0x8ad958cf, 0x78b2dbcc, 0x6be22838, 0x9989ab3b, 0x4d43cfd0, 0xbf284cd3, 0xac78bf27, 0x5e133c24,
    0x105ec76f, 0xe235446c, 0xf165b798, 0x030e349b, 0xd7c45070, 0x25afd373, 0x36ff2087, 0xc494a384,
    0x9a879fa0, 0x68ec1ca3, 0x7bbcef57, 0x89d76c54, 0x5d1d08bf, 0xaf768bbc, 0xbc267848, 0x4e4dfb4b,
    0x20bd8ede, 0xd2d60ddd, 0xc186fe29, 0x33ed7d2a, 0xe72719c1, 0x154c9ac2, 0x061c6936, 0xf477ea35,
    0xaa64d611, 0x580f5512, 0x4b5fa6e6, 0xb93425e5, 0x6dfe410e, 0x9f95c20d, 0x8cc531f9, 0x7eaeb2fa,
    0x30e349b1, 0xc288cab2, 0xd1d83946, 0x23b3ba45, 0xf779deae, 0x05125dad, 0x1642ae59, 0xe4292d5a,
    0xba3a117e, 0x4851927d, 0x5b016189, 0xa96ae28a, 0x7da08661, 0x8fcb0562, 0x9c9bf696, 0x6ef07595,
    0x417b1dbc, 0xb3109ebf, 0xa0406d4b, 0x522bee48, 0x86e18aa3, 0x748a09a0, 0x67dafa54, 0x95b17957,
    0xcba24573, 0x39c9c670, 0x2a993584, 0xd8f2b687, 0x0c38d26c, 0xfe53516f, 0xed03a29b, 0x1f682198,
    0x5125dad3, 0xa34e59d0, 0xb01eaa24, 0x42752927, 0x96bf4dcc, 0x64d4cecf, 0x77843d3b, 0x85efbe38,
    0xdbfc821c, 0x2997011f, 0x3ac7f2eb, 0xc8ac71e8, 0x1c661503, 0xee0d9600, 0xfd5d65f4, 0x0f36e6f7,
    0x61c69362, 0x93ad1061, 0x80fde395, 0x72966096, 0xa65c047d, 0x5437877e, 0x4767748a, 0xb50cf789,
    0xeb1fcbad, 0x197448ae, 0x0a24bb5a, 0xf84f3859, 0x2c855cb2, 0xdeeedfb1, 0xcdbe2c45, 0x3fd5af46,
    0x7198540d, 0x83f3d70e, 0x90a324fa, 0x62c8a7f9, 0xb602c312, 0x44694011, 0x5739b3e5, 0xa55230e6,
    0xfb410cc2, 0x092a8fc1, 0x1a7a7c35, 0xe811ff36, 0x3cdb9bdd, 0xceb018de, 0xdde0eb2a, 0x2f8b6829,
    0x82f63b78, 0x709db87b, 0x63cd4b8f, 0x91a6c88c, 0x456cac67, 0xb7072f64, 0xa457dc90, 0x563c5f93,
    0x082f63b7, 0xfa44e0b4, 0xe9141340, 0x1b7f9043, 0xcfb5f4a8, 0x3dde77ab, 0x2e8e845f, 0xdce5075c,
    0x92a8fc17, 0x60c37f14, 0x73938ce0, 0x81f80fe3, 0x55326b08, 0xa759e80b, 0xb4091bff, 0x466298fc,
    0x1871a4d8, 0xea1a27db, 0xf94ad42f, 0x0b21572c, 0xdfeb33c7, 0x2d80b0c4, 0x3ed04330, 0xccbbc033,
    0xa24bb5a6, 0x502036a5, 0x4370c551, 0xb11b4652, 0x65d122b9, 0x97baa1ba, 0x84ea524e, 0x7681d14d,
    0x2892ed69, 0xdaf96e6a, 0xc9a99d9e, 0x3bc21e9d, 0xef087a76, 0x1d63f975, 0x0e330a81, 0xfc588982,
    0xb21572c9, 0x407ef1ca, 0x532e023e, 0xa145813d, 0x758fe5d6, 0x87e466d5, 0x94b49521, 0x66df1622,
    0x38cc2a06, 0xcaa7a905, 0xd9f75af1, 0x2b9cd9f2, 0xff56bd19, 0x0d3d3e1a, 0x1e6dcdee, 0xec064eed,
    0xc38d26c4, 0x31e6a5c7, 0x22b65633, 0xd0ddd530, 0x0417b1db, 0xf67c32d8, 0xe52cc12c, 0x1747422f,
    0x49547e0b, 0xbb3ffd08, 0xa86f0efc, 0x5a048dff, 0x8ecee914, 0x7ca56a17, 0x6ff599e3, 0x9d9e1ae0,
    0xd3d3e1ab, 0x21b862a8, 0x32e8915c, 0xc083125f, 0x144976b4, 0xe622f5b7, 0xf5720643, 0x07198540,
    0x590ab964, 0xab613a67, 0xb831c993, 0x4a5a4a90, 0x9e902e7b, 0x6cfbad78, 0x7fab5e8c, 0x8dc0dd8f,
    0xe330a81a, 0x115b2b19, 0x020bd8ed, 0xf0605bee, 0x24aa3f05, 0xd6c1bc06, 0xc5914ff2, 0x37faccf1,
    0x69e9f0d5, 0x9b8273d6, 0x88d28022, 0x7ab90321, 0xae7367ca, 0x5c18e4c9, 0x4f48173d, 0xbd23943e,
    0xf36e6f75, 0x0105ec76, 0x12551f82, 0xe03e9c81, 0x34f4f86a, 0xc69f7b69, 0xd5cf889d, 0x27a40b9e,
    0x79b737ba, 0x8bdcb4b9, 0x988c474d, 0x6ae7c44e, 0xbe2da0a5, 0x4c4623a6, 0x5f16d052, 0xad7d5351,
};

static inline uint32_t crc32c_update(uint32_t crc, uint8_t byte)
{
    return (crc >> 8) ^ crc32c_table[(crc ^ byte) & 0xffu];
}

uint32_t apfs_crc32c(const void *data, size_t len)
{
    const uint8_t *p = data;
    uint32_t crc = 0xffffffffu;
    for (size_t i = 0; i < len; i++)
        crc = crc32c_update(crc, p[i]);
    return crc ^ 0xffffffffu;
}

static uint32_t crc32c_u32(uint32_t crc, uint32_t v)
{
    crc = crc32c_update(crc, (uint8_t)v);
    crc = crc32c_update(crc, (uint8_t)(v >> 8));
    crc = crc32c_update(crc, (uint8_t)(v >> 16));
    return crc32c_update(crc, (uint8_t)(v >> 24));
}

static int utf8_decode(const uint8_t *name, size_t len, size_t *pos, uint32_t *out)
{
    size_t i = *pos;
    if (i >= len)
        return -1;
    uint8_t b0 = name[i];
    if (b0 < 0x80u) {
        if (b0 == 0)
            return -1;
        *out = b0;
        *pos = i + 1;
        return 0;
    }
    uint32_t cp;
    size_t need;
    if ((b0 & 0xe0u) == 0xc0u) {
        cp = b0 & 0x1fu;
        need = 1;
        if (cp < 2)
            return -1;
    }
    else if ((b0 & 0xf0u) == 0xe0u) {
        cp = b0 & 0x0fu;
        need = 2;
    }
    else if ((b0 & 0xf8u) == 0xf0u) {
        cp = b0 & 0x07u;
        need = 3;
    }
    else {
        return -1;
    }
    if (i + 1 + need > len)
        return -1;
    for (size_t j = 0; j < need; j++) {
        uint8_t b = name[i + 1 + j];
        if ((b & 0xc0u) != 0x80u)
            return -1;
        cp = (cp << 6) | (uint32_t)(b & 0x3fu);
    }
    if (need == 2 && cp < 0x800u)
        return -1;
    if (need == 3 && cp < 0x10000u)
        return -1;
    if (cp > 0x10ffffu || (cp >= 0xd800u && cp <= 0xdfffu))
        return -1;
    *out = cp;
    *pos = i + 1 + need;
    return 0;
}

/*
 * Reads a name as the volume compares it: NFD(fold(NFD(name))) when the volume ignores case,
 * and NFD(name) otherwise (probes.md L.2). The hash and the comparison both read names
 * through this, so equal names always have equal hashes.
 */
struct nfd_reader;

typedef int (*nfd_source)(void *ctx, uint32_t *out);

struct nfd_reader {
    nfd_source source;
    void *ctx;
    uint32_t held_count; /* decomposed, not yet ordered */
    uint32_t held_next;
    uint32_t held[APFS_PENDING_MAX];
    uint32_t run_count; /* combining marks in canonical order */
    uint32_t run_next;
    uint32_t run[APFS_PENDING_MAX];
    uint8_t run_ccc[APFS_PENDING_MAX];
};

struct name_reader {
    const uint8_t *name;
    size_t len;
    size_t pos;
    int fold;
    struct nfd_reader first;  /* NFD of the name as stored */
    struct nfd_reader second; /* NFD of the folded first stream */
    const uint32_t *fold_cp;
    uint32_t fold_count;
    uint32_t fold_next;
};

static void nfd_init(struct nfd_reader *r, nfd_source source, void *ctx)
{
    r->source = source;
    r->ctx = ctx;
    r->held_count = 0;
    r->held_next = 0;
    r->run_count = 0;
    r->run_next = 0;
}

static int hold(struct nfd_reader *r, uint32_t cp)
{
    if (r->held_count >= APFS_PENDING_MAX)
        return APFS_ERR_BOUNDS;
    r->held[r->held_count++] = cp;
    return APFS_ERR_OK;
}

static int hold_nfd(struct nfd_reader *r, uint32_t cp)
{
    struct apfs_unicode_seq seq;
    int err = APFS_ERR_OK;

    if (0xAC00u <= cp && cp <= 0xD7A3u) {
        uint32_t s = cp - 0xAC00u;

        err = hold(r, 0x1100u + s / 588u);
        if (err == APFS_ERR_OK)
            err = hold(r, 0x1161u + (s % 588u) / 28u);
        if (err == APFS_ERR_OK && s % 28u != 0)
            err = hold(r, 0x11A7u + s % 28u);
        return err;
    }
    if (apfs_unicode_nfd(cp, &seq) == 0)
        return hold(r, cp);
    for (uint32_t i = 0; i < seq.len && err == APFS_ERR_OK; i++)
        err = hold(r, seq.cp[i]);
    return err;
}

/* The next code point of a canonically decomposed stream: 1, 0 at the end, or an error. */
static int nfd_next(struct nfd_reader *r, uint32_t *out)
{
    if (r->run_next < r->run_count) {
        *out = r->run[r->run_next++];
        return 1;
    }
    r->run_count = 0;
    r->run_next = 0;
    for (;;) {
        uint32_t cp;
        uint32_t at;
        uint8_t ccc;
        int rc;

        if (r->held_next == r->held_count) {
            rc = r->source(r->ctx, &cp);
            if (rc <= 0) {
                if (r->run_count == 0)
                    return rc;
                *out = r->run[r->run_next++];
                return 1;
            }
            if (cp < 0x80u && r->run_count == 0) {
                *out = cp;
                return 1;
            }
            r->held_count = 0;
            r->held_next = 0;
            rc = hold_nfd(r, cp);
            if (rc != APFS_ERR_OK)
                return rc;
        }
        cp = r->held[r->held_next];
        ccc = apfs_unicode_ccc(cp);
        if (ccc == 0) {
            if (r->run_count != 0)
                break;
            r->held_next++;
            *out = cp;
            return 1;
        }
        if (r->run_count >= APFS_PENDING_MAX)
            return APFS_ERR_BOUNDS;
        r->held_next++;
        at = r->run_count++;
        for (; at > 0 && r->run_ccc[at - 1] > ccc; at--) {
            r->run[at] = r->run[at - 1];
            r->run_ccc[at] = r->run_ccc[at - 1];
        }
        r->run[at] = cp;
        r->run_ccc[at] = ccc;
    }
    if (r->run_count == 0)
        return 0;
    *out = r->run[r->run_next++];
    return 1;
}

static int utf8_source_next(void *ctx, uint32_t *out)
{
    struct name_reader *r = ctx;

    if (r->pos == r->len)
        return 0;
    if (utf8_decode(r->name, r->len, &r->pos, out) != 0)
        return APFS_ERR_INVAL;
    return 1;
}

static int fold_source_next(void *ctx, uint32_t *out)
{
    struct name_reader *r = ctx;
    struct apfs_unicode_seq seq;
    uint32_t cp;
    int rc;

    if (r->fold_next < r->fold_count) {
        *out = r->fold_cp[r->fold_next++];
        return 1;
    }
    rc = nfd_next(&r->first, &cp);
    if (rc <= 0)
        return rc;
    if (r->fold && cp < 0x80u) {
        *out = cp >= 'A' && cp <= 'Z' ? cp + 32u : cp;
        return 1;
    }
    if (r->fold && apfs_unicode_fold(cp, &seq) != 0) {
        if (seq.len == 0)
            return APFS_ERR_BOUNDS;
        r->fold_cp = seq.cp;
        r->fold_count = seq.len;
        r->fold_next = 1;
        *out = seq.cp[0];
        return 1;
    }
    *out = cp;
    return 1;
}

static void name_reader_init(struct name_reader *r, const uint8_t *name, size_t len, int fold)
{
    r->name = name;
    r->len = len;
    r->pos = 0;
    r->fold = fold;
    r->fold_cp = NULL;
    r->fold_count = 0;
    r->fold_next = 0;
    nfd_init(&r->first, utf8_source_next, r);
    nfd_init(&r->second, fold_source_next, r);
}

static int name_reader_next(struct name_reader *r, uint32_t *out)
{
    return nfd_next(&r->second, out);
}

int apfs_name_hash_utf8(const uint8_t *name, size_t len, int case_insensitive, uint32_t *hash_out)
{
    struct name_reader r;
    uint32_t crc = 0xffffffffu;
    uint32_t cp;
    int rc;

    if (name == NULL || hash_out == NULL)
        return APFS_ERR_INVAL;
    name_reader_init(&r, name, len, case_insensitive);
    while ((rc = name_reader_next(&r, &cp)) == 1)
        crc = crc32c_u32(crc, cp);
    if (rc != 0)
        return rc;
    *hash_out = crc & APFS_HASH_MASK;
    return APFS_ERR_OK;
}

int apfs_name_equal(const uint8_t *a, size_t a_len, const uint8_t *b, size_t b_len,
                    int case_insensitive)
{
    struct name_reader ra;
    struct name_reader rb;

    if (a == NULL || b == NULL)
        return 0;
    name_reader_init(&ra, a, a_len, case_insensitive);
    name_reader_init(&rb, b, b_len, case_insensitive);
    for (;;) {
        uint32_t ca = 0;
        uint32_t cb = 0;
        int na = name_reader_next(&ra, &ca);
        int nb = name_reader_next(&rb, &cb);

        if (na < 0 || nb < 0 || na != nb || ca != cb)
            return 0;
        if (na == 0)
            return 1;
    }
}

int apfs_name_create_check(const uint8_t *name, size_t len)
{
    size_t pos = 0;
    size_t units = 0;

    if (name == NULL || len == 0)
        return APFS_ERR_INVAL;
    while (pos < len) {
        uint32_t cp;

        if (utf8_decode(name, len, &pos, &cp) != 0)
            return APFS_ERR_INVAL;
        units += cp >= 0x10000u ? 2u : 1u;
        if (units > 255u)
            return APFS_ERR_NAMETOOLONG;
        if (!apfs_unicode_assigned_16(cp))
            return APFS_ERR_INVAL;
    }
    return APFS_ERR_OK;
}
