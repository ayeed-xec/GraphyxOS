/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Any bytes as an address. What is accepted must be the sum of its parts,
 * byte for byte, and its origin written out must be the same origin.
 */

#include "url.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

static void must(bool ok)
{
    if (!ok)
        abort();
}

static size_t part(const uint8_t *data, size_t at, const char *before, struct url_span s)
{
    size_t n = strlen(before);

    must(memcmp(data + at, before, n) == 0);
    must(s.offset == at + n);
    return at + n + s.length;
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    static const char *const schemes[] = {"http", "https", "ws", "wss"};
    struct url_parts p;
    struct origin a, b;
    enum url_result r = url_split(data, size, &p);
    char text[300];
    size_t at, n;

    if (r != URL_OK) {
        must(origin_from_url(data, size, &a) == r);
        return 0;
    }
    at = part(data, 0, "", p.scheme);
    at = part(data, at, "://", p.has_userinfo ? p.userinfo : p.host);
    if (p.has_userinfo)
        at = part(data, at, "@", p.host);
    if (p.has_port)
        at = part(data, at, ":", p.port);
    at = part(data, at, "", p.path);
    if (p.has_query)
        at = part(data, at, "?", p.query);
    if (p.has_fragment)
        at = part(data, at, "#", p.fragment);
    must(at == size);

    if (origin_from_url(data, size, &a) != URL_OK)
        return 0;
    must(a.port != 0 && a.host_length == p.host.length);
    n = (size_t)snprintf(text, sizeof text, "%s://%.*s:%u", schemes[a.scheme], (int)a.host_length,
                         (const char *)a.host, (unsigned)a.port);
    must(origin_from_url((const uint8_t *)text, n, &b) == URL_OK);
    must(origin_equal(&a, &b));
    return 0;
}
