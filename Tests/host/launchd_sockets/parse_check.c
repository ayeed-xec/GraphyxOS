/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* The Sockets key of a property list (sockets_parse). */

#include "check.h"
#include "fake_platform.h"
#include "sockets.h"

#include <errno.h>
#include <netinet/in.h>
#include <stdlib.h>
#include <string.h>

static struct fake_platform f;
static struct log log_state;
static struct alloc mem;
static struct socket_def *defs;
static size_t ndefs;

static int parse_as(const char *text, bool root)
{
    struct plist *value = plist_parse(&mem, (const unsigned char *)text, strlen(text), NULL);
    int error;

    CHECK(value != NULL);
    if (value == NULL) {
        return EINVAL;
    }
    f.nlogs = 0;
    log_init(&log_state, &f.p);
    error = sockets_parse(&mem, &log_state, "job", root, value, &defs, &ndefs);
    CHECK(error == 0 || (defs == NULL && ndefs == 0));
    plist_free(&mem, value);
    return error;
}

/* One socket with the keys; how many there are then. */
static size_t one(const char *keys, bool root)
{
    char text[2048];

    snprintf(text, sizeof(text), "<plist><dict><key>s</key><dict>%s</dict></dict></plist>", keys);
    CHECK_INT(parse_as(text, root), 0);
    return ndefs;
}

static void done(void)
{
    sockets_defs_free(&mem, defs, ndefs);
    defs = NULL;
    ndefs = 0;
}

#define TEXT(key, value) "<key>" key "</key><string>" value "</string>"
#define NUMBER(key, value) "<key>" key "</key><integer>" value "</integer>"

static void refused(const char *keys)
{
    CHECK_INT(one(keys, true), 0);
    CHECK(f.nlogs != 0);
    done();
}

static void test_keys(void)
{
    CHECK_INT(one("", true), 1);
    CHECK(strcmp(defs[0].name, "s") == 0 && defs[0].type == SOCKET_STREAM &&
          defs[0].family == SOCKET_ANY && !defs[0].connects && defs[0].protocol == 0 &&
          defs[0].node == NULL && defs[0].service == NULL && defs[0].path == NULL);
    done();
    CHECK_INT(one(TEXT("SockType", "dgram") TEXT("SockFamily", "IPv4v6") TEXT("SockProtocol", "UDP")
                      TEXT("SockNodeName", "localhost") TEXT("SockServiceName", "domain"),
                  false),
              1);
    CHECK(defs[0].type == SOCKET_DATAGRAM && defs[0].family == SOCKET_IPV4V6 &&
          defs[0].protocol == IPPROTO_UDP && strcmp(defs[0].node, "localhost") == 0 &&
          strcmp(defs[0].service, "domain") == 0);
    CHECK_INT(f.nlogs, 0);
    done();
    /* A number is a service, too. */
    CHECK_INT(one(NUMBER("SockServiceName", "65535"), true), 1);
    CHECK(strcmp(defs[0].service, "65535") == 0);
    done();
    refused(NUMBER("SockServiceName", "65536"));
    refused(NUMBER("SockServiceName", "-1"));
    refused(TEXT("SockServiceName", ""));
    refused("<key>SockServiceName</key><true/>");
    refused(TEXT("SockType", "Stream"));
    refused(TEXT("SockFamily", "IPv5"));
    refused(TEXT("SockProtocol", "SCTP"));
    refused(TEXT("SockPassive", "false"));
    refused("<key>SockPassive</key><false/>");
    refused("<key>SockPassive</key><false/>" TEXT("SockNodeName", "h"));
    CHECK_INT(one("<key>SockPassive</key><false/>" TEXT("SockNodeName", "h")
                      NUMBER("SockServiceName", "1"),
                  true),
              1);
    CHECK(defs[0].connects);
    done();
    /* The type follows from the protocol, but does not give way to it. */
    CHECK_INT(one(TEXT("SockProtocol", "UDP"), true), 1);
    CHECK(defs[0].type == SOCKET_DATAGRAM);
    done();
    refused(TEXT("SockProtocol", "UDP") TEXT("SockType", "stream"));
    refused(TEXT("SockProtocol", "TCP") TEXT("SockType", "dgram"));
}

static void test_path_keys(void)
{
    char path[200];
    char keys[300];

    CHECK_INT(one(TEXT("SockPathName", "/var/run/a") NUMBER("SockPathMode", "49663")
                      NUMBER("SockPathOwner", "501") NUMBER("SockPathGroup", "20"),
                  true),
              1);
    CHECK(defs[0].family == SOCKET_UNIX && defs[0].mode_set && defs[0].mode == 0777 &&
          defs[0].owner_set && defs[0].owner == 501 && defs[0].group_set && defs[0].group == 20);
    done();
    /* A user's job cannot give the socket away. */
    CHECK_INT(one(TEXT("SockPathName", "/tmp/a") NUMBER("SockPathOwner", "0")
                      NUMBER("SockPathGroup", "0"),
                  false),
              1);
    CHECK(!defs[0].owner_set && !defs[0].group_set);
    CHECK_INT(f.nlogs, 2);
    done();
    refused(TEXT("SockPathName", "tmp/a"));
    refused(TEXT("SockPathName", "/tmp/"));
    refused(TEXT("SockPathName", "/tmp/.."));
    refused(TEXT("SockPathName", "/tmp/."));
    refused(TEXT("SockPathName", "/a") TEXT("SockFamily", "IPv4"));
    refused(TEXT("SockPathName", "/a") TEXT("SockNodeName", "h"));
    refused(TEXT("SockFamily", "Unix"));
    refused(TEXT("SockPathName", "/a") NUMBER("SockPathMode", "65536"));
    refused(TEXT("SockPathName", "/a") NUMBER("SockPathOwner", "4294967295"));
    refused(TEXT("SockPathName", "/a") NUMBER("SockPathOwner", "-2"));
    for (size_t length = 102; length <= 105; length++) {
        memset(path, 'x', sizeof(path));
        path[0] = '/';
        path[length] = '\0';
        snprintf(keys, sizeof(keys), TEXT("SockPathName", "%s"), path);
        CHECK_INT(one(keys, true), length <= 103 ? 1 : 0);
        done();
    }
}

static void test_unsupported(void)
{
    CHECK_INT(one("<key>Bonjour</key><true/>" TEXT("MulticastGroup", "224.0.0.1")
                      NUMBER("SockServiceName", "22"),
                  true),
              1);
    CHECK_INT(fake_log_count_with(&f, "not supported"), 2);
    done();
    /* It would be a port that the author never meant to open. */
    refused(TEXT("SecureSocketWithKey", "SOCKET"));
}

static void test_values(void)
{
    static char text[40000];
    char name[200];
    size_t at;

    /* What is wrong is left out alone. */
    CHECK_INT(parse_as("<plist><dict><key>a</key><array><dict/><string>x</string><dict>"
                       "<key>SockType</key><integer>1</integer></dict><dict/></array>"
                       "<key></key><dict/><key>b</key><dict/><key>c</key><true/></dict></plist>",
                       true),
              0);
    CHECK_INT(ndefs, 3);
    CHECK(strcmp(defs[0].name, "a") == 0 && strcmp(defs[1].name, "a") == 0 &&
          strcmp(defs[2].name, "b") == 0);
    done();
    CHECK_INT(parse_as("<plist><array/></plist>", true), 0);
    CHECK_INT(ndefs, 0);
    done();
    for (size_t length = 126; length <= 129; length++) {
        memset(name, 'n', sizeof(name));
        name[length] = '\0';
        snprintf(text, sizeof(text), "<plist><dict><key>%s</key><dict/></dict></plist>", name);
        CHECK_INT(parse_as(text, true), 0);
        CHECK_INT(ndefs, length < SOCKET_NAME_MAX ? 1 : 0);
        done();
    }
    at = (size_t)snprintf(text, sizeof(text), "<plist><dict><key>a</key><array>");
    for (int i = 0; i < 100; i++) {
        at += (size_t)snprintf(text + at, sizeof(text) - at, "<dict/>");
    }
    snprintf(text + at, sizeof(text) - at, "</array></dict></plist>");
    CHECK_INT(parse_as(text, true), 0);
    CHECK_INT(ndefs, JOB_SOCKETS_MAX);
    done();
}

#define EVERYTHING                                                                                 \
    "<plist><dict><key>a</key><array><dict>" TEXT("SockNodeName", "h")                             \
        TEXT("SockServiceName", "s") "</dict><dict>" TEXT("SockPathName", "/a/b")                  \
            NUMBER("SockPathMode", "384") "</dict></array><key>b</key><dict>" NUMBER(              \
                "SockServiceName", "80") TEXT("SockFamily", "IPv6") "</dict></dict></plist>"

static void test_no_memory(void)
{
    struct plist *value =
        plist_parse(&mem, (const unsigned char *)EVERYTHING, sizeof(EVERYTHING) - 1, NULL);
    long before = f.live;
    int failed = 0;

    log_init(&log_state, &f.p);
    for (long at = 1;; at++) {
        int error;

        f.fail_at = f.alloc_calls + at;
        error = sockets_parse(&mem, &log_state, "job", true, value, &defs, &ndefs);
        f.fail_at = 0;
        if (error == 0) {
            CHECK_INT(ndefs, 3);
            break;
        }
        failed++;
        CHECK_INT(error, ENOMEM);
        CHECK(defs == NULL && ndefs == 0);
        CHECK_INT(f.live, before);
    }
    CHECK(failed >= 9);
    done();
    plist_free(&mem, value);
    CHECK_INT(f.live, 0);
}

/* What it lets through is what launchd_sockets takes. */
static void test_fuzz(void)
{
    static const char *const pieces[] = {
        "SockType",  "SockFamily", "SockPathName", "SockProtocol", "SockNodeName", "SockPassive",
        "<true/>",   "<false/>",   "<dict>",       "</dict>",      "<array>",      "</array>",
        "stream",    "dgram",      "IPv4v6",       "Unix",         "UDP",          "/x/",
        "<integer>", "</integer>", "SockPathMode", "SockPathOwner"};
    uint64_t seed = 77;
    size_t made = 0;

    for (int round = 0; round < 30000; round++) {
        char text[sizeof(EVERYTHING) + 64] = EVERYTHING;
        size_t length = sizeof(EVERYTHING) - 1;
        struct plist *value;

        for (uint32_t n = 1 + next_random(&seed) % 3; n != 0; n--) {
            const char *piece = pieces[next_random(&seed) % (sizeof(pieces) / sizeof(pieces[0]))];
            size_t at = next_random(&seed) % (length - 16);

            if (next_random(&seed) % 2 == 0) {
                /* At the start of a word. */
                while (at > 0 && text[at] != '<' && text[at - 1] != '>') {
                    at--;
                }
            }
            memcpy(text + at, piece, strlen(piece));
        }
        value = plist_parse(&mem, (const unsigned char *)text, length, NULL);
        if (value == NULL) {
            continue;
        }
        CHECK_INT(sockets_parse(&mem, &log_state, "job", round % 2 == 0, value, &defs, &ndefs), 0);
        plist_free(&mem, value);
        for (size_t i = 0; i < ndefs; i++) {
            CHECK((defs[i].path != NULL) == (defs[i].family == SOCKET_UNIX));
            CHECK(defs[i].mode <= 0777);
            made++;
        }
        done();
    }
    CHECK(made > 1000);
    CHECK_INT(f.live, 0);
}

void run_parse_tests(void)
{
    fake_platform_init(&f);
    mem = platform_alloc(&f.p);
    test_keys();
    test_path_keys();
    test_unsupported();
    test_values();
    test_no_memory();
    test_fuzz();
    fake_platform_free(&f);
}
