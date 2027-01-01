/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* Targets: what is one, what is not, and that each has exactly one text. */

#include "check.h"
#include "target.h"

#include <errno.h>
#include <string.h>

static void good(const char *text, enum domain_kind kind, uid_t uid, pid_t pid, const char *label)
{
    struct target target;
    char back[TARGET_MAX];

    memset(&target, 0xa5, sizeof(target));
    CHECK_INT(target_parse(text, &target), 0);
    CHECK_INT(target.kind, kind);
    CHECK_INT(target.uid, uid);
    CHECK_INT(target.pid, pid);
    CHECK(strcmp(target.label, label) == 0);
    CHECK_INT(target_format(&target, back), strlen(text));
    if (strcmp(back, text) != 0) {
        printf("\"%s\" came back as \"%s\"\n", text, back);
        CHECK(!"round trip");
    }
}

static void bad(const char *text, int error)
{
    struct target target;
    struct target before;
    int got;

    memset(&target, 0xa5, sizeof(target));
    before = target;
    got = target_parse(text, &target);
    if (got != error) {
        printf("\"%s\":\n", text);
    }
    CHECK_INT(got, error);
    CHECK(memcmp(&target, &before, sizeof(target)) == 0);
}

static void test_good(void)
{
    good("system", DOMAIN_SYSTEM, 0, 0, "");
    good("system/x", DOMAIN_SYSTEM, 0, 0, "x");
    good("system/com.apple.x y~!", DOMAIN_SYSTEM, 0, 0, "com.apple.x y~!");
    good("system/501", DOMAIN_SYSTEM, 0, 0, "501");
    good("user/0", DOMAIN_USER, 0, 0, "");
    good("user/501", DOMAIN_USER, 501, 0, "");
    good("user/4294967294", DOMAIN_USER, 4294967294u, 0, "");
    good("user/4294967294/a", DOMAIN_USER, 4294967294u, 0, "a");
    good("gui/501/com.example.job", DOMAIN_GUI, 501, 0, "com.example.job");
    good("gui/0/0", DOMAIN_GUI, 0, 0, "0");
    good("pid/1", DOMAIN_PID, 0, 1, "");
    good("pid/2147483647/a", DOMAIN_PID, 0, 2147483647, "a");
}

static void test_bad(void)
{
    static const char *const texts[] = {
        "",
        "/",
        "x",
        "/system",
        " system",
        "systems",
        "System",
        "system ",
        "system/",
        "system//x",
        "system/a/b",
        "user",
        "user/",
        "user/-1",
        "user/+1",
        "user/ 1",
        "user/1 ",
        "user/01",
        "user/00",
        "user/1x",
        "user/0x1",
        "user/4294967295",
        "user/4294967296",
        "user/18446744073709551617",
        "user/99999999999999999999999999999999",
        "user//a",
        "users/1",
        "gui",
        "gui/",
        "gui/501/",
        "gui/501/a/b",
        "gui/501//",
        "gui/-1/a",
        "gui/501a",
        "pid",
        "pid/",
        "pid/0",
        "pid/0/a",
        "pid/-1",
        "pid/01",
        "pid/2147483648",
        "pid/1/",
        "login",
        "session",
        "system/a\nb",
        "system/\t",
        "system/a\x7f",
        "system/\x1b[2J",
        "system/\x80",
        "system/caf\xc3\xa9",
        "user/501\n",
    };

    for (size_t i = 0; i < sizeof(texts) / sizeof(texts[0]); i++) {
        bad(texts[i], EINVAL);
    }
    bad(NULL, EINVAL);
    bad("login/", ENOTSUP);
    bad("login/100001", ENOTSUP);
    bad("session/100001/x", ENOTSUP);
}

static void test_labels(void)
{
    char label[LABEL_MAX + 2];
    char text[TARGET_MAX + LABEL_MAX];

    CHECK(!target_label_valid(NULL));
    CHECK(!target_label_valid(""));
    for (size_t length = LABEL_MAX - 2; length <= LABEL_MAX + 1; length++) {
        memset(label, 'a', length);
        label[length] = '\0';
        CHECK(target_label_valid(label) == (length < LABEL_MAX));
        /* The longest prefix there is, so that TARGET_MAX is enough for any target. */
        snprintf(text, sizeof(text), "user/4294967294/%s", label);
        if (length < LABEL_MAX) {
            good(text, DOMAIN_USER, 4294967294u, 0, label);
        }
        else {
            bad(text, EINVAL);
        }
    }
    for (int c = 1; c < 256; c++) {
        char one[] = {'a', (char)c, '\0'};

        CHECK(target_label_valid(one) == (c >= 32 && c <= 126 && c != '/'));
    }
}

/* What parse never makes must still stay inside the buffer. */
static void test_format_of_anything(void)
{
    struct target target;
    char text[TARGET_MAX];

    memset(&target, 'a', sizeof(target));
    target.kind = DOMAIN_PID;
    target.pid = INT32_MIN;
    CHECK_INT(target_format(&target, text), strlen("pid/-2147483648/") + LABEL_MAX - 1);
    CHECK_INT(strlen(text), strlen("pid/-2147483648/") + LABEL_MAX - 1);
    target.kind = (enum domain_kind)77;
    CHECK_INT(target_format(&target, text), 0);
    CHECK(text[0] == '\0');
}

void run_target_tests(void)
{
    test_good();
    test_bad();
    test_labels();
    test_format_of_anything();
}
