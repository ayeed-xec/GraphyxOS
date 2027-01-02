/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* control.c, request by request: keys, rights, replies, memory and random bytes. */

#include "control_check.h"
#include "control_wire.h"
#include "samples.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>

#define ID 0xfeedfacecafe0001ull
#define OK "{version:1u error:0}"

static struct world w;
static struct message m;

/* Sends m and compares the whole reply. */
static void expect(int line, uid_t euid, uint64_t scope, const char *want)
{
    char *text;

    (void)world_send(&w, m.bytes, m.length, euid, scope);
    text = w.bytes != NULL ? reply_text(w.bytes, w.length, ID) : NULL;
    checks++;
    if (text == NULL || strcmp(text, want) != 0) {
        failures++;
        printf("%s:%d: failed: got %s\n    want %s\n", __FILE__, line,
               text != NULL ? text : "nothing", want);
    }
    free(text);
}

/* The error of the reply to m, or -1 without one. */
static long send_for_error(uid_t euid, uint64_t scope)
{
    static const char start[] = "{version:1u error:";
    char *text;
    long error = -1;

    (void)world_send(&w, m.bytes, m.length, euid, scope);
    text = w.bytes != NULL ? reply_text(w.bytes, w.length, ID) : NULL;
    if (text != NULL && strncmp(text, start, sizeof(start) - 1) == 0) {
        error = strtol(text + sizeof(start) - 1, NULL, 10);
    }
    free(text);
    return error;
}

#define MAKE(...)                                                                                  \
    (message_begin(&m, ID), message_add(&m, "version", "u", (uint64_t)1, __VA_ARGS__, NULL))
#define ASK(euid, scope, want, ...) (MAKE(__VA_ARGS__), expect(__LINE__, euid, scope, want))
#define ASK_ERROR(euid, scope, want, ...)                                                          \
    do {                                                                                           \
        MAKE(__VA_ARGS__);                                                                         \
        CHECK_INT(send_for_error(euid, scope), want);                                              \
    } while (0)
#define CHECK_CALL(want) CHECK(strcmp(w.call, want) == 0)

/* ---- what each op does and answers ---- */

static void test_changes(void)
{
    sample_world(&w);
    w.wait_pid = 321;
    ASK(0, 0, OK, "op", "s", "bootstrap", "target", "s", "user/700");
    CHECK_CALL("create user/700");
    ASK_ERROR(0, 0, EALREADY, "op", "s", "bootstrap", "target", "s", "user/501");
    ASK(0, 0, "{version:1u error:0 label:\"n\" disabled:false}", "op", "s", "bootstrap", "target",
        "s", "gui/501", "plist", "d", "n", (size_t)1);
    CHECK_CALL("load n in scope 2");
    /* An override says whether it is disabled, not only the plist. */
    ASK(0, 0, "{version:1u error:0 label:\"z\" disabled:true}", "op", "s", "bootstrap", "target",
        "s", "system", "plist", "d", "z", (size_t)1);
    ASK(501, 2, "{version:1u error:0 label:\"p\"}", "op", "s", "submit", "plist", "d", "p",
        (size_t)1);
    CHECK_CALL("load p in scope 2");
    /* "launchctl load" of a user: the domain of the port, and -F. */
    ASK(501, 2, "{version:1u error:0 label:\"q\" disabled:false}", "op", "s", "bootstrap", "plist",
        "d", "q", (size_t)1, "force", "b", 1);
    CHECK_CALL("force q in scope 2");
    ASK_ERROR(501, 0, EPERM, "op", "s", "bootstrap", "plist", "d", "q", (size_t)1);
    ASK_ERROR(0, 0, EINVAL, "op", "s", "bootstrap", "plist", "d", "q", (size_t)1, "force", "s",
              "yes");
    ASK_ERROR(0, 0, EINVAL, "op", "s", "bootstrap");
    ASK(0, 0, "{version:1u error:0 pid:321}", "op", "s", "kickstart", "target", "s", "system/b");
    CHECK_CALL("run b");
    ASK(0, 0, "{version:1u error:0 pid:321}", "op", "s", "kickstart", "target", "s", "system/b",
        "kill", "b", 1);
    CHECK_CALL("kill and run b");
    ASK(0, 0, OK, "op", "s", "kill", "target", "s", "system/a", "signal", "i", (int64_t)31);
    CHECK_CALL("signal 31 to a");
    ASK(0, 0, OK, "op", "s", "start", "label", "s", "a");
    CHECK_CALL("start a");
    ASK(0, 0, OK, "op", "s", "stop", "label", "s", "a");
    CHECK_CALL("stop a");
    ASK(0, 0, "{version:1u error:0 saved:true}", "op", "s", "enable", "target", "s", "gui/501/no");
    CHECK_CALL("enable no in scope 2");
    ASK(0, 0, "{version:1u error:0 saved:true}", "op", "s", "disable", "target", "s", "system/b");
    CHECK_CALL("disable b in scope 0");
    ASK(0, 0, OK, "op", "s", "remove", "label", "s", "a");
    CHECK_CALL("remove a in scope 0");
    ASK_ERROR(0, 0, MANAGE_NO_SERVICE, "op", "s", "remove", "label", "s", "a");
    ASK(0, 0, OK, "op", "s", "bootout", "target", "s", "system/b");
    CHECK_CALL("remove b in scope 0");
    ASK(501, 0, OK, "op", "s", "bootout", "target", "s", "gui/501");
    CHECK_CALL("end scope 2");
    ASK_ERROR(501, 0, MANAGE_NO_DOMAIN, "op", "s", "bootout", "target", "s", "gui/501");
    ASK_ERROR(501, 0, MANAGE_NO_DOMAIN, "op", "s", "bootout", "target", "s", "gui/501/g");
    ASK_ERROR(0, 0, ENOTSUP, "op", "s", "bootout", "target", "s", "system");
    CHECK_CALL("");
    world_end(&w);
}

static void test_refusals(void)
{
    static const char *const ops[] = {"kickstart", "enable", "disable", "bootout"};

    /* What manage.c refuses is passed on, and leaves no record. */
    CHECK_INT(EBUSY, 16);
    sample_world(&w);
    w.error = EAGAIN; /* a domain that is not ready */
    ASK_ERROR(0, 0, EAGAIN, "op", "s", "submit", "plist", "d", "n", (size_t)1);
    w.error = EBUSY;
    w.why = "no Label";
    ASK(0, 0, "{version:1u error:16 reason:\"no Label\"}", "op", "s", "submit", "plist", "d", "n",
        (size_t)1);
    w.why = NULL;
    for (int round = 0; round < 300; round++) {
        long live = w.f.live;

        for (size_t i = 0; i < 4; i++) {
            ASK(0, 0, "{version:1u error:16}", "op", "s", ops[i], "target", "s", "system/a");
        }
        ASK(0, 0, "{version:1u error:16}", "op", "s", "bootstrap", "target", "s", "user/700");
        ASK(0, 0, "{version:1u error:16}", "op", "s", "remove", "label", "s", "a");
        ASK(0, 0, "{version:1u error:16}", "op", "s", "bootout", "target", "s", "gui/501");
        ASK(0, 0, "{version:1u error:16}", "op", "s", "start", "label", "s", "a");
        ASK(0, 0, "{version:1u error:16}", "op", "s", "stop", "label", "s", "a");
        ASK(0, 0, "{version:1u error:16}", "op", "s", "kill", "target", "s", "system/a", "signal",
            "i", (int64_t)1);
        CHECK_INT(w.f.live, live);
    }
    world_end(&w);
}

#define A_EXIT "last_exit_status:2 last_exit_signal:9"
#define A_REDUCED                                                                                  \
    "{version:1u error:0 service:{label:\"a\" domain:\"system\" state:\"running\" "                \
    "program:\"/sbin/a\" pid:10 runs:3u crashes:1u " A_EXIT                                        \
    " because:\"kickstart\" throttle_ms:10000u exit_timeout_ms:20000u disabled:false "             \
    "endpoints:[{name:\"org.example.a\" active:false}]"
#define SYSTEM_LIST "services:[{label:\"a\" pid:10 " A_EXIT "} {label:\"b\"}]"

static void test_descriptions(void)
{
    sample_world(&w);
    ASK(0, 0,
        A_REDUCED " arguments:[\"/sbin/a\" \"--key=SECRET\"] "
                  "environment:[\"PATH=/bin\" \"TOKEN=SECRET\"]}}",
        "op", "s", "print", "target", "s", "system/a");
    ASK(501, 0, A_REDUCED "}}", "op", "s", "list", "label", "s", "a", "target", "s", "system");
    ASK(0, 0,
        "{version:1u error:0 domain:{target:\"system\" type:\"System\" "
        "environment:[\"NAME=SECRET\"] " SYSTEM_LIST
        " endpoints:[{name:\"org.example.a\" active:false label:\"a\"}]}}",
        "op", "s", "print", "target", "s", "system");
    ASK(502, 0,
        "{version:1u error:0 domain:{target:\"system\" type:\"System\" " SYSTEM_LIST
        " endpoints:[{name:\"org.example.a\" active:false label:\"a\"}]}}",
        "op", "s", "print", "target", "s", "system");
    ASK(501, 0,
        "{version:1u error:0 domain:{target:\"gui/501\" type:\"Aqua\" parent:\"user/501\" "
        "environment:[\"NAME=SECRET\"] services:[{label:\"g\"}] "
        "endpoints:[{name:\"org.example.g\" active:false label:\"g\"}]}}",
        "op", "s", "print", "target", "s", "gui/501");
    ASK(0, 0,
        "{version:1u error:0 domain:{target:\"pid/77\" type:\"none\" parent:\"system\" "
        "services:[{label:\"x\"}] endpoints:[]}}",
        "op", "s", "print", "target", "s", "pid/77");
    ASK(501, 0, "{version:1u error:0 services:{a:false z:true}}", "op", "s", "print-disabled",
        "target", "s", "system");
    overrides_break(manage_overrides(&w.rt, &w.system), "it is too large", 0);
    ASK(501, 0, "{version:1u error:0 services:{a:false z:true} problem:\"it is too large\"}", "op",
        "s", "print-disabled", "target", "s", "system");
    overrides_break(manage_overrides(&w.rt, &w.system), "it could not be read", 5);
    ASK(501, 0,
        "{version:1u error:0 services:{a:false z:true} problem:\"it could not be read\" "
        "problem_error:5}",
        "op", "s", "print-disabled", "target", "s", "system");
    overrides_break(manage_overrides(&w.rt, &w.system), NULL, 0);
    ASK(501, 0, "{version:1u error:0 because:\"(not started)\"}", "op", "s", "blame", "target", "s",
        "system/b");
    ASK(0, 0, "{version:1u error:0 " SYSTEM_LIST "}", "op", "s", "list");
    /* A name that another job had first is not this one's. */
    world_name(&w, w.system.last, "org.example.a");
    ASK(0, 0,
        "{version:1u error:0 service:{label:\"b\" domain:\"system\" state:\"loaded\" runs:0u "
        "crashes:0u because:\"(not started)\" throttle_ms:0u exit_timeout_ms:0u disabled:false "
        "endpoints:[] arguments:[] environment:[]}}",
        "op", "s", "print", "target", "s", "system/b");
    ASK_ERROR(0, 0, MANAGE_NO_SERVICE, "op", "s", "list", "label", "s", "none");
    ASK_ERROR(0, 0, MANAGE_NO_SERVICE, "op", "s", "print", "target", "s", "system/none");
    ASK_ERROR(0, 0, MANAGE_NO_DOMAIN, "op", "s", "print", "target", "s", "gui/9/none");
    ASK_ERROR(0, 0, MANAGE_NO_DOMAIN, "op", "s", "print", "target", "s", "gui/9");
    world_end(&w);
}

static void test_environment(void)
{
    sample_world(&w);
    ASK(501, 1, OK, "op", "s", "setenv", "name", "s", "LANG", "value", "s", "de");
    ASK(501, 1, "{version:1u error:0 value:\"de\"}", "op", "s", "getenv", "name", "s", "LANG");
    ASK_ERROR(501, 2, ENOENT, "op", "s", "getenv", "name", "s", "LANG");
    ASK(501, 1, OK, "op", "s", "setenv", "name", "s", "LANG", "value", "s", "");
    ASK(501, 1, "{version:1u error:0 value:\"\"}", "op", "s", "getenv", "name", "s", "LANG");
    ASK(501, 1, OK, "op", "s", "unsetenv", "name", "s", "LANG");
    ASK_ERROR(501, 1, ENOENT, "op", "s", "unsetenv", "name", "s", "LANG");
    ASK_ERROR(501, 1, EINVAL, "op", "s", "setenv", "name", "s", "A=B", "value", "s", "");
    ASK_ERROR(501, 1, EINVAL, "op", "s", "setenv", "name", "s", "", "value", "s", "");
    ASK_ERROR(502, 0, EPERM, "op", "s", "getenv", "name", "s", "NAME");
    world_end(&w);
}

#define NONE " hard:18446744073709551615u}"

static void test_limit(void)
{
    sample_world(&w);
    ASK(502, 0, "{version:1u error:0 limits:[{name:\"maxfiles\" soft:15u" NONE "]}", "op", "s",
        "limit", "name", "s", "maxfiles");
    ASK(502, 3,
        "{version:1u error:0 limits:[{name:\"cpu\" soft:11u" NONE
        " {name:\"filesize\" soft:13u" NONE " {name:\"data\" soft:12u" NONE
        " {name:\"stack\" soft:18u" NONE " {name:\"core\" soft:10u" NONE
        " {name:\"rss\" soft:17u" NONE " {name:\"memlock\" soft:14u" NONE
        " {name:\"maxproc\" soft:16u" NONE " {name:\"maxfiles\" soft:15u" NONE "]}",
        "op", "s", "limit");
    ASK(0, 0, OK, "op", "s", "limit", "name", "s", "core", "soft", "u", (uint64_t)5);
    CHECK(w.limits[LIMIT_CORE].soft == 5 && w.limits[LIMIT_CORE].hard == -1);
    ASK(0, 0, OK, "op", "s", "limit", "name", "s", "core", "soft", "u", (uint64_t)6, "hard", "u",
        (uint64_t)7);
    CHECK(w.limits[LIMIT_CORE].soft == 6 && w.limits[LIMIT_CORE].hard == 7);
    ASK(0, 0, OK, "op", "s", "limit", "name", "s", "core", "hard", "u", UINT64_MAX);
    CHECK(w.limits[LIMIT_CORE].soft == 6 && w.limits[LIMIT_CORE].hard == -1);
    w.changes = 0;
    ASK_ERROR(0, 0, EINVAL, "op", "s", "limit", "soft", "u", (uint64_t)5);
    ASK_ERROR(0, 0, EINVAL, "op", "s", "limit", "name", "s", "cores", "soft", "u", (uint64_t)5);
    ASK_ERROR(0, 0, EINVAL, "op", "s", "limit", "name", "s", "a name that is far too long");
    ASK_ERROR(0, 0, EINVAL, "op", "s", "limit", "name", "s", "core", "soft", "u",
              (uint64_t)INT64_MAX + 1);
    ASK_ERROR(0, 0, EINVAL, "op", "s", "limit", "name", "s", "core", "soft", "u", (uint64_t)8,
              "hard", "u", (uint64_t)7);
    ASK_ERROR(0, 0, EINVAL, "op", "s", "limit", "name", "s", "core", "soft", "u", UINT64_MAX,
              "hard", "u", (uint64_t)7);
    ASK_ERROR(0, 0, EINVAL, "op", "s", "limit", "target", "s", "user/501");
    ASK_ERROR(0, 0, 0, "op", "s", "limit", "target", "s", "system");
    CHECK_INT(w.changes, 0);
    w.limit_error = EIO;
    ASK_ERROR(0, 0, EIO, "op", "s", "limit");
    ASK_ERROR(0, 0, ENOTSUP, "op", "s", "reboot", "mode", "s", "userspace");
    ASK_ERROR(0, 0, ENOTSUP, "op", "s", "reboot", "mode", "s", "logout");
    ASK_ERROR(0, 0, ENOTSUP, "op", "s", "reboot", "mode", "s", "apps");
    ASK_ERROR(0, 0, EINVAL, "op", "s", "reboot", "mode", "s", "Halt");
    ASK_ERROR(0, 0, EINVAL, "op", "s", "reboot", "mode", "s",
              "a name that is far too long for any mode that there is or will be");
    CHECK_INT(w.shutdowns, 0);
    ASK_ERROR(0, 0, 0, "op", "s", "reboot");
    CHECK_INT(w.shutdown_mode, SHUTDOWN_RESTART);
    ASK_ERROR(0, 0, 0, "op", "s", "reboot", "mode", "s", "restart");
    CHECK_INT(w.shutdown_mode, SHUTDOWN_RESTART);
    ASK_ERROR(0, 0, 0, "op", "s", "reboot", "mode", "s", "halt");
    CHECK_INT(w.shutdown_mode, SHUTDOWN_HALT);
    CHECK_INT(w.shutdowns, 3);
    w.shutdown_error = EALREADY;
    ASK_ERROR(0, 0, EALREADY, "op", "s", "reboot");
    world_end(&w);
}

/* ---- the frame of a request ---- */

static void test_frame(void)
{
    static const char *const names[] = {"",     "prin",  "printt",  "PRINT",
                                        "load", "list ", "print\n", "limit-set"};
    size_t dropped;

    sample_world(&w);
    message_begin(&m, ID);
    CHECK_INT(send_for_error(0, 0), EINVAL);
    message_add(&m, "version", "u", (uint64_t)2, NULL);
    CHECK_INT(send_for_error(0, 0), EPROTONOSUPPORT);
    message_begin(&m, ID);
    message_add(&m, "version", "i", (int64_t)1, "op", "s", "list", NULL);
    CHECK_INT(send_for_error(0, 0), EINVAL);
    ASK_ERROR(0, 0, EINVAL, "target", "s", "system");
    ASK_ERROR(0, 0, EINVAL, "op", "i", (int64_t)1);
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
        ASK_ERROR(0, 0, ENOTSUP, "op", "s", names[i]);
    }
    ASK_ERROR(0, 0, ENOTSUP, "op", "s", "a name that is longer than any operation has");
    /* A key that launchd does not know changes nothing. */
    ASK(0, 0, OK, "op", "s", "stop", "label", "s", "a", "colour", "i", (int64_t)3);

    /* What is no request at all gets no reply; a bad one of ours gets the reason. */
    dropped = w.ndropped;
    MAKE("op", "s", "list");
    m.bytes[0] = 'Y';
    CHECK_INT(send_for_error(0, 0), -1);
    (void)world_send(&w, NULL, 0, 0, 0);
    CHECK_INT(w.ndropped, dropped + 2);
    MAKE("op", "s", "list");
    message_raw(&m, "", 1);
    CHECK_INT(send_for_error(0, 0), EPROTO);
    MAKE("op", "s", "list");
    message_set_u32(&m, 12, 1); /* a port */
    CHECK_INT(send_for_error(0, 0), EPROTO);
    MAKE("op", "s", "list", "op", "s", "list");
    CHECK_INT(send_for_error(0, 0), EPROTO);
    message_begin(&m, ID);
    m.length = CONTROL_REQUEST_MAX + 1;
    memset(m.bytes + 29, 0, m.length - 29);
    CHECK_INT(send_for_error(0, 0), EMSGSIZE);
    world_end(&w);
}

/* Which kind of target each op takes: a domain, a service, none. */
static void test_targets(void)
{
    static const struct {
        const char *op;
        bool domain;
        bool service;
        bool none;
    } cases[] = {
        {"bootstrap", true, false, true},  {"bootout", true, true, false},
        {"enable", false, true, false},    {"disable", false, true, false},
        {"kickstart", false, true, false}, {"kill", false, true, false},
        {"print", true, true, false},      {"print-disabled", true, false, false},
        {"blame", false, true, false},     {"list", true, false, true},
        {"setenv", true, false, true},     {"getenv", true, false, true},
        {"unsetenv", true, false, true},   {"submit", true, false, true},
        {"remove", true, false, true},     {"start", true, false, true},
        {"stop", true, false, true},       {"wait-exit", false, true, false},
    };
    static const char *const bad[] = {"",        "syste",       "system/",   "user",
                                      "user/",   "user/x",      "user/-1",   "gui/501/a/b",
                                      "/system", "system/a\tb", "user/501 ", "user/99999999999"};

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        const char *op = cases[i].op;

        for (int kind = 0; kind < 3; kind++) {
            bool good = kind == 0 ? cases[i].domain : kind == 1 ? cases[i].service : cases[i].none;
            long error;

            MAKE("op", "s", op, "label", "s", "c", "name", "s", "N", "value", "s", "V", "signal",
                 "i", (int64_t)1, "plist", "d", "c", (size_t)1);
            if (kind != 2) {
                message_add(&m, "target", "s", kind == 0 ? "gui/501" : "gui/501/c", NULL);
            }
            sample_world(&w);
            (void)world_service(&w, &w.gui, "c");
            error = send_for_error(0, 2);
            if (good) {
                CHECK(error == 0 || error == ENOENT);
            }
            else {
                CHECK_INT(error, EINVAL);
                CHECK_INT(w.changes + w.lookups, 0);
            }
            world_end(&w);
        }
        sample_world(&w);
        for (size_t j = 0; j < sizeof(bad) / sizeof(bad[0]); j++) {
            ASK_ERROR(0, 0, EINVAL, "op", "s", op, "label", "s", "a", "target", "s", bad[j]);
        }
        ASK_ERROR(0, 0, EINVAL, "op", "s", op, "label", "s", "a", "target", "i", (int64_t)0);
        ASK_ERROR(0, 0, ENOTSUP, "op", "s", op, "label", "s", "a", "target", "s", "login/1");
        CHECK_INT(w.changes, 0);
        world_end(&w);
    }
}

static void add_typed(const char *key, char type)
{
    switch (type) {
    case 's':
        message_add(&m, key, "s", "a", NULL);
        break;
    case 'd':
        message_add(&m, key, "d", "a", (size_t)1, NULL);
        break;
    case 'b':
        message_add(&m, key, "b", 1, NULL);
        break;
    case 'i':
        message_add(&m, key, "i", (int64_t)1, NULL);
        break;
    case 'u':
        message_add(&m, key, "u", (uint64_t)1, NULL);
        break;
    default:
        message_add(&m, key, "0", NULL);
        break;
    }
}

/* A key that is not there, or has any other type, for every op that has it. */
static void test_keys(void)
{
    static const struct {
        const char *op;
        const char *target; /* or NULL */
        const char *key;
        char type;
        bool optional;
        const char *with; /* a string key that is there as well, or NULL */
    } cases[] = {
        {"submit", NULL, "plist", 'd', false, NULL},
        {"bootstrap", "user/700", "plist", 'd', true, NULL},
        {"kickstart", "system/a", "kill", 'b', true, NULL},
        {"kill", "system/a", "signal", 'i', false, NULL},
        {"list", NULL, "label", 's', true, NULL},
        {"remove", NULL, "label", 's', false, NULL},
        {"start", NULL, "label", 's', false, NULL},
        {"stop", NULL, "label", 's', false, NULL},
        {"setenv", NULL, "name", 's', false, "value"},
        {"setenv", NULL, "value", 's', false, "name"},
        {"getenv", NULL, "name", 's', false, NULL},
        {"unsetenv", NULL, "name", 's', false, NULL},
        {"limit", NULL, "name", 's', true, NULL},
        {"limit", NULL, "soft", 'u', true, NULL},
        {"limit", NULL, "hard", 'u', true, NULL},
        {"reboot", NULL, "mode", 's', true, NULL},
    };
    static const char types[] = "-sidub0"; /* '-': not there */
    char label[LABEL_MAX + 1];

    sample_world(&w);
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        for (const char *type = types; *type != '\0'; type++) {
            long error;

            if (*type == cases[i].type) {
                continue;
            }
            message_begin(&m, ID);
            message_add(&m, "version", "u", (uint64_t)1, "op", "s", cases[i].op, NULL);
            if (cases[i].target != NULL) {
                message_add(&m, "target", "s", cases[i].target, NULL);
            }
            if (cases[i].with != NULL) {
                message_add(&m, cases[i].with, "s", "X", NULL);
            }
            if (*type != '-') {
                add_typed(cases[i].key, *type);
            }
            w.changes = 0;
            error = send_for_error(0, 0);
            if (*type == '-' && cases[i].optional) {
                CHECK(error == 0 || error == ENOTSUP); /* reboot */
            }
            else {
                CHECK_INT(error, EINVAL);
                CHECK_INT(w.changes, 0);
            }
        }
    }
    ASK_ERROR(0, 0, EINVAL, "op", "s", "kill", "target", "s", "system/a", "signal", "i",
              (int64_t)0);
    ASK_ERROR(0, 0, EINVAL, "op", "s", "kill", "target", "s", "system/a", "signal", "i",
              (int64_t)32);
    ASK_ERROR(0, 0, EINVAL, "op", "s", "kill", "target", "s", "system/a", "signal", "i",
              (int64_t)1 << 32 | 9);
    ASK_ERROR(0, 0, EINVAL, "op", "s", "stop", "label", "s", "");
    ASK_ERROR(0, 0, EINVAL, "op", "s", "stop", "label", "s", "a/b");
    memset(label, 'l', LABEL_MAX);
    label[LABEL_MAX] = '\0';
    ASK_ERROR(0, 0, EINVAL, "op", "s", "stop", "label", "s", label);
    label[LABEL_MAX - 1] = '\0';
    ASK_ERROR(0, 0, MANAGE_NO_SERVICE, "op", "s", "stop", "label", "s", label);
    world_end(&w);
}

/* ---- rights ---- */

/*
 * The table of "Who may do what", written out: for system, user/501, gui/501 and
 * pid/77, what uid 0, 501 and 502 get. y: allowed, p: EPERM, s: ENOTSUP.
 */
static void test_rights(void)
{
    static const struct {
        const char *op;
        const char *cells;
        bool service; /* the label is in the target */
        bool plist;
    } rows[] = {
        {"bootstrap", "ypp yyp ypp spp", false, false},
        {"bootstrap", "ypp yyp yyp spp", false, true},
        {"submit", "ypp yyp yyp spp", false, true},
        {"bootout", "ypp yyp yyp spp", true, false},
        {"bootout", "spp yyp yyp spp", false, false}, /* launchd does not end the system */
        {"enable", "ypp yyp yyp spp", true, false},
        {"disable", "ypp yyp yyp spp", true, false},
        {"kickstart", "ypp yyp yyp spp", true, false},
        {"kill", "ypp yyp yyp spp", true, false},
        {"wait-exit", "ypp yyp yyp spp", true, false},
        {"remove", "ypp yyp yyp spp", false, false},
        {"start", "ypp yyp yyp spp", false, false},
        {"stop", "ypp yyp yyp spp", false, false},
        {"setenv", "ypp yyp yyp spp", false, false},
        {"unsetenv", "ypp yyp yyp spp", false, false},
        {"getenv", "ypp yyp yyp spp", false, false},
        {"print", "yyy yyp yyp ypp", false, false},
        {"print", "yyy yyp yyp ypp", true, false},
        {"print-disabled", "yyy yyp yyp spp", false, false},
        {"blame", "yyy yyp yyp spp", true, false},
        {"list", "yyy yyp yyp spp", false, false},
    };
    static const char *const targets[] = {"system", "user/501", "gui/501", "pid/77"};
    static const uid_t uids[] = {0, 501, 502};

    for (size_t i = 0; i < sizeof(rows) / sizeof(rows[0]); i++) {
        /* The second time no domain is there but system: a refusal must not tell. */
        for (size_t cell = 0; cell < 24; cell++) {
            size_t which = cell % 12 / 3;
            bool absent = cell >= 12;
            char want = rows[i].cells[which * 4 + cell % 3];
            struct domain *all[] = {&w.system, &w.user, &w.gui, &w.client};
            char target[64];
            long error;

            sample_world(&w);
            (void)world_service(&w, all[which], "c");
            w.user.ended = w.gui.ended = w.client.ended = absent;
            (void)snprintf(target, sizeof(target), "%s%s", targets[which],
                           rows[i].service ? "/c" : "");
            MAKE("op", "s", rows[i].op, "target", "s", target, "name", "s", "NAME", "value", "s",
                 "v", "signal", "i", (int64_t)1);
            if (rows[i].plist) {
                message_add(&m, "plist", "d", "n", (size_t)1, NULL);
            }
            if (strcmp(rows[i].op, "remove") == 0 || strcmp(rows[i].op, "start") == 0 ||
                strcmp(rows[i].op, "stop") == 0) {
                message_add(&m, "label", "s", "c", NULL);
            }
            error = send_for_error(uids[cell % 3], 0);
            if (want == 'y') {
                CHECK(error == 0 || error == EALREADY || (absent && error == MANAGE_NO_DOMAIN));
            }
            else {
                CHECK_INT(error, want == 'p' ? EPERM : ENOTSUP);
                CHECK_INT(w.lookups + w.changes, 0);
            }
            world_end(&w);
        }
    }
    sample_world(&w);
    for (size_t i = 0; i < 3; i++) {
        ASK_ERROR(uids[i], 0, 0, "op", "s", "limit");
        ASK_ERROR(uids[i], 0, i == 0 ? 0 : EPERM, "op", "s", "limit", "name", "s", "cpu", "hard",
                  "u", (uint64_t)20);
        /* A bad value asks for a change all the same. */
        ASK_ERROR(uids[i], 0, i == 0 ? EINVAL : EPERM, "op", "s", "limit", "name", "s", "cpu",
                  "hard", "s", "20");
        ASK_ERROR(uids[i], 0, i == 0 ? 0 : EPERM, "op", "s", "reboot");
    }
    CHECK_INT(w.changes, 1);
    world_end(&w);
}

/* A stranger's reading of the system shows nothing that only the owner may see. */
static void test_reduced(void)
{
    sample_world(&w);
    for (size_t n = 0; sample_request(n, &m, ID); n++) {
        char *text;

        (void)world_send(&w, m.bytes, m.length, 502, 0);
        text = w.bytes != NULL ? reply_text(w.bytes, w.length, ID) : NULL;
        CHECK(text != NULL && strstr(text, "SECRET") == NULL);
        free(text);
        /* The activities at the end are the stranger's own. */
        CHECK_INT(w.changes, n < SAMPLES - 4 ? 0 : n - (SAMPLES - 5));
    }
    world_end(&w);
}

/* A request without a target is about the domain of its port, if that is the caller's. */
static void test_short_targets(void)
{
    static const struct {
        uid_t euid;
        uint64_t scope;
        const char *list;
    } cases[] = {
        {501, 1, "{version:1u error:0 services:[{label:\"u\"}]}"},
        {501, 2, "{version:1u error:0 services:[{label:\"g\"}]}"},
        {502, 3, "{version:1u error:0 services:[{label:\"o\"}]}"},
        {0, 2, "{version:1u error:0 services:[{label:\"g\"}]}"},
        {0, 3, "{version:1u error:0 services:[{label:\"o\"}]}"},
        /* Another user's port is as good as the system's. */
        {502, 2, "{version:1u error:0 " SYSTEM_LIST "}"},
    };

    sample_world(&w);
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        ASK(cases[i].euid, cases[i].scope, cases[i].list, "op", "s", "list");
    }
    ASK(501, 2, OK, "op", "s", "start", "label", "s", "g");
    ASK_ERROR(501, 2, MANAGE_NO_SERVICE, "op", "s", "start", "label", "s", "u");
    ASK_ERROR(501, 3, EPERM, "op", "s", "start", "label", "s", "o");
    ASK_ERROR(501, 3, EPERM, "op", "s", "setenv", "name", "s", "A", "value", "s", "B");
    /* The one in the request wins over the port. */
    ASK(501, 2, OK, "op", "s", "start", "label", "s", "u", "target", "s", "user/501");
    w.gui.ended = true;
    ASK_ERROR(501, 2, MANAGE_NO_DOMAIN, "op", "s", "list");
    /* A job of it that still runs can be killed, and nothing else. */
    ASK(501, 0, OK, "op", "s", "kill", "target", "s", "gui/501/g", "signal", "i", (int64_t)9);
    CHECK_CALL("signal 9 to g");
    ASK_ERROR(501, 0, MANAGE_NO_DOMAIN, "op", "s", "kill", "target", "s", "gui/501/none", "signal",
              "i", (int64_t)9);
    ASK_ERROR(502, 0, EPERM, "op", "s", "kill", "target", "s", "gui/501/g", "signal", "i",
              (int64_t)9);
    ASK_ERROR(501, 0, MANAGE_NO_DOMAIN, "op", "s", "kickstart", "target", "s", "gui/501/g");
    /* The port of an ended domain that is not the caller's shows nothing about it. */
    ASK(502, 2, "{version:1u error:0 " SYSTEM_LIST "}", "op", "s", "list");
    ASK_ERROR(0, 99, MANAGE_NO_DOMAIN, "op", "s", "list");
    world_end(&w);
}

/* ---- size ---- */

/* The reply is whole, says that it was cut, and is close to the limit. */
static void check_truncated(int line)
{
    char *text;

    (void)world_send(&w, m.bytes, m.length, 0, 0);
    text = w.bytes != NULL ? reply_text(w.bytes, w.length, ID) : NULL;
    checks++;
    if (text == NULL || strstr(text, " truncated:true}") == NULL || w.length > CONTROL_REPLY_MAX ||
        w.length < CONTROL_REPLY_MAX - 80000) {
        failures++;
        printf("%s:%d: failed: %zu bytes, %.60s\n", __FILE__, line, w.length,
               text != NULL ? text : "nothing");
    }
    free(text);
}

static void test_truncation(void)
{
    static char *arguments[MAX_ARGV];
    char *argument = malloc(MAX_STRING);
    char label[LABEL_MAX];
    struct service *big;

    if (argument == NULL) {
        abort();
    }
    sample_world(&w);
    MAKE("op", "s", "list");
    CHECK_INT(send_for_error(0, 0), 0);
    CHECK(w.length < 200);
    for (int i = 0; i < 4200; i++) {
        (void)snprintf(label, sizeof(label), "%0255d", i);
        (void)world_service(&w, &w.system, label);
        overrides_fill(w.sets[0], label, true);
    }
    check_truncated(__LINE__);
    /* However much room the last entry leaves, "truncated" has to fit as well. */
    for (size_t length = 1; length < LABEL_MAX; length += 4) {
        memset(w.system.services->def.label, 'l', length);
        w.system.services->def.label[length] = '\0';
        check_truncated(__LINE__);
    }
    MAKE("op", "s", "print", "target", "s", "system");
    check_truncated(__LINE__);
    MAKE("op", "s", "print-disabled", "target", "s", "system");
    check_truncated(__LINE__);

    memset(argument, 'x', MAX_STRING - 1);
    argument[MAX_STRING - 1] = '\0';
    for (size_t i = 0; i < MAX_ARGV; i++) {
        arguments[i] = argument;
    }
    big = world_service(&w, &w.system, "big");
    big->def.argv = arguments;
    big->def.nargv = MAX_ARGV;
    big->def.envp = arguments;
    big->def.nenvp = MAX_ARGV;
    MAKE("op", "s", "print", "target", "s", "system/big");
    check_truncated(__LINE__);
    world_end(&w);
    free(argument);
}

/* ---- memory ---- */

/*
 * Every request with its nth allocation refused, and all from the nth on. There
 * is a reply each time, and a change that was made is not denied.
 */
static void test_allocations(void)
{
    unsigned refused = 0;

    for (size_t n = 0; sample_request(n, &m, ID); n++) {
        for (int mode = 0; mode < 4; mode++) {
            bool failed = true;

            for (long at = 1; failed; at++) {
                char *text;

                sample_world(&w);
                w.when = (mode & 1) != 0 ? WAIT_LATER : WAIT_NOW;
                w.unready = (mode & 1) != 0;
                w.f.fail_sticky = (mode & 2) != 0;
                w.f.fail_at = w.f.alloc_calls + at;
                (void)world_send(&w, m.bytes, m.length, 0, 0);
                world_answer(&w, 0, 5);
                failed = w.f.failed_allocs != 0;
                refused += failed;
                CHECK_INT(w.nanswered, 1);
                CHECK_INT(w.ndropped, 0);
                text = w.bytes != NULL ? reply_text(w.bytes, w.length, ID) : NULL;
                CHECK(text != NULL);
                if (text != NULL) {
                    long error = strtol(text + strlen("{version:1u error:"), NULL, 10);

                    CHECK(error == 0 || (failed && error == ENOMEM));
                    CHECK(error == 0 || w.changes == 0);
                }
                free(text);
                world_end(&w);
            }
        }
    }
    CHECK(refused > 60);
}

static void test_bad_requests(void)
{
    uint32_t seed = 0x19495cffu;
    size_t begun;
    long live;

    sample_world(&w);
    live = w.f.live;
    begun = w.nanswered;
    for (int i = 0; i < 10000; i++) {
        (void)sample_request(next_random(&seed) % SAMPLES, &m, ID);
        switch (i % 4) {
        case 0:
            m.length = next_random(&seed) % m.length;
            break;
        case 1:
            message_set_u32(&m, 25, 100 + next_random(&seed) % 1000000);
            break;
        case 2:
            message_add(&m, "op", "s", "again", NULL);
            break;
        default: /* a stranger's change */
            MAKE("op", "s", "remove", "target", "s", "user/501", "label", "s", "u");
            break;
        }
        CHECK(send_for_error(502, next_random(&seed) % 4) != 0);
        CHECK_INT(w.f.live, live);
    }
    CHECK_INT(w.nanswered - begun, 10000);
    CHECK_INT(w.changes, 0);
    world_end(&w);
}

/* Bytes that began as a request, from every caller, on every port, at any time. */
/* Nobody needs a right for these, and nobody can name another process. */
static void test_activities(void)
{
#define DUE "identifier", "s", "due"
#define SET "op", "s", "activity-set", DUE
#define CRITERIA " state:0u delay:0u grace_period:0u interval:0u repeating:false"
#define NOT_VALID "{version:1u error:22 reason:\"the criteria are not valid\"}"
#define NO_NAME                                                                                    \
    "{version:1u error:22 reason:\"\"identifier\" has to be a string of at most 127 bytes\"}"
    static const char *const ops[] = {"activity-set", "activity-unset", "activity-state"};
    char name[129];

    sample_world(&w);
    ASK(501, 1, "{version:1u error:0 state:0u delay:5u grace_period:6u interval:7u repeating:true}",
        SET, "delay", "u", (uint64_t)5, "grace_period", "u", (uint64_t)6, "interval", "u",
        (uint64_t)7, "repeating", "b", 1);
    CHECK_CALL("set due of 4242.9, 501");
    CHECK(w.criteria.delay_ms == 5000 && w.criteria.grace_ms == 6000 &&
          w.criteria.interval_ms == 7000 && w.criteria.repeating);
    CHECK_INT(w.lookups, 0);
    /* The words of the client about itself count for nothing. */
    ASK(502, 0, "{version:1u error:0" CRITERIA "}", SET, "pid", "i", (int64_t)1, "target", "s",
        "user/501/u");
    CHECK_CALL("set due of 4242.9, 502");
    ASK(502, 0, "{version:1u error:0" CRITERIA "}", SET, "check_in", "b", 1);
    CHECK_CALL("find due of 4242.9, 502");

    ASK(0, 0, NOT_VALID, SET, "delay", "u", (uint64_t)MAX_SECONDS + 1);
    ASK(0, 0, NOT_VALID, SET, "interval", "u", UINT64_MAX);
    ASK(0, 0, NOT_VALID, SET, "grace_period", "i", (int64_t)1);
    ASK(0, 0, NOT_VALID, SET, "repeating", "u", (uint64_t)1);
    ASK(0, 0, NOT_VALID, SET, "check_in", "s", "yes");
    CHECK_CALL("");
    ASK(0, 0,
        "{version:1u error:0 state:0u delay:3153600000u grace_period:0u interval:0u "
        "repeating:false}",
        SET, "delay", "u", (uint64_t)MAX_SECONDS);

    memset(name, 'n', sizeof(name));
    name[128] = '\0';
    for (size_t i = 0; i < 3; i++) {
        ASK(0, 0, NO_NAME, "op", "s", ops[i]);
        ASK(0, 0, NO_NAME, "op", "s", ops[i], "identifier", "u", (uint64_t)1);
        ASK(0, 0, NO_NAME, "op", "s", ops[i], "identifier", "s", name);
        CHECK_CALL("");
    }
    name[127] = '\0';
    ASK_ERROR(0, 0, ENOENT, "op", "s", "activity-unset", "identifier", "s", name);

    ASK(501, 0, OK, "op", "s", "activity-unset", DUE);
    CHECK_CALL("unset due of 4242.9, 501");
    ASK(501, 0, "{version:1u error:0 defer:false}", "op", "s", "activity-state", DUE, "state", "u",
        (uint64_t)ACTIVITY_CONTINUE);
    CHECK_CALL("report due of 4242.9, 501");
    CHECK_INT(w.activity, ACTIVITY_CONTINUE);
    ASK(501, 0, "{version:1u error:22 reason:\"\"state\" is no state\"}", "op", "s",
        "activity-state", DUE, "state", "u", (uint64_t)6);
    CHECK_CALL("");
    w.rt.shutting_down = true;
    ASK(501, 0,
        "{version:1u error:0 state:4u delay:3153600000u grace_period:0u interval:0u "
        "repeating:false defer:true}",
        "op", "s", "activity-state", DUE);
    w.rt.shutting_down = false;

    w.error = ENOSPC;
    ASK(501, 0, "{version:1u error:28 reason:\"too many activities\"}", SET);
    w.error = ENOMEM;
    ASK_ERROR(501, 0, ENOMEM, SET);
    w.error = 0;

    /* What launchd cannot see is said once. */
    w.f.nlogs = 0;
    for (int i = 0; i < 3; i++) {
        ASK_ERROR(501, 0, 0, SET, "unsupported", "u", UINT64_MAX);
    }
    CHECK_INT(w.f.nlogs, 6);
    CHECK_INT(fake_log_count_with(&w.f, "activity due: RequireScreenSleep: not supported"), 1);
    CHECK_INT(fake_log_count_with(&w.f, "activity due: Priority: not supported"), 1);
    world_end(&w);
}

static void test_random_requests(void)
{
    static const uid_t uids[] = {0, 0, 501, 502};
    uint32_t seed = 0x2ae8944au;
    unsigned looked = 0;
    unsigned changes = 0;

    for (int round = 0; round < 800; round++) {
        sample_world(&w);
        for (int i = 0; i < 125; i++) {
            unsigned char *copy;
            uid_t euid;

            (void)sample_request(next_random(&seed) % SAMPLES, &m, ID);
            if (next_random(&seed) % 4 != 0) {
                m.length = mutate(m.bytes, m.length, MESSAGE_ROOM, &seed);
            }
            copy = malloc(m.length > 0 ? m.length : 1);
            if (copy == NULL) {
                abort();
            }
            memcpy(copy, m.bytes, m.length);
            w.when = next_random(&seed) % 2 != 0 ? WAIT_LATER : WAIT_NOW;
            w.unready = next_random(&seed) % 2 != 0;
            w.wait_error = next_random(&seed) % 2 != 0 ? EIO : 0;
            w.error = next_random(&seed) % 8 == 0 ? EBUSY : 0;
            w.f.fail_at =
                next_random(&seed) % 8 == 0 ? w.f.alloc_calls + 1 + next_random(&seed) % 4 : 0;
            euid = uids[next_random(&seed) % 4];
            (void)world_send(&w, copy, m.length, euid, next_random(&seed) % 4);
            free(copy);
            looked += w.lookups > 0;
            /* Each is answered or waits. */
            CHECK_INT(w.next_right - 1 - w.nanswered, w.nservices + w.noverrides + w.nnexts);
            if (next_random(&seed) % 20 == 0) {
                world_answer(&w, next_random(&seed) % 2 != 0 ? EINPROGRESS : 0, 9);
            }
        }
        changes += w.changes;
        world_end(&w);
    }
    /* Enough of them came as far as the work. */
    CHECK(looked > 10000 && changes > 5000);
}

void write_seeds(const char *directory)
{
    message_init(&m);
    for (size_t n = 0; sample_request(n, &m, ID); n++) {
        char path[4096];
        FILE *file;

        (void)snprintf(path, sizeof(path), "%s/%zu", directory, n);
        file = fopen(path, "wbx");
        if (file == NULL) {
            abort();
        }
        fputc(0, file);
        fwrite(m.bytes, 1, m.length, file);
        fclose(file);
    }
    message_free(&m);
}

/* The requests about event streams: what reaches events.c, and what its answers become. */
static void test_events(void)
{
#define STREAM "stream", "s", "s.one"
#define NO_STREAM "{version:1u error:22 reason:\"\"stream\" is no name of a stream\"}"
#define NO_PLAIN "{version:1u error:22 reason:\"the value is no dictionary of plain values\"}"
    static const char *const ops[] = {"events-next", "events-fire", "events-take", "events-set",
                                      "events-limit"};
    static struct message inner;
    static char big[EVENT_VALUE_MAX + 64];
    char name[EVENT_NAME_MAX + 2];
    char stream[EVENT_STREAM_NAME_MAX + 2];
    const unsigned char *plain;
    size_t plain_length;

    sample_world(&w);
    message_init(&inner);
    message_begin(&inner, 0);
    message_add(&inner, "n", "u", (uint64_t)42, "text", "s", "x", NULL);
    plain = inner.bytes + MESSAGE_VALUE_AT;
    plain_length = inner.length - MESSAGE_VALUE_AT;

    /* Every one needs the stream, as a string that fits. */
    memset(stream, 's', sizeof(stream));
    stream[EVENT_STREAM_NAME_MAX + 1] = '\0';
    for (size_t i = 0; i < 5; i++) {
        ASK(0, 0, NO_STREAM, "op", "s", ops[i]);
        ASK(0, 0, NO_STREAM, "op", "s", ops[i], "stream", "u", (uint64_t)1);
        ASK(0, 0, NO_STREAM, "op", "s", ops[i], "stream", "s", stream);
        CHECK_CALL("");
    }

    /* A subscription: the descriptor reaches events.c as the bytes in which it came. */
    ASK(501, 1, OK, "op", "s", "events-set", STREAM, "name", "s", "e1", "descriptor", "p", plain,
        plain_length);
    CHECK_CALL("set e1 in s.one of 4242.9, 501");
    CHECK(w.plain_length == plain_length && memcmp(w.plain, plain, plain_length) == 0);
    /* The words of the client about itself count for nothing. */
    ASK(502, 0, OK, "op", "s", "events-set", STREAM, "name", "s", "e1", "pid", "i", (int64_t)1,
        "descriptor", "p", plain, plain_length);
    CHECK_CALL("set e1 in s.one of 4242.9, 502");
    ASK(501, 1, OK, "op", "s", "events-set", STREAM, "name", "s", "e1");
    CHECK_CALL("unset e1 in s.one of 4242.9, 501");
    CHECK_INT(w.plain_length, 0);
    w.call[0] = '\0';
    ASK(0, 0, "{version:1u error:22 reason:\"\"name\" is no name of an event\"}", "op", "s",
        "events-set", STREAM);
    memset(name, 'n', sizeof(name));
    name[EVENT_NAME_MAX + 1] = '\0';
    ASK(0, 0, "{version:1u error:7 reason:\"\"name\" is no name of an event\"}", "op", "s",
        "events-set", STREAM, "name", "s", name);
    ASK(0, 0, NO_PLAIN, "op", "s", "events-set", STREAM, "name", "s", "e1", "descriptor", "s",
        "text");
    memset(big, 'b', sizeof(big) - 1);
    message_begin(&inner, 0);
    message_add(&inner, "text", "s", big, NULL);
    ASK(0, 0, "{version:1u error:7 reason:\"the value is too long\"}", "op", "s", "events-set",
        STREAM, "name", "s", "e1", "descriptor", "p", inner.bytes + MESSAGE_VALUE_AT,
        inner.length - MESSAGE_VALUE_AT);
    CHECK_CALL("");
    w.error = ENOSPC;
    message_begin(&inner, 0);
    message_add(&inner, "n", "u", (uint64_t)42, "text", "s", "x", NULL);
    ASK(0, 0, "{version:1u error:28 reason:\"too many subscriptions\"}", "op", "s", "events-set",
        STREAM, "name", "s", "e1", "descriptor", "p", plain, plain_length);
    w.error = 0;

    /* An event, with a payload or without one. */
    ASK(0, 0, OK, "op", "s", "events-fire", STREAM, "token", "u", (uint64_t)7, "payload", "p",
        plain, plain_length);
    CHECK_CALL("fire s.one of 4242.9, 0");
    CHECK(w.event_token == 7 && w.plain_length == plain_length);
    ASK(0, 0, OK, "op", "s", "events-fire", STREAM, "token", "u", (uint64_t)8);
    CHECK(w.event_token == 8 && w.plain_length == 0);
    w.call[0] = '\0';
    ASK(0, 0, "{version:1u error:22 reason:\"\"token\" is no token\"}", "op", "s", "events-fire",
        STREAM);
    ASK(0, 0, "{version:1u error:22 reason:\"\"token\" is no token\"}", "op", "s", "events-fire",
        STREAM, "token", "s", "7");
    ASK(0, 0, NO_PLAIN, "op", "s", "events-fire", STREAM, "token", "u", (uint64_t)7, "payload", "u",
        (uint64_t)1);
    CHECK_CALL("");
    for (size_t i = 0; i < 3; i++) {
        static const int errors[] = {ESRCH, ENOBUFS, EPERM};

        w.error = errors[i];
        ASK_ERROR(0, 0, errors[i], "op", "s", "events-fire", STREAM, "token", "u", (uint64_t)7);
    }
    w.error = 0;

    ASK(0, 0, OK, "op", "s", "events-limit", STREAM, "queued", "u", (uint64_t)9);
    CHECK_CALL("limit s.one of 4242.9, 0");
    CHECK_INT(w.event_limit, 9);
    ASK(0, 0, "{version:1u error:22 reason:\"\"queued\" is no number\"}", "op", "s", "events-limit",
        STREAM);

    /* What the publisher is told, at once and after a wait. */
    memcpy(w.plain, plain, plain_length);
    w.plain_length = plain_length;
    ASK(0, 0,
        "{version:1u error:0 changes:[{add:true token:7u descriptor:{n:42u text:\"x\"} uid:501u "
        "asid:100001} {add:false token:5u}] barrier:true serial:3u}",
        "op", "s", "events-next", STREAM);
    CHECK_CALL("next s.one of 4242.9, 0");
    CHECK(!w.events_unsent);
    CHECK_INT(w.event_seen, 0);
    /* A subscription without an audit session is told without the key, not with 0. */
    w.no_session = true;
    ASK(0, 0,
        "{version:1u error:0 changes:[{add:true token:7u descriptor:{n:42u text:\"x\"} uid:501u} "
        "{add:false token:5u}] barrier:true serial:3u}",
        "op", "s", "events-next", STREAM, "after", "u", (uint64_t)2);
    w.no_session = false;
    /* What the process acknowledges reaches events.c, and is a number or is not there. */
    CHECK_INT(w.event_seen, 2);
    w.call[0] = '\0';
    ASK(0, 0, "{version:1u error:22 reason:\"\"after\" is no serial\"}", "op", "s", "events-next",
        STREAM, "after", "s", "2");
    ASK(0, 0, "{version:1u error:22 reason:\"\"after\" is no serial\"}", "op", "s", "events-next",
        STREAM, "after", "i", (int64_t)2);
    ASK(501, 1, "{version:1u error:22 reason:\"\"handled\" is no id of an event\"}", "op", "s",
        "events-take", STREAM, "handled", "b", true);
    CHECK_CALL("");
    ASK(501, 1, "{version:1u error:0 name:\"e1\" id:11u payload:{n:42u text:\"x\"}}", "op", "s",
        "events-take", STREAM);
    CHECK_CALL("take s.one of 4242.9, 501");
    CHECK(!w.events_unsent);
    CHECK_INT(w.event_seen, 0);
    w.plain_length = 0;
    ASK(501, 1, "{version:1u error:0 name:\"e1\" id:11u}", "op", "s", "events-take", STREAM,
        "handled", "u", (uint64_t)11);
    CHECK_INT(w.event_seen, 11);
    w.error = EPERM;
    ASK_ERROR(0, 0, EPERM, "op", "s", "events-next", STREAM);
    ASK_ERROR(0, 0, EPERM, "op", "s", "events-take", STREAM);
    w.error = 0;

    w.events_wait = true;
    MAKE("op", "s", "events-next", STREAM);
    (void)world_send(&w, m.bytes, m.length, 0, 0);
    CHECK(w.publisher != NULL);
    world_tell(&w, ECANCELED);
    {
        char *text = w.bytes != NULL ? reply_text(w.bytes, w.length, ID) : NULL;

        char want[64];

        snprintf(want, sizeof(want), "{version:1u error:%d}", ECANCELED);
        CHECK(text != NULL && strcmp(text, want) == 0);
        free(text);
    }
    MAKE("op", "s", "events-take", STREAM);
    (void)world_send(&w, m.bytes, m.length, 501, 1);
    CHECK(w.subscriber != NULL);

    /* No memory for an answer: the request gets ENOMEM, and events.c hears that nothing was said.
     */
    memcpy(w.plain, plain, plain_length);
    w.plain_length = plain_length;
    w.f.fail_at = w.f.alloc_calls + 1;
    world_hand(&w, 0);
    w.f.fail_at = 0;
    CHECK(w.events_unsent);
    {
        char *text = w.bytes != NULL ? reply_text(w.bytes, w.length, ID) : NULL;

        CHECK(text != NULL && strcmp(text, "{version:1u error:12}") == 0);
        free(text);
    }
    MAKE("op", "s", "events-next", STREAM);
    (void)world_send(&w, m.bytes, m.length, 0, 0);
    w.f.fail_at = w.f.alloc_calls + 1;
    world_tell(&w, 0);
    w.f.fail_at = 0;
    CHECK(w.events_unsent);
    /* An answer that launchd could not send is none: its right is gone, and nothing was said. */
    MAKE("op", "s", "events-take", STREAM);
    (void)world_send(&w, m.bytes, m.length, 501, 1);
    w.reply_error = EIO;
    world_hand(&w, 0);
    CHECK_INT(w.nlost, 1);
    CHECK(w.events_unsent);
    MAKE("op", "s", "events-next", STREAM);
    (void)world_send(&w, m.bytes, m.length, 0, 0);
    w.reply_error = ENOMEM;
    world_tell(&w, 0);
    CHECK_INT(w.nlost, 2);
    CHECK(w.events_unsent);
    /* An ordinary request whose answer is lost has none, and its right is not used again. */
    w.reply_error = EIO;
    MAKE("op", "s", "events-limit", STREAM, "queued", "u", (uint64_t)9);
    (void)world_send(&w, m.bytes, m.length, 0, 0);
    CHECK_INT(w.nlost, 3);
    w.events_wait = false;
    w.reply_error = EIO;
    MAKE("op", "s", "events-take", STREAM);
    (void)world_send(&w, m.bytes, m.length, 501, 1);
    CHECK_INT(w.nlost, 4);
    CHECK(w.events_unsent);
    w.events_wait = true;
    /* Requests that still wait when launchd's control goes are freed by their owner. */
    MAKE("op", "s", "events-next", STREAM);
    (void)world_send(&w, m.bytes, m.length, 0, 0);
    MAKE("op", "s", "events-take", STREAM);
    (void)world_send(&w, m.bytes, m.length, 501, 1);
    message_free(&inner);
    world_end(&w);
}

void run_request_tests(void)
{
    message_init(&m);
    CHECK(sample_request(SAMPLES - 1, &m, ID) && !sample_request(SAMPLES, &m, ID));
    test_changes();
    test_refusals();
    test_descriptions();
    test_environment();
    test_limit();
    test_frame();
    test_targets();
    test_keys();
    test_rights();
    test_reduced();
    test_short_targets();
    test_truncation();
    test_allocations();
    test_bad_requests();
    test_activities();
    test_events();
    test_random_requests();
    message_free(&m);
}
