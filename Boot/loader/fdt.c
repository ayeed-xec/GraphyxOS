// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors
#include "fdt.h"

#include <stddef.h>

#define FDT_BEGIN_NODE 1u
#define FDT_END_NODE 2u
#define FDT_PROP 3u
#define FDT_NOP 4u
#define FDT_END 9u
#define FDT_MAX_DEPTH 32

uint32_t fdt_be32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}

static uint32_t align4(uint32_t v)
{
    return (v + 3u) & ~3u;
}

int fdt_open(struct fdt *fdt, const void *blob, uint64_t limit)
{
    const uint8_t *b = blob;
    if (blob == NULL || limit < 40)
        return FDT_ERR;
    if (fdt_be32(b) != FDT_MAGIC)
        return FDT_ERR;
    uint32_t total = fdt_be32(b + 4);
    uint32_t off_struct = fdt_be32(b + 8);
    uint32_t off_strings = fdt_be32(b + 12);
    uint32_t version = fdt_be32(b + 20);
    uint32_t size_strings = fdt_be32(b + 32);
    uint32_t size_struct = fdt_be32(b + 36);
    if (total < 40 || total > limit || version < 17)
        return FDT_ERR;
    if ((off_struct & 3u) != 0 || off_struct > total || size_struct > total - off_struct ||
        off_strings > total || size_strings > total - off_strings)
        return FDT_ERR;
    fdt->blob = b;
    fdt->size = total;
    fdt->off_struct = off_struct;
    fdt->size_struct = size_struct;
    fdt->off_strings = off_strings;
    fdt->size_strings = size_strings;
    return 0;
}

// The token at structure offset `off`, or FDT_END when off leaves the block.
static uint32_t token(const struct fdt *fdt, uint32_t off)
{
    if ((off & 3u) != 0 || off > fdt->size_struct || fdt->size_struct - off < 4)
        return FDT_END;
    return fdt_be32(fdt->blob + fdt->off_struct + off);
}

// A NUL-terminated string at structure offset `off`, its length in *len;
// NULL when it runs past the block.
static const char *struct_string(const struct fdt *fdt, uint32_t off, uint32_t *len)
{
    if (off > fdt->size_struct)
        return NULL;
    const char *s = (const char *)fdt->blob + fdt->off_struct + off;
    uint32_t n = 0;
    while (n < fdt->size_struct - off && s[n] != '\0')
        n++;
    if (n == fdt->size_struct - off)
        return NULL;
    *len = n;
    return s;
}

static const char *prop_name(const struct fdt *fdt, uint32_t nameoff)
{
    if (nameoff >= fdt->size_strings)
        return NULL;
    const char *s = (const char *)fdt->blob + fdt->off_strings + nameoff;
    for (uint32_t n = 0; n < fdt->size_strings - nameoff; n++)
        if (s[n] == '\0')
            return s;
    return NULL;
}

/*
 * The offset after the token at `off` (a BEGIN_NODE, PROP, NOP or END_NODE),
 * or 0 when the token is malformed.
 */
static uint32_t skip(const struct fdt *fdt, uint32_t off)
{
    uint32_t tok = token(fdt, off);
    uint32_t len = 0;
    switch (tok) {
    case FDT_BEGIN_NODE:
        if (struct_string(fdt, off + 4, &len) == NULL)
            return 0;
        return align4(off + 4 + len + 1);
    case FDT_PROP:
        if (fdt->size_struct - off < 12)
            return 0;
        len = fdt_be32(fdt->blob + fdt->off_struct + off + 4);
        if (len > fdt->size_struct - off - 12)
            return 0;
        return align4(off + 12 + len);
    case FDT_NOP:
    case FDT_END_NODE:
        return off + 4;
    default:
        return 0;
    }
}

static int streq(const char *a, const char *b)
{
    while (*a != '\0' && *a == *b) {
        a++;
        b++;
    }
    return *a == *b;
}

// Whether a node name matches `want`: wholly, or up to the '@'.
static int name_matches(const char *name, uint32_t len, const char *want, uint32_t want_len)
{
    if (want_len > len)
        return 0;
    for (uint32_t i = 0; i < want_len; i++)
        if (name[i] != want[i])
            return 0;
    return want_len == len || name[want_len] == '@';
}

static int has_prefix(const char *name, const char *prefix)
{
    while (*prefix != '\0') {
        if (*name != *prefix)
            return 0;
        name++;
        prefix++;
    }
    return 1;
}

const uint8_t *fdt_prop(const struct fdt *fdt, int node, const char *name, uint32_t *length)
{
    if (node < 0 || token(fdt, (uint32_t)node) != FDT_BEGIN_NODE)
        return NULL;
    uint32_t off = skip(fdt, (uint32_t)node);
    while (off != 0) {
        uint32_t tok = token(fdt, off);
        if (tok == FDT_NOP) {
            off += 4;
            continue;
        }
        if (tok != FDT_PROP)
            return NULL;
        // skip() is what says the property is inside the block, header and all.
        uint32_t next = skip(fdt, off);
        if (next == 0)
            return NULL;
        const uint8_t *p = fdt->blob + fdt->off_struct + off;
        const char *pname = prop_name(fdt, fdt_be32(p + 8));
        if (pname == NULL)
            return NULL;
        if (streq(pname, name)) {
            if (length != NULL)
                *length = fdt_be32(p + 4);
            return p + 12;
        }
        off = next;
    }
    return NULL;
}

/*
 * Walks the whole tree once, calling `visit` for every node with its depth
 * and parent; stops early when it returns non-zero, and returns that node.
 */
typedef int (*fdt_visit)(const struct fdt *fdt, int node, int parent, int depth, void *ctx);

static int walk(const struct fdt *fdt, fdt_visit visit, void *ctx)
{
    int stack[FDT_MAX_DEPTH];
    int depth = 0;
    uint32_t off = 0;
    for (;;) {
        uint32_t tok = token(fdt, off);
        if (tok == FDT_END)
            return FDT_ERR;
        if (tok == FDT_BEGIN_NODE) {
            if (depth == FDT_MAX_DEPTH)
                return FDT_ERR;
            int parent = depth > 0 ? stack[depth - 1] : FDT_ERR;
            if (visit(fdt, (int)off, parent, depth, ctx))
                return (int)off;
            stack[depth++] = (int)off;
        }
        else if (tok == FDT_END_NODE) {
            if (depth == 0)
                return FDT_ERR;
            depth--;
            if (depth == 0)
                return FDT_ERR;
        }
        uint32_t next = skip(fdt, off);
        if (next == 0)
            return FDT_ERR;
        off = next;
    }
}

struct path_ctx {
    const char *path;
    int matched_depth; // components of path matched along the current branch
    int want_depth;
    int branch[FDT_MAX_DEPTH];
};

static const char *component(const char *path, int index, uint32_t *len)
{
    const char *p = path;
    for (int i = 0;; i++) {
        while (*p == '/')
            p++;
        if (*p == '\0')
            return NULL;
        const char *start = p;
        while (*p != '\0' && *p != '/')
            p++;
        if (i == index) {
            *len = (uint32_t)(p - start);
            return start;
        }
    }
}

static int visit_path(const struct fdt *fdt, int node, int parent, int depth, void *vctx)
{
    struct path_ctx *ctx = vctx;
    (void)parent;
    if (depth == 0) {
        ctx->branch[0] = 1;
        return ctx->want_depth == 0;
    }
    // A node is on the path when its parent was and its name is the next part.
    if (depth > ctx->want_depth || ctx->branch[depth - 1] == 0) {
        ctx->branch[depth] = 0;
        return 0;
    }
    uint32_t len = 0, want_len = 0;
    const char *name = struct_string(fdt, (uint32_t)node + 4, &len);
    const char *want = component(ctx->path, depth - 1, &want_len);
    ctx->branch[depth] = name != NULL && want != NULL && name_matches(name, len, want, want_len);
    return ctx->branch[depth] && depth == ctx->want_depth;
}

int fdt_path(const struct fdt *fdt, const char *path)
{
    struct path_ctx ctx = {.path = path, .matched_depth = 0, .want_depth = 0};
    uint32_t len = 0;
    while (ctx.want_depth < FDT_MAX_DEPTH - 1 && component(path, ctx.want_depth, &len) != NULL)
        ctx.want_depth++;
    return walk(fdt, visit_path, &ctx);
}

struct compatible_ctx {
    int after;
    const char *compatible;
};

static int visit_compatible(const struct fdt *fdt, int node, int parent, int depth, void *vctx)
{
    struct compatible_ctx *ctx = vctx;
    (void)parent;
    (void)depth;
    if (node <= ctx->after)
        return 0;
    uint32_t len = 0;
    const uint8_t *list = fdt_prop(fdt, node, "compatible", &len);
    uint32_t at = 0;
    while (list != NULL && at < len) {
        const char *entry = (const char *)list + at;
        uint32_t n = 0;
        while (at + n < len && entry[n] != '\0')
            n++;
        if (at + n == len)
            return 0; // not NUL-terminated
        if (streq(entry, ctx->compatible))
            return 1;
        at += n + 1;
    }
    return 0;
}

int fdt_compatible(const struct fdt *fdt, int after, const char *compatible)
{
    struct compatible_ctx ctx = {.after = after, .compatible = compatible};
    return walk(fdt, visit_compatible, &ctx);
}

struct child_ctx {
    int parent;
    const char *prefix;
};

static int visit_child(const struct fdt *fdt, int node, int parent, int depth, void *vctx)
{
    struct child_ctx *ctx = vctx;
    (void)depth;
    if (parent != ctx->parent)
        return 0;
    uint32_t len = 0;
    const char *name = struct_string(fdt, (uint32_t)node + 4, &len);
    return name != NULL && has_prefix(name, ctx->prefix);
}

int fdt_child(const struct fdt *fdt, int node, const char *prefix)
{
    struct child_ctx ctx = {.parent = node, .prefix = prefix};
    return walk(fdt, visit_child, &ctx);
}

struct next_ctx {
    struct child_ctx child;
    int after;
};

static int visit_next(const struct fdt *fdt, int node, int parent, int depth, void *vctx)
{
    struct next_ctx *ctx = vctx;
    return node > ctx->after && visit_child(fdt, node, parent, depth, &ctx->child);
}

int fdt_next_child(const struct fdt *fdt, int node, int after, const char *prefix)
{
    struct next_ctx ctx = {.child = {.parent = node, .prefix = prefix}, .after = after};
    return walk(fdt, visit_next, &ctx);
}

struct parent_ctx {
    int node;
    int parent;
};

static int visit_parent(const struct fdt *fdt, int node, int parent, int depth, void *vctx)
{
    struct parent_ctx *ctx = vctx;
    (void)fdt;
    (void)depth;
    if (node != ctx->node)
        return 0;
    ctx->parent = parent;
    return 1;
}

int fdt_parent(const struct fdt *fdt, int node)
{
    struct parent_ctx ctx = {.node = node, .parent = FDT_ERR};
    if (walk(fdt, visit_parent, &ctx) < 0)
        return FDT_ERR;
    return ctx.parent;
}

void fdt_cells(const struct fdt *fdt, int node, uint32_t *address_cells, uint32_t *size_cells)
{
    int parent = fdt_parent(fdt, node);
    uint32_t len = 0;
    const uint8_t *p;
    *address_cells = 2;
    *size_cells = 1;
    if (parent < 0)
        return;
    p = fdt_prop(fdt, parent, "#address-cells", &len);
    if (p != NULL && len == 4)
        *address_cells = fdt_be32(p);
    p = fdt_prop(fdt, parent, "#size-cells", &len);
    if (p != NULL && len == 4)
        *size_cells = fdt_be32(p);
}

static uint64_t cells(const uint8_t *p, uint32_t n)
{
    uint64_t v = 0;
    for (uint32_t i = 0; i < n; i++)
        v = (v << 32) | fdt_be32(p + 4 * i);
    return v;
}

int fdt_reg(const struct fdt *fdt, int node, uint32_t index, uint64_t *base, uint64_t *size)
{
    uint32_t ac = 0, sc = 0, len = 0;
    fdt_cells(fdt, node, &ac, &sc);
    if (ac > 2 || sc > 2 || ac == 0)
        return FDT_ERR;
    const uint8_t *reg = fdt_prop(fdt, node, "reg", &len);
    uint32_t entry = 4 * (ac + sc);
    if (reg == NULL || (len % entry) != 0 || index >= len / entry)
        return FDT_ERR;
    *base = cells(reg + index * entry, ac);
    *size = cells(reg + index * entry + 4 * ac, sc);
    return 0;
}
