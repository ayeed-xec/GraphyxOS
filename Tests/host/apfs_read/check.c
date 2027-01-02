/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* apfs_read: compare one corpus image against its manifest
 * (Docs/design/apfs/test-plan.md, schema apfs-corpus-manifest/1).
 *
 * usage: check <image.raw.manifest.json> <image.raw>
 *
 * Compared in phase 0: the image SHA-256, the tree (paths and types), mode
 * bits, inode (CNID), file size and the SHA-256 of every file. Manifest
 * fields the phase 0 reader does not expose yet (uid, gid, nlink, flags,
 * times, xattr values, symlink targets) are named in the summary, never ignored
 * silently, and become compared as later phases add them. Exit 0: every
 * compared field matched. Exit 1: at least one difference. */

#include <apfs/apfs.h>
#include <apfs/fs.h>
#include <apfs/host.h>
#include <apfs/nx.h>

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#define ROOT_DIR_INO 2ull

/* ---------------------------------------------------------------- SHA-256 */

struct sha256 {
    uint32_t h[8];
    uint64_t bits;
    uint8_t buf[64];
    size_t used;
};

static const uint32_t k256[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
    0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
    0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
    0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
    0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
    0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};

static uint32_t rotr(uint32_t x, int n)
{
    return (x >> n) | (x << (32 - n));
}

static void sha256_block(struct sha256 *s, const uint8_t *p)
{
    uint32_t w[64];
    uint32_t a, b, c, d, e, f, g, h;
    int i;

    for (i = 0; i < 16; i++)
        w[i] = ((uint32_t)p[i * 4] << 24) | ((uint32_t)p[i * 4 + 1] << 16) |
               ((uint32_t)p[i * 4 + 2] << 8) | (uint32_t)p[i * 4 + 3];
    for (i = 16; i < 64; i++) {
        uint32_t s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
        uint32_t s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    a = s->h[0];
    b = s->h[1];
    c = s->h[2];
    d = s->h[3];
    e = s->h[4];
    f = s->h[5];
    g = s->h[6];
    h = s->h[7];
    for (i = 0; i < 64; i++) {
        uint32_t s1 = rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25);
        uint32_t ch = (e & f) ^ (~e & g);
        uint32_t t1 = h + s1 + ch + k256[i] + w[i];
        uint32_t s0 = rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22);
        uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
        uint32_t t2 = s0 + maj;
        h = g;
        g = f;
        f = e;
        e = d + t1;
        d = c;
        c = b;
        b = a;
        a = t1 + t2;
    }
    s->h[0] += a;
    s->h[1] += b;
    s->h[2] += c;
    s->h[3] += d;
    s->h[4] += e;
    s->h[5] += f;
    s->h[6] += g;
    s->h[7] += h;
}

static void sha256_init(struct sha256 *s)
{
    s->h[0] = 0x6a09e667;
    s->h[1] = 0xbb67ae85;
    s->h[2] = 0x3c6ef372;
    s->h[3] = 0xa54ff53a;
    s->h[4] = 0x510e527f;
    s->h[5] = 0x9b05688c;
    s->h[6] = 0x1f83d9ab;
    s->h[7] = 0x5be0cd19;
    s->bits = 0;
    s->used = 0;
}

static void sha256_update(struct sha256 *s, const uint8_t *p, size_t n)
{
    s->bits += (uint64_t)n * 8;
    while (n > 0) {
        size_t take = 64 - s->used;
        if (take > n)
            take = n;
        memcpy(s->buf + s->used, p, take);
        s->used += take;
        p += take;
        n -= take;
        if (s->used == 64) {
            sha256_block(s, s->buf);
            s->used = 0;
        }
    }
}

static void sha256_hex(struct sha256 *s, char out[65])
{
    uint64_t bits = s->bits;
    uint8_t pad[72];
    size_t padlen;
    int i;

    memset(pad, 0, sizeof(pad));
    pad[0] = 0x80;
    padlen = (s->used < 56) ? (56 - s->used) : (120 - s->used);
    sha256_update((struct sha256 *)s, pad, padlen);
    for (i = 0; i < 8; i++)
        s->buf[56 + i] = (uint8_t)(bits >> (56 - 8 * i));
    sha256_block(s, s->buf);
    for (i = 0; i < 8; i++)
        snprintf(out + i * 8, 9, "%08x", s->h[i]);
    out[64] = 0;
}

/* ----------------------------------------------------------- JSON parser */

enum jtype { J_NULL, J_BOOL, J_NUM, J_STR, J_ARR, J_OBJ };

struct jval {
    enum jtype type;
    double num;
    int boolean;
    char *str;
    size_t strlen_;
    struct jval **kids;
    char **keys;
    size_t n;
};

struct jparse {
    const char *p;
    const char *end;
    int depth;
    int err;
};

static void jskip(struct jparse *j)
{
    while (j->p < j->end && (*j->p == ' ' || *j->p == '\n' || *j->p == '\t' || *j->p == '\r'))
        j->p++;
}

static struct jval *jvalue(struct jparse *j);

static void jputc(char **out, size_t *len, size_t *cap, char c)
{
    if (*len + 1 >= *cap) {
        size_t nc = *cap ? *cap * 2 : 32;
        char *np = realloc(*out, nc);
        if (np == NULL)
            return;
        *out = np;
        *cap = nc;
    }
    (*out)[(*len)++] = c;
}

static int jhex4(struct jparse *j, unsigned *out)
{
    unsigned v = 0;
    int i;

    if (j->end - j->p < 4)
        return 0;
    for (i = 0; i < 4; i++) {
        char c = *j->p++;
        v <<= 4;
        if (c >= '0' && c <= '9')
            v |= (unsigned)(c - '0');
        else if (c >= 'a' && c <= 'f')
            v |= (unsigned)(c - 'a' + 10);
        else if (c >= 'A' && c <= 'F')
            v |= (unsigned)(c - 'A' + 10);
        else
            return 0;
    }
    *out = v;
    return 1;
}

static char *jstring_raw(struct jparse *j, size_t *outlen)
{
    char *out = NULL;
    size_t len = 0, cap = 0;

    j->p++; /* opening quote */
    while (j->p < j->end && *j->p != '"') {
        unsigned char c = (unsigned char)*j->p++;
        if (c != '\\') {
            jputc(&out, &len, &cap, (char)c);
            continue;
        }
        if (j->p >= j->end) {
            j->err = 1;
            break;
        }
        c = (unsigned char)*j->p++;
        switch (c) {
        case '"':
        case '\\':
        case '/':
            jputc(&out, &len, &cap, (char)c);
            break;
        case 'b':
            jputc(&out, &len, &cap, '\b');
            break;
        case 'f':
            jputc(&out, &len, &cap, '\f');
            break;
        case 'n':
            jputc(&out, &len, &cap, '\n');
            break;
        case 'r':
            jputc(&out, &len, &cap, '\r');
            break;
        case 't':
            jputc(&out, &len, &cap, '\t');
            break;
        case 'u': {
            unsigned cp = 0;
            if (!jhex4(j, &cp)) {
                j->err = 1;
                break;
            }
            if (cp >= 0xd800 && cp <= 0xdbff && j->end - j->p >= 6 && j->p[0] == '\\' &&
                j->p[1] == 'u') {
                unsigned lo = 0;
                j->p += 2;
                if (jhex4(j, &lo) && lo >= 0xdc00 && lo <= 0xdfff)
                    cp = 0x10000 + ((cp - 0xd800) << 10) + (lo - 0xdc00);
                else
                    j->err = 1;
            }
            if (cp < 0x80) {
                jputc(&out, &len, &cap, (char)cp);
            }
            else if (cp < 0x800) {
                jputc(&out, &len, &cap, (char)(0xc0 | (cp >> 6)));
                jputc(&out, &len, &cap, (char)(0x80 | (cp & 0x3f)));
            }
            else if (cp < 0x10000) {
                jputc(&out, &len, &cap, (char)(0xe0 | (cp >> 12)));
                jputc(&out, &len, &cap, (char)(0x80 | ((cp >> 6) & 0x3f)));
                jputc(&out, &len, &cap, (char)(0x80 | (cp & 0x3f)));
            }
            else {
                jputc(&out, &len, &cap, (char)(0xf0 | (cp >> 18)));
                jputc(&out, &len, &cap, (char)(0x80 | ((cp >> 12) & 0x3f)));
                jputc(&out, &len, &cap, (char)(0x80 | ((cp >> 6) & 0x3f)));
                jputc(&out, &len, &cap, (char)(0x80 | (cp & 0x3f)));
            }
            break;
        }
        default:
            j->err = 1;
            break;
        }
    }
    if (j->p >= j->end || *j->p != '"') {
        j->err = 1;
    }
    else {
        j->p++;
    }
    jputc(&out, &len, &cap, 0);
    if (outlen != NULL)
        *outlen = len;
    return out;
}

static struct jval *jnew(enum jtype t)
{
    struct jval *v = calloc(1, sizeof(*v));
    if (v != NULL)
        v->type = t;
    return v;
}

static struct jval *jvalue(struct jparse *j)
{
    struct jval *v;
    char numbuf[64];
    size_t nl = 0;

    jskip(j);
    if (j->depth > 32 || j->p >= j->end) {
        j->err = 1;
        return NULL;
    }
    j->depth++;
    if (*j->p == '{') {
        v = jnew(J_OBJ);
        j->p++;
        jskip(j);
        while (!j->err && j->p < j->end && *j->p != '}') {
            char *key;
            struct jval *val;
            jskip(j);
            if (j->p >= j->end || *j->p != '"') {
                j->err = 1;
                break;
            }
            key = jstring_raw(j, NULL);
            jskip(j);
            if (j->p >= j->end || *j->p != ':') {
                j->err = 1;
                break;
            }
            j->p++;
            val = jvalue(j);
            if (j->err || val == NULL)
                break;
            v->keys = realloc(v->keys, (v->n + 1) * sizeof(*v->keys));
            v->kids = realloc(v->kids, (v->n + 1) * sizeof(*v->kids));
            v->keys[v->n] = key;
            v->kids[v->n] = val;
            v->n++;
            jskip(j);
            if (j->p < j->end && *j->p == ',')
                j->p++;
        }
        if (j->p < j->end && *j->p == '}')
            j->p++;
        else
            j->err = 1;
    }
    else if (*j->p == '[') {
        v = jnew(J_ARR);
        j->p++;
        jskip(j);
        while (!j->err && j->p < j->end && *j->p != ']') {
            struct jval *val = jvalue(j);
            if (j->err || val == NULL)
                break;
            v->kids = realloc(v->kids, (v->n + 1) * sizeof(*v->kids));
            v->kids[v->n++] = val;
            jskip(j);
            if (j->p < j->end && *j->p == ',')
                j->p++;
        }
        if (j->p < j->end && *j->p == ']')
            j->p++;
        else
            j->err = 1;
    }
    else if (*j->p == '"') {
        size_t len = 0;
        v = jnew(J_STR);
        v->str = jstring_raw(j, &len);
        v->strlen_ = len;
    }
    else if (j->end - j->p >= 4 && memcmp(j->p, "true", 4) == 0) {
        v = jnew(J_BOOL);
        v->boolean = 1;
        j->p += 4;
    }
    else if (j->end - j->p >= 5 && memcmp(j->p, "false", 5) == 0) {
        v = jnew(J_BOOL);
        j->p += 5;
    }
    else if (j->end - j->p >= 4 && memcmp(j->p, "null", 4) == 0) {
        v = jnew(J_NULL);
        j->p += 4;
    }
    else if (*j->p == '-' || (*j->p >= '0' && *j->p <= '9')) {
        while (j->p < j->end && nl + 1 < sizeof(numbuf) &&
               ((*j->p >= '0' && *j->p <= '9') || *j->p == '-' || *j->p == '+' || *j->p == '.' ||
                *j->p == 'e' || *j->p == 'E'))
            numbuf[nl++] = *j->p++;
        numbuf[nl] = 0;
        v = jnew(J_NUM);
        v->num = strtod(numbuf, NULL);
        v->str = strdup(numbuf);
    }
    else {
        j->err = 1;
        v = NULL;
    }
    j->depth--;
    return v;
}

static struct jval *jget(const struct jval *o, const char *key)
{
    size_t i;

    if (o == NULL || o->type != J_OBJ)
        return NULL;
    for (i = 0; i < o->n; i++)
        if (o->keys[i] != NULL && strcmp(o->keys[i], key) == 0)
            return o->kids[i];
    return NULL;
}

static const char *jstr(const struct jval *v)
{
    if (v == NULL || v->type != J_STR)
        return NULL;
    return v->str;
}

/* ----------------------------------------------------------- image host */

struct file_dev {
    uint8_t *img;
    size_t len;
    uint32_t block_size;
};

static int file_read(void *dev, uint64_t paddr, uint32_t count, void *buf)
{
    struct file_dev *d = (struct file_dev *)dev;
    uint64_t off, bytes;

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

static void *file_alloc(size_t n)
{
    return malloc(n);
}

static void file_free(void *p, size_t n)
{
    (void)n;
    free(p);
}

static uint8_t *load_file(const char *path, size_t *out_len)
{
    FILE *f = fopen(path, "rb");
    uint8_t *buf;
    long sz;

    if (f == NULL)
        return NULL;
    if (fseek(f, 0, SEEK_END) != 0) {
        fclose(f);
        return NULL;
    }
    sz = ftell(f);
    if (sz < 0 || fseek(f, 0, SEEK_SET) != 0) {
        fclose(f);
        return NULL;
    }
    buf = malloc((size_t)sz + 1);
    if (buf == NULL) {
        fclose(f);
        return NULL;
    }
    if (fread(buf, 1, (size_t)sz, f) != (size_t)sz) {
        fclose(f);
        free(buf);
        return NULL;
    }
    fclose(f);
    buf[sz] = 0;
    *out_len = (size_t)sz;
    return buf;
}

/* ------------------------------------------------------------ tree walk */

struct actual {
    char *path;
    uint64_t id;
    struct apfs_file_info info;
};

struct tree {
    struct actual *a;
    size_t n;
    size_t cap;
    int err;
};

static void tree_push(struct tree *t, const char *path, uint64_t id,
                      const struct apfs_file_info *info)
{
    if (t->err)
        return;
    if (t->n == t->cap) {
        size_t nc = t->cap ? t->cap * 2 : 64;
        struct actual *na = realloc(t->a, nc * sizeof(*na));
        if (na == NULL) {
            t->err = 1;
            return;
        }
        t->a = na;
        t->cap = nc;
    }
    t->a[t->n].path = strdup(path);
    if (t->a[t->n].path == NULL) {
        t->err = 1;
        return;
    }
    t->a[t->n].id = id;
    t->a[t->n].info = *info;
    t->n++;
}

static int walk_dir(const struct apfs_volume *vol, uint64_t dir_id, const char *prefix,
                    struct tree *t, int depth);

struct list_ctx {
    const struct apfs_volume *vol;
    uint64_t dir_id;
    const char *prefix;
    struct tree *t;
    int depth;
};

/* The number of a link leads to its file, and to this name of it. */
static int link_same(const struct apfs_volume *vol, const struct apfs_drec *d, uint64_t dir_id,
                     const uint8_t *name, uint32_t name_len, uint32_t links)
{
    uint8_t stored[APFS_NAME_BYTES];
    struct apfs_link link;
    uint64_t file = 0;
    uint64_t from = 0;
    uint32_t n = 0;

    if (d->link == 0)
        return links == 1;
    if (apfs_volume_link_file(vol, d->link, &file) != APFS_ERR_OK || file != d->file_id ||
        apfs_volume_link_from(vol, file, d->link, &link, stored, sizeof(stored)) != APFS_ERR_OK ||
        link.id != d->link || link.parent_id != dir_id || link.name_len != name_len ||
        memcmp(stored, name, name_len) != 0)
        return 0;
    while (apfs_volume_link_from(vol, file, from, &link, stored, sizeof(stored)) == APFS_ERR_OK) {
        from = link.id + 1;
        n++;
    }
    return n == links;
}

/* A name finds its own entry, in either case only where the volume ignores case. */
static int lookup_same(const struct apfs_volume *vol, uint64_t dir_id, const uint8_t *name,
                       uint32_t name_len, uint64_t file_id)
{
    const int fold = (vol->incompat_flags & APFS_INCOMPAT_CASE_INSENSITIVE) != 0;
    struct apfs_drec d;
    struct apfs_file_info info;
    uint8_t other[APFS_NAME_BYTES];
    uint8_t stored[APFS_NAME_BYTES];
    size_t stored_len;
    uint32_t i;
    int changed = 0;

    if (apfs_volume_lookup(vol, dir_id, name, name_len, &d) != APFS_ERR_OK || d.file_id != file_id)
        return 0;
    if (apfs_volume_stat(vol, file_id, &info) != APFS_ERR_OK ||
        apfs_volume_name(vol, file_id, stored, sizeof(stored), &stored_len) != APFS_ERR_OK)
        return 0;
    if (!S_ISDIR(info.mode) && !link_same(vol, &d, dir_id, name, name_len, info.links))
        return 0;
    /* A file with several links carries the name of one of them. */
    if ((S_ISDIR(info.mode) || info.links == 1) &&
        (stored_len != name_len || memcmp(stored, name, name_len) != 0))
        return 0;
    for (i = 0; i < name_len; i++) {
        other[i] = name[i];
        if ((name[i] >= 'a' && name[i] <= 'z') || (name[i] >= 'A' && name[i] <= 'Z')) {
            other[i] = name[i] ^ 0x20;
            changed = 1;
        }
    }
    if (changed) {
        int rc = apfs_volume_lookup_name(vol, dir_id, other, name_len, &d, stored, sizeof(stored));

        if (fold && rc == APFS_ERR_OK &&
            (d.name_len != name_len || memcmp(stored, name, name_len) != 0))
            return 0;
        if (fold ? rc != APFS_ERR_OK || d.file_id != file_id
                 : rc != APFS_ERR_NOTFOUND && (rc != APFS_ERR_OK || d.file_id == file_id))
            return 0;
    }
    other[name_len] = 'x';
    return apfs_volume_lookup(vol, dir_id, other, name_len + 1, &d) != APFS_ERR_OK ||
           d.file_id != file_id;
}

/* An attribute read a few bytes at a time is the attribute read at once. */
static int same_in_parts(const struct apfs_volume *vol, uint64_t ino, const char *name, size_t len)
{
    const size_t step = len / 5 + 1;
    uint8_t *whole = malloc(len + 1);
    uint8_t *part = malloc(step);
    size_t at = 0;
    size_t got = 0;
    uint64_t size = 0;
    int same =
        whole != NULL && part != NULL &&
        apfs_volume_getxattr(vol, ino, name, strlen(name), whole, len, &got) == APFS_ERR_OK &&
        got == len;

    while (same) {
        same = apfs_volume_readxattr(vol, ino, name, strlen(name), at, part, step, &got, &size) ==
                   APFS_ERR_OK &&
               size == len && got == (len - at < step ? len - at : step) &&
               memcmp(part, whole + at, got) == 0;
        if (got == 0)
            break;
        at += got;
    }
    free(whole);
    free(part);
    return same;
}

/* The extents of a file that is not compressed cover it in order, and add up to its storage. */
static int extents_cover(const struct apfs_volume *vol, const struct apfs_file_info *info)
{
    uint64_t at = 0;
    uint64_t stored = 0;

    if (!S_ISREG(info->mode) || (info->bsd_flags & 0x20u))
        return 1;
    while (at < info->size) {
        struct apfs_extent x;

        if (apfs_volume_extent(vol, info->private_id, at, &x) != APFS_ERR_OK)
            return 0;
        if (x.offset > at || x.length <= at - x.offset)
            return 0;
        if (x.paddr != 0)
            stored += x.length;
        at = x.offset + x.length;
    }
    return stored == info->allocated;
}

struct xattr_find {
    const char *name;
    int found;
};

static int xattr_find_cb(const char *name, uint32_t name_len, void *arg)
{
    struct xattr_find *f = (struct xattr_find *)arg;

    if (strlen(f->name) == name_len && memcmp(f->name, name, name_len) == 0)
        f->found++;
    return 0;
}

static int list_cb(const uint8_t *name, uint32_t name_len, const struct apfs_drec *drec, void *arg)
{
    struct list_ctx *c = (struct list_ctx *)arg;
    struct apfs_file_info info;
    char *path;
    size_t plen;
    int rc;

    if ((name_len == 1 && name[0] == '.') || (name_len == 2 && name[0] == '.' && name[1] == '.'))
        return APFS_ERR_OK;
    if (memchr(name, 0, name_len) != NULL)
        return APFS_ERR_TYPE;
    plen = strlen(c->prefix) + (c->prefix[0] ? 1 : 0) + name_len;
    path = malloc(plen + 1);
    if (path == NULL)
        return APFS_ERR_NOMEM;
    if (c->prefix[0]) {
        strcpy(path, c->prefix);
        path[strlen(path)] = '/';
        memcpy(path + strlen(c->prefix) + 1, name, name_len);
    }
    else {
        memcpy(path, name, name_len);
    }
    path[plen] = 0;
    rc = apfs_volume_stat(c->vol, drec->file_id, &info);
    if (rc != APFS_ERR_OK) {
        free(path);
        c->t->err = 1;
        return rc;
    }
    if (!lookup_same(c->vol, c->dir_id, name, name_len, drec->file_id) ||
        !extents_cover(c->vol, &info)) {
        printf("apfs_read: %s: lookup or extents disagree\n", path);
        free(path);
        c->t->err = 1;
        return APFS_ERR_CORRUPT;
    }
    tree_push(c->t, path, drec->file_id, &info);
    if (S_ISDIR(info.mode) && !c->t->err && c->depth < 32) {
        rc = walk_dir(c->vol, drec->file_id, path, c->t, c->depth + 1);
        if (rc != APFS_ERR_OK) {
            free(path);
            return rc;
        }
    }
    free(path);
    return APFS_ERR_OK;
}

struct steps {
    uint64_t id[512];
    size_t n;
    size_t limit;
};

static int step_cb(const uint8_t *name, uint32_t name_len, const struct apfs_drec *drec, void *arg)
{
    struct steps *s = (struct steps *)arg;

    (void)name;
    (void)name_len;
    if (s->n == s->limit)
        return 1;
    s->id[s->n++] = drec->file_id;
    return 0;
}

/* A directory read one entry at a time gives what one read of all of it gives. */
static int stepwise_same(const struct apfs_volume *vol, uint64_t dir_id)
{
    static struct steps all, one;
    uint64_t position = 0;
    size_t before;

    all.n = one.n = 0;
    all.limit = 512;
    if (apfs_volume_listdir(vol, dir_id, step_cb, &all) != APFS_ERR_OK || all.n == 512)
        return 0;
    do {
        before = one.n;
        one.limit = one.n + 1;
        if (apfs_volume_readdir(vol, dir_id, &position, step_cb, &one) != APFS_ERR_OK)
            return 0;
    } while (one.n > before);
    return one.n == all.n && memcmp(one.id, all.id, all.n * sizeof(all.id[0])) == 0;
}

static int walk_dir(const struct apfs_volume *vol, uint64_t dir_id, const char *prefix,
                    struct tree *t, int depth)
{
    struct list_ctx c;

    c.vol = vol;
    c.dir_id = dir_id;
    c.prefix = prefix;
    c.t = t;
    c.depth = depth;
    if (!stepwise_same(vol, dir_id))
        return APFS_ERR_CORRUPT;
    return apfs_volume_listdir(vol, dir_id, list_cb, &c);
}

static int actual_cmp(const void *x, const void *y)
{
    const struct actual *a = (const struct actual *)x;
    const struct actual *b = (const struct actual *)y;
    return strcmp(a->path, b->path);
}

/* --------------------------------------------------------------- compare */

struct expect {
    const char *path;
    const char *type;
    const char *sha256;
    const struct jval *xattrs;
    const struct jval *entry;
    double mode;
    double inode;
    int has_mode;
    int has_inode;
};

static struct expect *expects;
static size_t nexpects;

static int expect_cmp(const void *x, const void *y)
{
    const struct expect *a = (const struct expect *)x;
    const struct expect *b = (const struct expect *)y;
    return strcmp(a->path, b->path);
}

static const char *type_of_mode(uint16_t mode)
{
    if (S_ISREG(mode))
        return "file";
    if (S_ISDIR(mode))
        return "dir";
    if (S_ISLNK(mode))
        return "symlink";
    return "other";
}

static int sha256_file_content(const struct apfs_volume *vol, uint64_t id, char out[65])
{
    static uint8_t buf[65536];
    struct sha256 s;
    uint64_t off = 0;
    int rc;

    sha256_init(&s);
    for (;;) {
        size_t n = 0;
        rc = apfs_volume_read(vol, id, off, buf, sizeof(buf), &n);
        if (rc != APFS_ERR_OK)
            return rc;
        if (n == 0)
            break;
        sha256_update(&s, buf, n);
        off += n;
        if (n < sizeof(buf))
            break;
    }
    sha256_hex(&s, out);
    return APFS_ERR_OK;
}

/* A manifest time is seconds with nine decimals, too long for a double. */
static uint64_t jtime(const struct jval *v)
{
    uint64_t ns = 0;
    const char *p;

    if (v == NULL || v->type != J_NUM || v->str == NULL)
        return 0;
    for (p = v->str; *p != 0; p++)
        if (*p != '.')
            ns = ns * 10 + (uint64_t)(*p - '0');
    return ns;
}

static int info_diffs(const char *image, const struct actual *act, const struct jval *entry)
{
    const struct apfs_file_info *in = &act->info;
    const int dir = S_ISDIR(in->mode);
    const uint64_t links = dir ? (uint64_t)in->links + 2 : in->links;
    const struct {
        const char *key;
        uint64_t got;
    } n[] = {{"uid", in->owner},
             {"gid", in->group},
             {"nlink", links},
             {"flags", in->bsd_flags},
             {"size", dir ? links * 32 : in->size}},
      t[] = {
          {"birth_ns", in->create_time}, {"mtime_ns", in->mod_time}, {"ctime_ns", in->change_time}};
    int diffs = 0;
    size_t i;

    /*
     * The images were filled with ownership ignored, macOS's default for a disk image: the disk
     * then holds uid and gid 99, and stat(2) showed whoever asked.
     */
    for (i = in->owner == 99 && in->group == 99 ? 2 : 0; i < sizeof(n) / sizeof(n[0]); i++) {
        const struct jval *v = jget(entry, n[i].key);

        if (v == NULL || v->type != J_NUM || v->num != (double)n[i].got) {
            printf("apfs_read: %s: %s: %s %llu, manifest says %s\n", image, act->path, n[i].key,
                   (unsigned long long)n[i].got, v && v->str ? v->str : "nothing");
            diffs++;
        }
    }
    for (i = 0; i < sizeof(t) / sizeof(t[0]); i++) {
        const struct jval *v = jget(entry, t[i].key);

        if (jtime(v) != t[i].got) {
            printf("apfs_read: %s: %s: %s %llu, manifest says %s\n", image, act->path, t[i].key,
                   (unsigned long long)t[i].got, v && v->str ? v->str : "nothing");
            diffs++;
        }
    }
    return diffs;
}

/* ---- a name that no directory can hold ---- */

struct first_name {
    uint8_t key[4 + 64];
    uint32_t len; /* of the name; 0 when none was found */
};

static int first_cb(const uint8_t *name, uint32_t name_len, const struct apfs_drec *drec, void *arg)
{
    struct first_name *f = arg;

    if (name_len < 2 || name_len >= 64)
        return 0;
    apfs_put_le32(f->key, (drec->name_hash << 10) | (name_len + 1));
    memcpy(f->key + 4, name, name_len);
    f->key[4 + name_len] = 0;
    f->len = name_len;
    return 1;
}

static int count_cb(const uint8_t *name, uint32_t name_len, const struct apfs_drec *drec, void *arg)
{
    (void)name;
    (void)name_len;
    (void)drec;
    (void)arg;
    return 0;
}

/*
 * A name is what a path is made of, so it has no '/' and no NUL in it. Every copy of one name of
 * the root directory gets such a byte, with the checksum of its block put right, and the
 * directory is then damaged and not listed: what reads it would take one name for two, or for
 * another one.
 */
static int damaged_names(struct file_dev *dev, struct apfs_host *host, uint64_t fs_oid,
                         const char *image_path)
{
    static const uint8_t bad[2] = {'/', 0};
    struct first_name f = {.len = 0};
    struct apfs_nx nx;
    struct apfs_volume vol;
    const uint32_t bs = dev->block_size;
    size_t at;
    size_t hits = 0;
    unsigned b;
    int failed = 0;
    int rc;

    if (apfs_nx_open(host, &nx) != APFS_ERR_OK ||
        apfs_volume_open(host, &nx, fs_oid, &vol) != APFS_ERR_OK)
        return 1;
    rc = apfs_volume_listdir(&vol, ROOT_DIR_INO, first_cb, &f);
    apfs_volume_close(&vol);
    if (rc != APFS_ERR_OK || f.len == 0)
        return 0; /* an empty volume has nothing to damage */
    for (b = 0; b < 2; b++) {
        hits = 0;
        for (at = 0; at + 5 + f.len <= dev->len; at++) {
            uint8_t *block = dev->img + at / bs * bs;

            if (memcmp(dev->img + at, f.key, 5 + f.len) != 0 ||
                apfs_obj_verify(block, bs) != APFS_ERR_OK)
                continue;
            dev->img[at + 5] = bad[b];
            memset(block, 0, 8);
            apfs_put_le64(block, apfs_fletcher64(block, bs));
            hits++;
        }
        f.key[5] = bad[b];
        rc = apfs_nx_open(host, &nx);
        if (rc == APFS_ERR_OK)
            rc = apfs_volume_open(host, &nx, fs_oid, &vol);
        if (rc == APFS_ERR_OK) {
            rc = apfs_volume_listdir(&vol, ROOT_DIR_INO, count_cb, NULL);
            apfs_volume_close(&vol);
        }
        if (hits == 0 || rc != APFS_ERR_CORRUPT) {
            printf("apfs_read: %s: a name with the byte %u in it: %zu changed, listing gives %d\n",
                   image_path, bad[b], hits, rc);
            failed = 1;
        }
    }
    return failed;
}

int main(int argc, char **argv)
{
    const char *manifest_path, *image_path;
    uint8_t *mtext, *img = NULL;
    size_t mlen = 0, ilen = 0, i;
    struct jparse jp;
    struct jval *root, *entries, *v;
    const char *want_image;
    double volume_index = 0;
    char got_hash[65];
    struct sha256 s;
    struct file_dev dev;
    struct apfs_host host;
    struct apfs_nx nx;
    struct apfs_volume vol;
    struct tree tree;
    int rc, diffs = 0;
    size_t files_checked = 0, sha_checked = 0, xattrs_checked = 0;

    if (argc != 3) {
        fprintf(stderr, "usage: %s <manifest.json> <image.raw>\n", argv[0]);
        return 2;
    }
    manifest_path = argv[1];
    image_path = argv[2];
    memset(&tree, 0, sizeof(tree));

    mtext = load_file(manifest_path, &mlen);
    if (mtext == NULL) {
        printf("apfs_read: %s: cannot read manifest\n", manifest_path);
        return 1;
    }
    jp.p = (const char *)mtext;
    jp.end = (const char *)mtext + mlen;
    jp.depth = 0;
    jp.err = 0;
    root = jvalue(&jp);
    v = jget(root, "schema");
    if (jp.err || root == NULL || jstr(v) == NULL ||
        strcmp(jstr(v), "apfs-corpus-manifest/1") != 0) {
        printf("apfs_read: %s: not a apfs-corpus-manifest/1 file\n", manifest_path);
        free(mtext);
        return 1;
    }
    img = load_file(image_path, &ilen);
    if (img == NULL) {
        printf("apfs_read: %s: cannot read image\n", image_path);
        free(mtext);
        return 1;
    }

    /* Hash first: a truncated or corrupt image fails before parsing. */
    want_image = jstr(jget(root, "image_sha256"));
    sha256_init(&s);
    sha256_update(&s, img, ilen);
    sha256_hex(&s, got_hash);
    if (want_image == NULL || strcmp(want_image, got_hash) != 0) {
        printf("apfs_read: %s: image sha256 mismatch (manifest %s, file %s)\n", image_path,
               want_image ? want_image : "(missing)", got_hash);
        free(mtext);
        free(img);
        return 1;
    }
    v = jget(root, "image_size");
    if (v != NULL && v->type == J_NUM && (double)ilen != v->num) {
        printf("apfs_read: %s: image size %zu, manifest says %.0f\n", image_path, ilen, v->num);
        free(mtext);
        free(img);
        return 1;
    }
    v = jget(root, "volume_index");
    if (v != NULL && v->type == J_NUM)
        volume_index = v->num;

    memset(&dev, 0, sizeof(dev));
    dev.img = img;
    dev.len = ilen;
    dev.block_size = 4096;
    memset(&host, 0, sizeof(host));
    host.dev = &dev;
    host.read_blocks = file_read;
    host.alloc = file_alloc;
    host.free = file_free;
    memset(&nx, 0, sizeof(nx));
    memset(&vol, 0, sizeof(vol));
    rc = apfs_nx_open(&host, &nx);
    if (rc != APFS_ERR_OK) {
        printf("apfs_read: %s: apfs_nx_open failed (%d)\n", image_path, rc);
        goto out_fail;
    }
    dev.block_size = nx.block_size;
    if (volume_index < 0 || volume_index >= (double)nx.max_fs ||
        nx.fs_oid[(size_t)volume_index] == 0) {
        printf("apfs_read: %s: volume_index %.0f not present (max_fs %u)\n", image_path,
               volume_index, nx.max_fs);
        goto out_fail;
    }
    rc = apfs_volume_open(&host, &nx, nx.fs_oid[(size_t)volume_index], &vol);
    if (jget(jget(root, "volume"), "encrypted") != NULL) {
        printf("apfs_read: %s: encrypted, open gives %d, wanted %d\n", image_path, rc,
               APFS_ERR_UNSUPPORTED);
        if (rc != APFS_ERR_UNSUPPORTED)
            goto out_fail;
        free(mtext);
        free(img);
        return 0;
    }
    if (rc != APFS_ERR_OK) {
        printf("apfs_read: %s: apfs_volume_open failed (%d)\n", image_path, rc);
        goto out_fail;
    }
    rc = walk_dir(&vol, ROOT_DIR_INO, "", &tree, 0);
    if (rc != APFS_ERR_OK || tree.err) {
        printf("apfs_read: %s: tree walk failed (%d)\n", image_path, rc);
        goto out_fail;
    }
    qsort(tree.a, tree.n, sizeof(*tree.a), actual_cmp);

    entries = jget(root, "entries");
    if (entries == NULL || entries->type != J_ARR) {
        printf("apfs_read: %s: manifest has no entries array\n", manifest_path);
        goto out_fail;
    }
    nexpects = entries->n;
    expects = calloc(nexpects ? nexpects : 1, sizeof(*expects));
    for (i = 0; i < nexpects; i++) {
        struct jval *e = entries->kids[i];
        struct jval *x;
        expects[i].path = jstr(jget(e, "path"));
        expects[i].type = jstr(jget(e, "type"));
        expects[i].sha256 = jstr(jget(e, "sha256"));
        expects[i].xattrs = jget(e, "xattrs");
        expects[i].entry = e;
        x = jget(e, "mode");
        if (x != NULL && x->type == J_NUM) {
            expects[i].mode = x->num;
            expects[i].has_mode = 1;
        }
        x = jget(e, "inode");
        if (x != NULL && x->type == J_NUM) {
            expects[i].inode = x->num;
            expects[i].has_inode = 1;
        }
        if (expects[i].path == NULL || expects[i].type == NULL) {
            printf("apfs_read: %s: entry %zu lacks path or type\n", manifest_path, i);
            goto out_fail;
        }
    }
    qsort(expects, nexpects, sizeof(*expects), expect_cmp);

    /* Merge-join the manifest and the image tree. */
    {
        size_t a = 0, e = 0;
        while (a < tree.n || e < nexpects) {
            int cmp;
            if (a >= tree.n)
                cmp = 1;
            else if (e >= nexpects)
                cmp = -1;
            else
                cmp = strcmp(tree.a[a].path, expects[e].path);
            if (cmp < 0) {
                printf("apfs_read: %s: image has %s, manifest does not\n", image_path,
                       tree.a[a].path);
                diffs++;
                a++;
                continue;
            }
            if (cmp > 0) {
                printf("apfs_read: %s: manifest has %s, image does not\n", image_path,
                       expects[e].path);
                diffs++;
                e++;
                continue;
            }
            {
                const struct actual *act = &tree.a[a];
                const struct expect *exp = &expects[e];
                const char *got_type = type_of_mode(act->info.mode);
                if (strcmp(got_type, exp->type) != 0) {
                    printf("apfs_read: %s: %s: type %s, manifest says %s\n", image_path, act->path,
                           got_type, exp->type);
                    diffs++;
                }
                if (exp->has_inode && (double)act->id != exp->inode) {
                    printf("apfs_read: %s: %s: inode %llu, manifest says %.0f\n", image_path,
                           act->path, (unsigned long long)act->id, exp->inode);
                    diffs++;
                }
                if (exp->has_mode && (double)(act->info.mode & 07777) != exp->mode) {
                    printf("apfs_read: %s: %s: mode %o, manifest says %.0f\n", image_path,
                           act->path, act->info.mode & 07777, exp->mode);
                    diffs++;
                }
                diffs += info_diffs(image_path, act, exp->entry);
                if (exp->xattrs != NULL && exp->xattrs->type == J_ARR) {
                    size_t xi;

                    for (xi = 0; xi < exp->xattrs->n; xi++) {
                        const char *xn = jstr(exp->xattrs->kids[xi]);
                        size_t xlen = 0;

                        if (xn == NULL || apfs_volume_getxattr(&vol, act->id, xn, strlen(xn), NULL,
                                                               0, &xlen) != APFS_ERR_OK) {
                            printf("apfs_read: %s: %s: xattr %s not found\n", image_path, act->path,
                                   xn ? xn : "(bad)");
                            diffs++;
                        }
                        else {
                            struct xattr_find f = {xn, 0};

                            if (!same_in_parts(&vol, act->id, xn, xlen)) {
                                printf("apfs_read: %s: %s: xattr %s differs when read in parts\n",
                                       image_path, act->path, xn);
                                diffs++;
                            }

                            if (apfs_volume_listxattr(&vol, act->id, xattr_find_cb, &f) !=
                                    APFS_ERR_OK ||
                                f.found != 1) {
                                printf("apfs_read: %s: %s: xattr %s not listed\n", image_path,
                                       act->path, xn);
                                diffs++;
                            }
                            xattrs_checked++;
                        }
                    }
                }
                if (strcmp(exp->type, "file") == 0) {
                    files_checked++;
                    if (exp->sha256 != NULL) {
                        rc = sha256_file_content(&vol, act->id, got_hash);
                        if (rc != APFS_ERR_OK) {
                            printf("apfs_read: %s: %s: read failed (%d)\n", image_path, act->path,
                                   rc);
                            diffs++;
                        }
                        else {
                            sha_checked++;
                            if (strcmp(got_hash, exp->sha256) != 0) {
                                printf("apfs_read: %s: %s: sha256 %s, manifest says %s\n",
                                       image_path, act->path, got_hash, exp->sha256);
                                diffs++;
                            }
                        }
                    }
                }
            }
            a++;
            e++;
        }
    }

    {
        uint64_t free_blocks = 0;

        rc = apfs_nx_free_blocks(&nx, &free_blocks);
        if (rc != APFS_ERR_OK || free_blocks == 0 ||
            free_blocks + vol.info.alloc_count > nx.block_count) {
            printf("apfs_read: %s: %llu free blocks of %llu with %llu in use (%d)\n", image_path,
                   (unsigned long long)free_blocks, (unsigned long long)nx.block_count,
                   (unsigned long long)vol.info.alloc_count, rc);
            diffs++;
        }
    }

    printf("apfs_read: %s: %zu entries (%zu files, %zu sha256, %zu xattrs), %d differences\n",
           image_path, tree.n, files_checked, sha_checked, xattrs_checked, diffs);
    printf("apfs_read: %s: not compared (reader lacks): xattr values\n", image_path);
    apfs_volume_close(&vol);
    diffs += damaged_names(&dev, &host, nx.fs_oid[(size_t)volume_index], image_path);
    free(mtext);
    free(img);
    return diffs == 0 ? 0 : 1;

out_fail:
    free(mtext);
    free(img);
    return 1;
}
