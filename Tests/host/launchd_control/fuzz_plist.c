/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * libFuzzer: a property list of a job, whose dictionaries under LaunchEvents become plain
 * values (control_encode_plist). The first byte says how much is allowed and which allocation
 * fails. What comes out is a plain value of that size, and everything is given back.
 */

#include "alloc.h"
#include "control_wire.h"
#include "launchd.h"

#include <stdlib.h>
#include <string.h>

struct counted {
    long live;
    long left; /* this many allocations work, then none; below 0: all */
};

static void *count_alloc(void *ctx, size_t size)
{
    struct counted *c = ctx;
    void *bytes;

    if (c->left == 0) {
        return NULL;
    }
    c->left -= c->left > 0;
    bytes = malloc(size > 0 ? size : 1);
    c->live += bytes != NULL;
    return bytes;
}

static void *count_realloc(void *ctx, void *old, size_t size)
{
    struct counted *c = ctx;
    void *bytes;

    if (old == NULL) {
        return count_alloc(ctx, size);
    }
    if (c->left == 0) {
        return NULL;
    }
    c->left -= c->left > 0;
    bytes = realloc(old, size > 0 ? size : 1);
    return bytes;
}

static void count_free(void *ctx, void *bytes)
{
    struct counted *c = ctx;

    c->live -= bytes != NULL;
    free(bytes);
}

static void encode(const struct alloc *mem, struct counted *c, const struct plist *value,
                   unsigned depth, size_t cap, long left)
{
    unsigned char *bytes = NULL;
    size_t length = 0;
    long before = c->live;
    int error;

    c->left = left;
    error = control_encode_plist(mem, value, depth, cap, &bytes, &length);
    c->left = -1;
    if (error != 0) {
        if (c->live != before) {
            abort();
        }
        return;
    }
    if (length > cap || control_check_plain(bytes, length, depth, cap) != 0) {
        abort();
    }
    count_free(c, bytes);
    if (c->live != before) {
        abort();
    }
}

int LLVMFuzzerTestOneInput(const unsigned char *data, size_t size);

int LLVMFuzzerTestOneInput(const unsigned char *data, size_t size)
{
    struct counted c = {0, -1};
    const struct alloc mem = {&c, count_alloc, count_realloc, count_free};
    const char *why = NULL;
    struct plist *plist;
    unsigned char *copy;

    if (size == 0) {
        return 0;
    }
    /* A copy of its own size, so that one byte too far is seen. */
    copy = malloc(size - 1 > 0 ? size - 1 : 1);
    if (copy == NULL) {
        return 0;
    }
    memcpy(copy, data + 1, size - 1);
    plist = plist_parse(&mem, copy, size - 1, &why);
    if (plist != NULL) {
        encode(&mem, &c, plist, 8, 4096, -1);
        encode(&mem, &c, plist, 1 + (data[0] & 15), 16u << (data[0] >> 5), (data[0] >> 2) & 7);
        if (plist->type == PLIST_DICT) {
            for (size_t i = 0; i < plist->u.dict.count; i++) {
                encode(&mem, &c, plist->u.dict.values[i], 8, 4096, -1);
            }
        }
        plist_free(&mem, plist);
    }
    if (c.live != 0) {
        abort();
    }
    free(copy);
    return 0;
}
