/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Addresses and origins against values written by hand from RFC 3986 and
 * rule b of Docs/spec/CFNetwork.md.
 */

#include "url.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static unsigned passed, failed;

static void check(bool ok, const char *name, const char *what)
{
    if (ok) {
        passed++;
        return;
    }
    failed++;
    printf("FAIL %s: %s\n", name, what);
}

/* The bytes of a text in a block of exactly their number. */
static uint8_t *exact(const char *text, size_t length)
{
    uint8_t *copy = malloc(length);

    if (!copy && length)
        abort();
    if (length)
        memcpy(copy, text, length);
    return copy;
}

static bool part_is(const char *url, struct url_span s, bool present, const char *expected)
{
    if (!expected)
        return !present && s.length == 0;
    return present && s.length == strlen(expected) &&
           memcmp(url + s.offset, expected, s.length) == 0;
}

/* NULL stands for a part that is not there. */
static void split(const char *url, const char *scheme, const char *userinfo, const char *host,
                  const char *port, const char *path, const char *query, const char *fragment)
{
    uint8_t *bytes = exact(url, strlen(url));
    struct url_parts p;

    check(url_split(bytes, strlen(url), &p) == URL_OK, url, "refused");
    check(part_is(url, p.scheme, true, scheme), url, "scheme");
    check(part_is(url, p.userinfo, p.has_userinfo, userinfo), url, "userinfo");
    check(part_is(url, p.host, true, host), url, "host");
    check(part_is(url, p.port, p.has_port, port), url, "port");
    check(part_is(url, p.path, true, path), url, "path");
    check(part_is(url, p.query, p.has_query, query), url, "query");
    check(part_is(url, p.fragment, p.has_fragment, fragment), url, "fragment");
    free(bytes);
}

static void refused(const char *url, size_t length, enum url_result expected)
{
    uint8_t *bytes = exact(url, length);
    struct origin o;

    check(origin_from_url(bytes, length, &o) == expected, url, "wrong verdict");
    check(o.host_length == 0 && o.port == 0, url, "a refusal left an origin behind");
    free(bytes);
}

#define REFUSED(url, expected) refused(url, sizeof(url) - 1, expected)

static void origin(const char *url, enum origin_scheme scheme, const char *host, unsigned port)
{
    uint8_t *bytes = exact(url, strlen(url));
    struct origin o;

    check(origin_from_url(bytes, strlen(url), &o) == URL_OK, url, "refused");
    check(o.scheme == scheme && o.port == port && o.host_length == strlen(host) &&
              memcmp(o.host, host, o.host_length) == 0,
          url, "wrong origin");
    check(origin_secure(&o) == (scheme == ORIGIN_HTTPS || scheme == ORIGIN_WSS), url, "secure");
    free(bytes);
}

static void same(const char *a, const char *b, bool expected)
{
    struct origin x, y;

    check(origin_from_url((const uint8_t *)a, strlen(a), &x) == URL_OK, a, "refused");
    check(origin_from_url((const uint8_t *)b, strlen(b), &y) == URL_OK, b, "refused");
    check(origin_equal(&x, &y) == expected && origin_equal(&y, &x) == expected, a,
          expected ? "should be the same origin" : "should be another origin");
}

static void sizes(void)
{
    static char url[URL_MAX_LENGTH + 2];
    size_t n = URL_MAX_LENGTH;

    memset(url, 'a', sizeof url - 1);
    memcpy(url, "http://h/", 9);
    refused(url, n + 1, URL_E_SIZE);
    {
        uint8_t *bytes = exact(url, n);
        struct url_parts p;

        check(url_split(bytes, n, &p) == URL_OK && p.path.length == n - 8, "url-64KiB", "refused");
        free(bytes);
    }
    /* A host of 255 bytes and one of 256. */
    memset(url, 'h', 400);
    memcpy(url, "http://", 7);
    {
        struct origin o;

        check(origin_from_url((const uint8_t *)url, 7 + 255, &o) == URL_OK && o.host_length == 255,
              "host-255", "refused");
    }
    refused(url, 7 + 256, URL_E_HOST);
}

/* Every byte value in the host, in the userinfo, and in the path. */
static void every_byte(void)
{
    for (unsigned c = 0; c < 256; c++) {
        char name[32];
        uint8_t url[] = "http://a_b/";
        uint8_t user[] = "http://a_b@h/";
        uint8_t path[] = "http://h/a_b";
        struct url_parts p;
        bool alnum = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
        bool graph = c > 0x20 && c < 0x7f;
        enum url_result got, want;

        url[8] = (uint8_t)c;
        got = url_split(url, sizeof url - 1, &p);
        if (!graph)
            want = URL_E_SYNTAX;
        else if (alnum || c == '-' || c == '.' || c == '_' || c == '@' || c == '/' || c == '?' ||
                 c == '#')
            want = URL_OK; /* the last four end the host or begin another */
        else if (c == ':')
            want = URL_E_PORT; /* "b" is no port */
        else
            want = URL_E_HOST;
        snprintf(name, sizeof name, "host-byte-%02x", c);
        check(got == want, name, "wrong verdict");

        user[8] = (uint8_t)c;
        got = url_split(user, sizeof user - 1, &p);
        if (!graph || (c == '@'))
            /* a second "@" is not part of a host: refused as one */
            want = graph ? URL_E_HOST : URL_E_SYNTAX;
        else if (c == '/' || c == '?' || c == '#')
            want = URL_OK; /* the host is "a" */
        else if (alnum || strchr("-._~!$&'()*+,;=:%", (int)c) != NULL)
            want = URL_OK;
        else
            want = URL_E_SYNTAX;
        snprintf(name, sizeof name, "user-byte-%02x", c);
        check(got == want, name, "wrong verdict");

        path[10] = (uint8_t)c;
        got = url_split(path, sizeof path - 1, &p);
        snprintf(name, sizeof name, "path-byte-%02x", c);
        check(got == (graph ? URL_OK : URL_E_SYNTAX), name, "wrong verdict");
    }
}

int main(void)
{
    split("http://h", "http", NULL, "h", NULL, "", NULL, NULL);
    split("http://h/", "http", NULL, "h", NULL, "/", NULL, NULL);
    split("HTTP://User:Pa%20ss@Host.Example:8080/a/b;c?d=e?f#g?h#i", "HTTP", "User:Pa%20ss",
          "Host.Example", "8080", "/a/b;c", "d=e?f", "g?h#i");
    split("http://h?q", "http", NULL, "h", NULL, "", "q", NULL);
    split("http://h#f/x?y", "http", NULL, "h", NULL, "", NULL, "f/x?y");
    split("http://h/?#", "http", NULL, "h", NULL, "/", "", "");
    split("http://h:/", "http", NULL, "h", "", "/", NULL, NULL);
    split("http://@h/", "http", "", "h", NULL, "/", NULL, NULL);
    split("http://[::1]:80/", "http", NULL, "[::1]", "80", "/", NULL, NULL);
    split("http://[::ffff:1.2.3.4]/", "http", NULL, "[::ffff:1.2.3.4]", NULL, "/", NULL, NULL);
    split("svn+ssh.x-1://h//p", "svn+ssh.x-1", NULL, "h", NULL, "//p", NULL, NULL);
    /* What follows "/" is path, also when it looks like an authority. */
    split("http://a/@b:1/", "http", NULL, "a", NULL, "/@b:1/", NULL, NULL);
    split("http://a?@b/", "http", NULL, "a", NULL, "", "@b/", NULL);

    REFUSED("", URL_E_SIZE);
    REFUSED("h", URL_E_SYNTAX);
    REFUSED("//h/", URL_E_SYNTAX);
    REFUSED("http:", URL_E_SYNTAX);
    REFUSED("http:/h/", URL_E_SYNTAX);
    REFUSED("http:///path", URL_E_HOST);
    REFUSED("http://", URL_E_HOST);
    REFUSED("http://:80/", URL_E_HOST);
    REFUSED("1http://h/", URL_E_SYNTAX);
    REFUSED("ht tp://h/", URL_E_SYNTAX);
    REFUSED("http://h/a b", URL_E_SYNTAX);
    REFUSED("http://h/\r\nX: 1", URL_E_SYNTAX);
    REFUSED("http://h/\0", URL_E_SYNTAX);
    REFUSED("http://h/\xc3\xa9", URL_E_SYNTAX);
    /* A host that another reader could take for a different one. */
    REFUSED("http://a@b@c/", URL_E_HOST);
    REFUSED("http://a\\@b/", URL_E_SYNTAX);
    REFUSED("http://a\\b/", URL_E_HOST);
    REFUSED("http://a%2eb/", URL_E_HOST);
    REFUSED("http://a%00b/", URL_E_HOST);
    REFUSED("http://a,b/", URL_E_HOST);
    REFUSED("http://::1/", URL_E_HOST);
    REFUSED("http://[::1/", URL_E_HOST);
    REFUSED("http://[]/", URL_E_HOST);
    REFUSED("http://[1]/", URL_E_HOST);
    REFUSED("http://[::1]x/", URL_E_HOST);
    REFUSED("http://[fe80::1%25en0]/", URL_E_HOST);
    REFUSED("http://[v1.x]/", URL_E_HOST);
    REFUSED("http://h:80x/", URL_E_PORT);
    REFUSED("http://h:-1/", URL_E_PORT);
    REFUSED("http://h:0/", URL_E_PORT);
    REFUSED("http://h:65536/", URL_E_PORT);
    REFUSED("http://h:4294967376/", URL_E_PORT); /* 2^32 + 80 */
    REFUSED("http://h:80:80/", URL_E_PORT);
    REFUSED("ftp://h/", URL_E_SCHEME);
    REFUSED("file://h/", URL_E_SCHEME);
    REFUSED("httpx://h/", URL_E_SCHEME);
    REFUSED("htt://h/", URL_E_SCHEME);

    origin("http://Example.COM/x", ORIGIN_HTTP, "example.com", 80);
    origin("hTTpS://h", ORIGIN_HTTPS, "h", 443);
    origin("ws://h/", ORIGIN_WS, "h", 80);
    origin("wss://h:/", ORIGIN_WSS, "h", 443);
    origin("http://u:p@h:0080/", ORIGIN_HTTP, "h", 80);
    origin("http://h:65535/", ORIGIN_HTTP, "h", 65535);
    origin("http://h:1/", ORIGIN_HTTP, "h", 1);
    origin("http://[2001:DB8::1]:8080/", ORIGIN_HTTP, "[2001:db8::1]", 8080);

    same("http://h/a", "HTTP://H:80/b?c", true);
    same("https://u:p@h/", "https://h:443/", true);
    same("http://h/", "https://h/", false);
    same("http://h:443/", "https://h/", false); /* same port, other scheme */
    same("http://h/", "http://h:81/", false);
    same("http://h/", "http://g/", false);
    same("http://h/", "http://hh/", false);
    same("http://a.h/", "http://h/", false);
    same("ws://h/", "http://h/", false);
    same("http://h./", "http://h/", false); /* when in doubt, not the same */
    same("http://[::1]/", "http://[0:0:0:0:0:0:0:1]/", false);

    sizes();
    every_byte();
    printf("cfnetwork_url: %u passed, %u failed\n", passed, failed);
    return failed != 0;
}
