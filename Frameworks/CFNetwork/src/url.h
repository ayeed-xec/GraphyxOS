/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef CFNETWORK_URL_H
#define CFNETWORK_URL_H

/*
 * The address of a request as bytes, and the one definition of origin
 * (rule b of the design): scheme, host in lower case, port with the default
 * filled in. Credentials, a Cookie field, bodies, tickets and connections go
 * to another place only when origin_equal says it is the same place; no
 * other code compares hosts.
 *
 * RFC 3986, for addresses with an authority only. Like http1.c this file
 * allocates nothing and calls no library.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define URL_MAX_LENGTH ((size_t)64 << 10) /* an address must fit a request line */
#define URL_MAX_HOST 255u

enum url_result {
    URL_OK = 0,
    URL_E_SIZE,   /* longer than URL_MAX_LENGTH, or empty */
    URL_E_SYNTAX, /* no scheme, no "//", or a byte that an address may not hold */
    URL_E_SCHEME, /* a scheme that has no origin here: not http, https, ws or wss */
    URL_E_HOST,   /* empty, too long, or not a name or an address literal */
    URL_E_PORT    /* not a number from 1 to 65535 */
};

struct url_span {
    uint32_t offset;
    uint32_t length;
};

struct url_parts {
    struct url_span scheme;
    struct url_span userinfo; /* without the "@" */
    struct url_span host;     /* an IPv6 literal with its brackets */
    struct url_span port;     /* the digits; may be empty */
    struct url_span path;     /* may be empty */
    struct url_span query;    /* without the "?" */
    struct url_span fragment; /* without the "#" */
    bool has_userinfo;
    bool has_port; /* a ":" followed the host */
    bool has_query;
    bool has_fragment;
};

/* Split scheme "://" authority path [ "?" query ] [ "#" fragment ]. */
enum url_result url_split(const uint8_t *bytes, size_t length, struct url_parts *parts);

enum origin_scheme { ORIGIN_HTTP, ORIGIN_HTTPS, ORIGIN_WS, ORIGIN_WSS };

struct origin {
    uint8_t scheme; /* enum origin_scheme */
    uint8_t host_length;
    uint16_t port;
    uint8_t host[URL_MAX_HOST]; /* lower case; bytes after host_length are zero */
};

enum url_result origin_from_url(const uint8_t *bytes, size_t length, struct origin *origin);

/*
 * The one comparison. Two spellings of one address ("[::1]" and
 * "[0:0:0:0:0:0:0:1]", "h" and "h.") are different origins: when in doubt
 * nothing is shared.
 */
bool origin_equal(const struct origin *a, const struct origin *b);

/* True for https and wss: the origin is reached over TLS only. */
bool origin_secure(const struct origin *origin);

#endif /* CFNETWORK_URL_H */
