/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* LimitLoadToSessionType: reading it from real property lists, and what fits. */

#include "access.h"
#include "check.h"

#include <errno.h>
#include <string.h>

#define ALL                                                                                        \
    (SESSION_SYSTEM | SESSION_AQUA | SESSION_BACKGROUND | SESSION_LOGIN_WINDOW |                   \
     SESSION_STANDARD_IO)
#define KEY "<key>LimitLoadToSessionType</key>"
#define S(name) "<string>" name "</string>"

/* Reads a job whose dictionary has this body. */
static void read_job(const char *body, int error, unsigned types, bool present, int lines)
{
    struct test_memory memory;
    struct test_log log;
    struct plist *job;
    char text[4096];
    const char *why = NULL;
    unsigned got = 0xffff;
    bool there = !present;
    int length = snprintf(text, sizeof(text),
                          "<?xml version=\"1.0\"?><plist version=\"1.0\"><dict>"
                          "<key>Label</key><string>a</string>%s</dict></plist>",
                          body);

    test_memory_init(&memory);
    test_log_init(&log);
    job = plist_parse(&memory.mem, (const unsigned char *)text, (size_t)length, &why);
    if (job == NULL) {
        printf("%s: %s\n", body, why != NULL ? why : "");
        CHECK(job != NULL);
        return;
    }
    CHECK_INT(session_types_from_plist(&log.log, job, &got, &there), error);
    CHECK_INT(got, types);
    CHECK(there == present);
    if (log.lines != lines) {
        printf("%s: last line %s\n", body, log.last);
    }
    CHECK_INT(log.lines, lines);
    plist_free(&memory.mem, job);
    CHECK_INT(memory.live, 0);
}

static void test_reading(void)
{
    read_job("", 0, 0, false, 0);
    read_job(KEY S("Aqua"), 0, SESSION_AQUA, true, 0);
    read_job(KEY S("System"), 0, SESSION_SYSTEM, true, 0);
    read_job(KEY S("Background"), 0, SESSION_BACKGROUND, true, 0);
    read_job(KEY S("LoginWindow"), 0, SESSION_LOGIN_WINDOW, true, 0);
    read_job(KEY S("StandardIO"), 0, SESSION_STANDARD_IO, true, 0);
    read_job(KEY "<array>" S("Aqua") S("Background") "</array>", 0,
             SESSION_AQUA | SESSION_BACKGROUND, true, 0);
    read_job(KEY "<array>" S("Aqua") S("Aqua") "</array>", 0, SESSION_AQUA, true, 0);
    read_job(KEY "<array>" S("System") S("Aqua") S("Background") S("LoginWindow")
                 S("StandardIO") "</array>",
             0, ALL, true, 0);
    /* There, but with nothing in it that fits. */
    read_job(KEY "<array/>", 0, 0, true, 0);
    read_job(KEY S(""), 0, 0, true, 1);
    read_job(KEY S("aqua"), 0, 0, true, 1);
    read_job(KEY S("Aqua "), 0, 0, true, 1);
    read_job(KEY S("AquaX"), 0, 0, true, 1);
    read_job(KEY "<array>" S("Moon") S("Aqua") S("Mars") "</array>", 0, SESSION_AQUA, true, 2);
    /* One line for each of the first eight and one for the other two. */
    read_job(KEY "<array>" S("1") S("2") S("3") S("4") S("5") S("6") S("7") S("8") S("9")
                 S("10") "</array>",
             0, 0, true, 9);
    /* Of another type: refused whole, whatever else is in the list. */
    read_job(KEY "<true/>", EINVAL, 0, true, 1);
    read_job(KEY "<integer>1</integer>", EINVAL, 0, true, 1);
    read_job(KEY "<dict><key>Aqua</key><true/></dict>", EINVAL, 0, true, 1);
    read_job(KEY "<array>" S("Aqua") "<integer>1</integer></array>", EINVAL, 0, true, 1);
    read_job(KEY "<array><array>" S("Aqua") "</array></array>", EINVAL, 0, true, 1);
}

/* What only a binary property list can hold, and a root that is no dictionary. */
static void test_odd_values(void)
{
    char nul[] = "Aqua\0x";
    char escape[] = "\x1b[2J\nlaunchd: forged";
    char key[] = "LimitLoadToSessionType";
    char *keys[] = {key};
    struct plist string = {.type = PLIST_STRING};
    struct plist *values[] = {&string};
    struct plist job = {.type = PLIST_DICT};
    struct test_log log;
    unsigned types = 1;
    bool present = false;

    job.u.dict.keys = keys;
    job.u.dict.values = values;
    job.u.dict.count = 1;
    test_log_init(&log);
    string.u.string.bytes = nul;
    string.u.string.len = sizeof(nul) - 1;
    CHECK_INT(session_types_from_plist(&log.log, &job, &types, &present), 0);
    CHECK_INT(types, 0);
    CHECK(present);
    CHECK_INT(log.lines, 1);
    CHECK(strstr(log.last, "\"Aqua?x\"") != NULL);
    string.u.string.bytes = escape;
    string.u.string.len = sizeof(escape) - 1;
    CHECK_INT(session_types_from_plist(&log.log, &job, &types, &present), 0);
    CHECK(strchr(log.last, '\n') == NULL && strchr(log.last, '\x1b') == NULL);

    CHECK_INT(session_types_from_plist(&log.log, &string, &types, &present), EINVAL);
    CHECK_INT(session_types_from_plist(&log.log, NULL, &types, &present), EINVAL);
    CHECK_INT(types, 0);
    CHECK(!present);
}

static void test_names(void)
{
    static const struct {
        const char *name;
        unsigned type;
    } names[] = {
        {"System", SESSION_SYSTEM},          {"Aqua", SESSION_AQUA},
        {"Background", SESSION_BACKGROUND},  {"LoginWindow", SESSION_LOGIN_WINDOW},
        {"StandardIO", SESSION_STANDARD_IO},
    };

    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
        CHECK_INT(session_type_named(names[i].name), names[i].type);
        CHECK(strcmp(session_type_name(names[i].type), names[i].name) == 0);
    }
    CHECK_INT(session_type_named("none"), 0);
    CHECK_INT(session_type_named(""), 0);
    CHECK(strcmp(session_type_name(0), "none") == 0);
    CHECK(strcmp(session_type_name(ALL), "none") == 0);
    CHECK_INT(session_type_of(DOMAIN_SYSTEM), SESSION_SYSTEM);
    CHECK_INT(session_type_of(DOMAIN_USER), SESSION_BACKGROUND);
    CHECK_INT(session_type_of(DOMAIN_GUI), SESSION_AQUA);
    CHECK_INT(session_type_of(DOMAIN_PID), 0);
    CHECK_INT(session_type_of((enum domain_kind)9), 0);
}

static void test_fits(void)
{
    /* Without the key: system and Aqua. */
    CHECK(session_type_fits(DOMAIN_SYSTEM, 0, false));
    CHECK(session_type_fits(DOMAIN_GUI, 0, false));
    CHECK(!session_type_fits(DOMAIN_USER, 0, false));
    CHECK(!session_type_fits(DOMAIN_PID, 0, false));
    /* With it: the type of the domain has to be in it, but system does not look. */
    for (unsigned types = 0; types <= ALL; types++) {
        CHECK(session_type_fits(DOMAIN_SYSTEM, types, true));
        CHECK(session_type_fits(DOMAIN_GUI, types, true) == ((types & SESSION_AQUA) != 0));
        CHECK(session_type_fits(DOMAIN_USER, types, true) == ((types & SESSION_BACKGROUND) != 0));
        CHECK(!session_type_fits(DOMAIN_PID, types, true));
        CHECK(!session_type_fits((enum domain_kind)9, types, true));
    }
}

void run_session_tests(void)
{
    test_reading();
    test_odd_values();
    test_names();
    test_fits();
}
