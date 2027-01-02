/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include <CoreGraphics/CoreGraphics.h>

#include <System/surface.h>

struct CGColor {
    CGFloat rgba[4];
};

struct CGImage {
    size_t width;
    size_t height;
    size_t bytesPerRow;
    uint8_t *data;
};

CGColorRef CGColorCreateRGBA(CGFloat r, CGFloat g, CGFloat b, CGFloat a)
{
    CGColorRef c = calloc(1, sizeof *c);
    if (c == NULL)
        return NULL;
    c->rgba[0] = r < 0 ? 0 : (r > 1 ? 1 : r);
    c->rgba[1] = g < 0 ? 0 : (g > 1 ? 1 : g);
    c->rgba[2] = b < 0 ? 0 : (b > 1 ? 1 : b);
    c->rgba[3] = a < 0 ? 0 : (a > 1 ? 1 : a);
    return c;
}

CGColorRef CGColorCreateGray(CGFloat gray, CGFloat a)
{
    return CGColorCreateRGBA(gray, gray, gray, a);
}

void CGColorRelease(CGColorRef color)
{
    (void)color; /* immortal: see the header */
}

void CGColorGetComponents(CGColorRef color, CGFloat out[4])
{
    if (color == NULL) {
        out[0] = out[1] = out[2] = 0;
        out[3] = 1;
        return;
    }
    memcpy(out, color->rgba, sizeof color->rgba);
}

bool CGColorEqualToColor(CGColorRef a, CGColorRef b)
{
    if (a == b)
        return true;
    if (a == NULL || b == NULL)
        return false;
    for (int i = 0; i < 4; i++)
        if (a->rgba[i] != b->rgba[i])
            return false;
    return true;
}

CGImageRef CGImageCreate(size_t width, size_t height)
{
    if (width == 0 || height == 0)
        return NULL;
    CGImageRef image = calloc(1, sizeof *image);
    if (image == NULL)
        return NULL;
    image->width = width;
    image->height = height;
    image->bytesPerRow = width * 4;
    image->data = calloc(height, image->bytesPerRow);
    if (image->data == NULL) {
        free(image);
        return NULL;
    }
    return image;
}

CGImageRef CGImageCreateWithClear(size_t width, size_t height, CGColorRef color)
{
    CGImageRef image = CGImageCreate(width, height);
    if (image == NULL)
        return NULL;
    CGFloat rgba[4];
    CGColorGetComponents(color, rgba);
    uint8_t r = (uint8_t)(rgba[0] * 255 + 0.5);
    uint8_t g = (uint8_t)(rgba[1] * 255 + 0.5);
    uint8_t b = (uint8_t)(rgba[2] * 255 + 0.5);
    uint8_t a = (uint8_t)(rgba[3] * 255 + 0.5);
    for (size_t y = 0; y < height; y++) {
        uint8_t *row = image->data + y * image->bytesPerRow;
        for (size_t x = 0; x < width; x++) {
            row[x * 4 + 0] = r;
            row[x * 4 + 1] = g;
            row[x * 4 + 2] = b;
            row[x * 4 + 3] = a;
        }
    }
    return image;
}

void CGImageRelease(CGImageRef image)
{
    if (image == NULL)
        return;
    free(image->data);
    free(image);
}

size_t CGImageGetWidth(CGImageRef image)
{
    return image ? image->width : 0;
}
size_t CGImageGetHeight(CGImageRef image)
{
    return image ? image->height : 0;
}
uint8_t *CGImageGetData(CGImageRef image)
{
    return image ? image->data : NULL;
}
size_t CGImageGetBytesPerRow(CGImageRef image)
{
    return image ? image->bytesPerRow : 0;
}

/* PNG: one stored (uncompressed) deflate block per scanline, no zlib. */

static uint32_t crc_table[256];
static bool crc_ready;

static void crc_init(void)
{
    for (uint32_t n = 0; n < 256; n++) {
        uint32_t c = n;
        for (int k = 0; k < 8; k++)
            c = (c & 1) ? 0xedb88320u ^ (c >> 1) : c >> 1;
        crc_table[n] = c;
    }
    crc_ready = true;
}

static uint32_t crc32_of(const uint8_t *data, size_t len)
{
    if (!crc_ready)
        crc_init();
    uint32_t c = 0xffffffffu;
    for (size_t i = 0; i < len; i++)
        c = crc_table[(c ^ data[i]) & 0xff] ^ (c >> 8);
    return c ^ 0xffffffffu;
}

static uint32_t adler32_of(const uint8_t *data, size_t len)
{
    uint32_t a = 1, b = 0;
    for (size_t i = 0; i < len; i++) {
        a = (a + data[i]) % 65521u;
        b = (b + a) % 65521u;
    }
    return (b << 16) | a;
}

static void put32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
}

/* A growable byte vector: the encoder hands the caller a finished PNG in memory
 * and the caller decides what to do with it. Fixing this here is what keeps
 * stdio out of every framework (S13 seam). */
struct png_out {
    uint8_t *p;
    size_t len;
    size_t cap;
};

static int out_bytes(struct png_out *o, const void *src, size_t n)
{
    if (o->len + n > o->cap) {
        size_t cap = o->cap != 0 ? o->cap : 4096;
        while (cap < o->len + n) {
            if (cap > SIZE_MAX / 2)
                return -1;
            cap *= 2;
        }
        uint8_t *p = realloc(o->p, cap);
        if (p == NULL)
            return -1;
        o->p = p;
        o->cap = cap;
    }
    if (n > 0)
        memcpy(o->p + o->len, src, n);
    o->len += n;
    return 0;
}

static int out_u32(struct png_out *o, uint32_t v)
{
    uint8_t buf[4];
    put32(buf, v);
    return out_bytes(o, buf, 4);
}

static int out_chunk(struct png_out *o, const char type[4], const uint8_t *data, size_t len)
{
    if (out_u32(o, (uint32_t)len) != 0 || out_bytes(o, type, 4) != 0)
        return -1;
    if (len > 0 && out_bytes(o, data, len) != 0)
        return -1;

    uint8_t *all = malloc(len + 4);
    if (all == NULL)
        return -1;
    memcpy(all, type, 4);
    if (len > 0)
        memcpy(all + 4, data, len);
    uint32_t crc = crc32_of(all, len + 4);
    free(all);
    return out_u32(o, crc);
}

int CGImagePNGData(CGImageRef image, uint8_t **data, size_t *len)
{
    if (image == NULL || data == NULL || len == NULL)
        return -1;

    /* Raw scanlines, each prefixed with filter type 0. */
    size_t stride = image->width * 4;
    size_t raw_len = (stride + 1) * image->height;
    uint8_t *raw = malloc(raw_len);
    if (raw == NULL)
        return -1;
    for (size_t y = 0; y < image->height; y++) {
        raw[y * (stride + 1)] = 0;
        memcpy(raw + y * (stride + 1) + 1, image->data + y * image->bytesPerRow, stride);
    }

    /* zlib stream: header, stored blocks of at most 65535 bytes, adler32. */
    size_t blocks = (raw_len + 65534) / 65535;
    size_t z_len = 2 + raw_len + blocks * 5 + 4;
    uint8_t *z = malloc(z_len);
    if (z == NULL) {
        free(raw);
        return -1;
    }
    size_t zp = 0;
    z[zp++] = 0x78;
    z[zp++] = 0x01;
    for (size_t off = 0; off < raw_len; off += 65535) {
        size_t n = raw_len - off < 65535 ? raw_len - off : 65535;
        bool last = off + n >= raw_len;
        z[zp++] = last ? 1 : 0;
        z[zp++] = (uint8_t)n;
        z[zp++] = (uint8_t)(n >> 8);
        z[zp++] = (uint8_t)~n;
        z[zp++] = (uint8_t)(~n >> 8);
        memcpy(z + zp, raw + off, n);
        zp += n;
    }
    put32(z + zp, adler32_of(raw, raw_len));
    zp += 4;
    free(raw);

    static const uint8_t sig[8] = {0x89, 'P', 'N', 'G', 0x0d, 0x0a, 0x1a, 0x0a};
    uint8_t ihdr[13];
    put32(ihdr, (uint32_t)image->width);
    put32(ihdr + 4, (uint32_t)image->height);
    ihdr[8] = 8;  /* bit depth */
    ihdr[9] = 6;  /* colour type: truecolour with alpha */
    ihdr[10] = 0; /* deflate */
    ihdr[11] = 0; /* adaptive filtering */
    ihdr[12] = 0; /* no interlace */

    struct png_out o = {NULL, 0, 0};
    int rc = out_bytes(&o, sig, sizeof sig);
    rc |= out_chunk(&o, "IHDR", ihdr, sizeof ihdr);
    rc |= out_chunk(&o, "IDAT", z, zp);
    rc |= out_chunk(&o, "IEND", NULL, 0);
    free(z);
    if (rc != 0) {
        free(o.p);
        return -1;
    }
    *data = o.p;
    *len = o.len;
    return 0;
}
