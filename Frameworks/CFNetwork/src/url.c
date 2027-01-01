/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "url.h"

static bool is_digit(uint8_t c)
{
    return c >= '0' && c <= '9';
}

static bool is_alpha(uint8_t c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

static uint8_t lower(uint8_t c)
{
    return (c >= 'A' && c <= 'Z') ? (uint8_t)(c + ('a' - 'A')) : c;
}

static bool is_hex(uint8_t c)
{
    return is_digit(c) || (lower(c) >= 'a' && lower(c) <= 'f');
}

static bool is_one_of(uint8_t c, const char *set)
{
    for (; *set != '\0'; set++) {
        if (c == (uint8_t)*set)
            return true;
    }
    return false;
}

/* userinfo = *( unreserved / pct-encoded / sub-delims / ":" ), RFC 3986 3.2.1. */
static bool is_userinfo_byte(uint8_t c)
{
    return is_alpha(c) || is_digit(c) || is_one_of(c, "-._~!$&'()*+,;=:%");
}

/* A name: letters, digits, "-", "." and, as servers in use have it, "_". */
static bool is_name_byte(uint8_t c)
{
    return is_alpha(c) || is_digit(c) || c == '-' || c == '.' || c == '_';
}

static struct url_span span(size_t start, size_t end)
{
    struct url_span s = {(uint32_t)start, (uint32_t)(end - start)};

    return s;
}

enum url_result url_split(const uint8_t *bytes, size_t length, struct url_parts *parts)
{
    static const struct url_parts none;
    size_t at = 0, start, end, mark, host_end;

    *parts = none;
    if (length == 0 || length > URL_MAX_LENGTH)
        return URL_E_SIZE;
    /* Nothing that does not show, and nothing outside ASCII: it is escaped or wrong. */
    for (size_t i = 0; i < length; i++) {
        if (bytes[i] <= 0x20 || bytes[i] >= 0x7f)
            return URL_E_SYNTAX;
    }

    /* scheme = ALPHA *( ALPHA / DIGIT / "+" / "-" / "." ), RFC 3986 3.1. */
    if (!is_alpha(bytes[0]))
        return URL_E_SYNTAX;
    while (at < length &&
           (is_alpha(bytes[at]) || is_digit(bytes[at]) || is_one_of(bytes[at], "+-.")))
        at++;
    if (length - at < 3 || bytes[at] != ':' || bytes[at + 1] != '/' || bytes[at + 2] != '/')
        return URL_E_SYNTAX;
    parts->scheme = span(0, at);
    start = at + 3;

    /* The authority ends at the first "/", "?" or "#", RFC 3986 3.2. */
    end = start;
    while (end < length && !is_one_of(bytes[end], "/?#"))
        end++;

    /* One "@" at most: a second one is how one host is passed off as another. */
    mark = start;
    while (mark < end && bytes[mark] != '@')
        mark++;
    if (mark < end) {
        for (size_t i = start; i < mark; i++) {
            if (!is_userinfo_byte(bytes[i]))
                return URL_E_SYNTAX;
        }
        parts->userinfo = span(start, mark);
        parts->has_userinfo = true;
        start = mark + 1;
    }

    if (start < end && bytes[start] == '[') {
        /* An address literal, RFC 3986 3.2.2; no zone, no later form. */
        host_end = start + 1;
        while (host_end < end && (is_hex(bytes[host_end]) || is_one_of(bytes[host_end], ":.")))
            host_end++;
        if (host_end == end || bytes[host_end] != ']' || host_end - start < 3)
            return URL_E_HOST;
        host_end++;
    }
    else {
        host_end = start;
        while (host_end < end && is_name_byte(bytes[host_end]))
            host_end++;
    }
    if (host_end == start || host_end - start > URL_MAX_HOST)
        return URL_E_HOST;
    if (host_end < end && bytes[host_end] != ':')
        return URL_E_HOST;
    parts->host = span(start, host_end);
    if (host_end < end) {
        for (size_t i = host_end + 1; i < end; i++) {
            if (!is_digit(bytes[i]))
                return URL_E_PORT;
        }
        parts->port = span(host_end + 1, end);
        parts->has_port = true;
    }

    at = end;
    while (at < length && !is_one_of(bytes[at], "?#"))
        at++;
    parts->path = span(end, at);
    if (at < length && bytes[at] == '?') {
        mark = ++at;
        while (at < length && bytes[at] != '#')
            at++;
        parts->query = span(mark, at);
        parts->has_query = true;
    }
    if (at < length) {
        parts->fragment = span(at + 1, length);
        parts->has_fragment = true;
    }
    return URL_OK;
}

static bool scheme_is(const uint8_t *bytes, struct url_span scheme, const char *name)
{
    size_t i = 0;

    for (; i < scheme.length; i++) {
        if (name[i] == '\0' || lower(bytes[scheme.offset + i]) != (uint8_t)name[i])
            return false;
    }
    return name[i] == '\0';
}

enum url_result origin_from_url(const uint8_t *bytes, size_t length, struct origin *origin)
{
    static const struct origin none;
    struct url_parts parts;
    enum url_result result = url_split(bytes, length, &parts);
    uint32_t port = 0;

    *origin = none;
    if (result != URL_OK)
        return result;

    if (scheme_is(bytes, parts.scheme, "http")) {
        origin->scheme = ORIGIN_HTTP;
        port = 80;
    }
    else if (scheme_is(bytes, parts.scheme, "https")) {
        origin->scheme = ORIGIN_HTTPS;
        port = 443;
    }
    else if (scheme_is(bytes, parts.scheme, "ws")) {
        origin->scheme = ORIGIN_WS;
        port = 80;
    }
    else if (scheme_is(bytes, parts.scheme, "wss")) {
        origin->scheme = ORIGIN_WSS;
        port = 443;
    }
    else {
        return URL_E_SCHEME;
    }

    /* An empty port is the default, RFC 3986 3.2.3. */
    if (parts.port.length > 0) {
        port = 0;
        for (uint32_t i = 0; i < parts.port.length; i++) {
            port = port * 10 + (uint32_t)(bytes[parts.port.offset + i] - '0');
            if (port > 65535)
                return URL_E_PORT;
        }
        if (port == 0)
            return URL_E_PORT;
    }
    origin->port = (uint16_t)port;
    origin->host_length = (uint8_t)parts.host.length;
    for (uint32_t i = 0; i < parts.host.length; i++)
        origin->host[i] = lower(bytes[parts.host.offset + i]);
    return URL_OK;
}

bool origin_equal(const struct origin *a, const struct origin *b)
{
    if (a->scheme != b->scheme || a->port != b->port || a->host_length != b->host_length)
        return false;
    for (unsigned i = 0; i < a->host_length; i++) {
        if (a->host[i] != b->host[i])
            return false;
    }
    return true;
}

bool origin_secure(const struct origin *origin)
{
    return origin->scheme == ORIGIN_HTTPS || origin->scheme == ORIGIN_WSS;
}
