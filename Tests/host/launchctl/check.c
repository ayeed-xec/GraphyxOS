/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Host suite for Commands/launchctl: what each command asks launchd, what it prints and
 * how it ends, against answers of every kind.
 */

#include "check.h"
#include "manage.h"
#include "output.h"
#include "parse.h"

#include <errno.h>
#include <signal.h>
#include <stdarg.h>
#include <stdlib.h>
#include <unistd.h>

_Static_assert(LAUNCHD_NO_DOMAIN == MANAGE_NO_DOMAIN && LAUNCHD_NO_SERVICE == MANAGE_NO_SERVICE &&
                   LAUNCHD_DISABLED == MANAGE_DISABLED &&
                   LAUNCHD_WRONG_SESSION == MANAGE_WRONG_SESSION,
               "launchd and launchctl mean the same numbers");

int checks;
int failures;
struct fake fake;
long fail_at;
bool allocation_failed;

/* ---- allocations ---- */

void *test_malloc(size_t size);
void *test_calloc(size_t count, size_t size);
void *test_realloc(void *memory, size_t size);
char *test_strdup(const char *string);

static bool fails(void)
{
    if (fail_at > 0 && --fail_at == 0) {
        allocation_failed = true;
        return true;
    }
    return false;
}

void *test_malloc(size_t size)
{
    return fails() ? NULL : malloc(size);
}

void *test_calloc(size_t count, size_t size)
{
    return fails() ? NULL : calloc(count, size);
}

void *test_realloc(void *memory, size_t size)
{
    return fails() ? NULL : realloc(memory, size);
}

char *test_strdup(const char *string)
{
    return fails() ? NULL : strdup(string);
}

/* ---- the fake platform ---- */

static void note(const char *format, ...) __attribute__((format(printf, 1, 2)));

static void note(const char *format, ...)
{
    size_t length = strlen(fake.log);
    va_list args;

    va_start(args, format);
    vsnprintf(fake.log + length, sizeof(fake.log) - length, format, args);
    va_end(args);
}

static void note_value(const struct value *v)
{
    switch (v->type) {
    case VALUE_BOOL:
        note("%s=%s", v->key, v->u.boolean ? "true" : "false");
        break;
    case VALUE_INT64:
        note("%s=%lld", v->key, (long long)v->u.int64);
        break;
    case VALUE_UINT64:
        note("%s=%lluu", v->key, (unsigned long long)v->u.uint64);
        break;
    case VALUE_STRING:
        note("%s=%s", v->key, v->u.data.bytes);
        break;
    case VALUE_DATA:
        note("%s", v->key);
        strncpy(fake.plist, v->u.data.bytes, sizeof(fake.plist) - 1);
        break;
    default:
        note("%s=?", v->key);
    }
}

static int fake_send(void *ctx, const struct value *request, struct value **reply)
{
    long later = fail_at;
    uint64_t version = 0;

    (void)ctx;
    *reply = NULL;
    fail_at = 0;
    CHECK(!fake.as_user);
    CHECK(!request->failed);
    CHECK(value_get_uint64(request, "version", &version) && version == 1);
    for (const struct value *v = request->u.list.first; v != NULL; v = v->next) {
        if (strcmp(v->key, "version") != 0) {
            note_value(v);
            note("%s", v->next != NULL ? " " : ";");
        }
    }
    if (fake.send_error == 0) {
        *reply = fake.answer(fake.requests, request);
    }
    fake.requests++;
    fail_at = later;
    return fake.send_error;
}

/* The files of the tests are "Label" and a label, not property lists. */
static int fake_plist_label(void *ctx, const void *bytes, size_t length, char label[LABEL_MAX])
{
    (void)ctx;
    if (length < 6 || length - 6 >= LABEL_MAX || memcmp(bytes, "Label ", 6) != 0) {
        return EINVAL;
    }
    memcpy(label, (const char *)bytes + 6, length - 6);
    label[length - 6] = '\0';
    return 0;
}

static int fake_home_directory(void *ctx, uid_t uid, char *path, size_t size)
{
    (void)ctx;
    (void)uid;
    if (fake.home[0] == '\0') {
        return ENOENT;
    }
    snprintf(path, size, "%s", fake.home);
    return 0;
}

static int fake_enter_user(void *ctx, uid_t uid)
{
    (void)ctx;
    CHECK(!fake.as_user);
    if (fake.enter_error != 0) {
        return fake.enter_error;
    }
    note("enter %u;", (unsigned)uid);
    fake.as_user = true;
    return 0;
}

static void fake_leave_user(void *ctx)
{
    (void)ctx;
    CHECK(fake.as_user);
    note("leave;");
    fake.as_user = false;
}

static const char *fake_system_error(void *ctx, enum error_domain domain, int32_t code)
{
    (void)ctx;
    return domain == ERROR_MACH ? "(a Mach error)" : code == 1102 ? "(a bootstrap error)" : NULL;
}

static const struct system fake_platform = {
    .send = fake_send,
    .plist_label = fake_plist_label,
    .home_directory = fake_home_directory,
    .enter_user = fake_enter_user,
    .leave_user = fake_leave_user,
    .system_error = fake_system_error,
};

int run_arguments(int argc, char **argv)
{
    struct context c = {.platform = &fake_platform, .euid = fake.euid, .root = fake.root};
    size_t lengths[2];
    int status;

    free(fake.out);
    free(fake.err);
    fake.out = fake.err = NULL;
    fake.requests = 0;
    fake.log[0] = '\0';
    c.out = open_memstream(&fake.out, &lengths[0]);
    c.err = open_memstream(&fake.err, &lengths[1]);
    status = launchctl_run(&c, argc, argv);
    fclose(c.out);
    fclose(c.err);
    CHECK(!fake.as_user);
    /* Never failure in silence. */
    CHECK(status == 0 || fake.err[0] != '\0');
    CHECK(status >= 0 && status < 256);
    return status;
}

int run(const char *argument, ...)
{
    char *argv[32] = {(char *)(uintptr_t) "launchctl"};
    int argc = 1;
    va_list args;

    va_start(args, argument);
    for (; argument != NULL && argc < 31; argument = va_arg(args, const char *)) {
        argv[argc++] = (char *)(uintptr_t)argument;
    }
    va_end(args);
    return run_arguments(argc, argv);
}

bool said(const char *text)
{
    return strstr(fake.err, text) != NULL;
}

bool printed(const char *text)
{
    return strstr(fake.out, text) != NULL;
}

bool asked(const char *log)
{
    return strcmp(fake.log, log) == 0;
}

/* ---- answers ---- */

struct value *reply_error(int64_t error)
{
    struct value *reply = value_new(VALUE_DICTIONARY);

    value_add_uint64(reply, "version", 1);
    value_add_int64(reply, "error", error);
    return reply;
}

struct value *reply_ok(void)
{
    return reply_error(0);
}

struct value *answer_ok(int nth, const struct value *request)
{
    struct value *reply = reply_ok();

    (void)nth;
    (void)request;
    value_add_bool(reply, "saved", true);
    return reply;
}

struct value *answer_unsaved(int nth, const struct value *request)
{
    struct value *reply = reply_ok();

    (void)nth;
    (void)request;
    value_add_bool(reply, "saved", false);
    value_add_string(reply, "reason", "Read-only file system");
    return reply;
}

static struct value *answer_bare(int nth, const struct value *request)
{
    (void)nth;
    (void)request;
    return reply_ok();
}

static int64_t error_number;

static struct value *answer_error(int nth, const struct value *request)
{
    struct value *reply = reply_error(error_number);

    (void)nth;
    (void)request;
    value_add_string(reply, "reason", "because \x1b[31mred");
    return reply;
}

static struct value *service(const char *label, int64_t pid, int64_t status, int64_t signal)
{
    struct value *s = value_new(VALUE_DICTIONARY);

    value_add_string(s, "label", label);
    if (pid != 0) {
        value_add_int64(s, "pid", pid);
    }
    value_add_int64(s, "last_exit_status", status);
    if (signal != 0) {
        value_add_int64(s, "last_exit_signal", signal);
    }
    return s;
}

static struct value *limit(const char *name, uint64_t soft, uint64_t hard)
{
    struct value *l = value_new(VALUE_DICTIONARY);

    value_add_string(l, "name", name);
    value_add_uint64(l, "soft", soft);
    value_add_uint64(l, "hard", hard);
    return l;
}

static bool cut;

/* What launchd says about the file of the domain. */
static const char *state_problem;
static int state_problem_error;

/* What launchd says when all is well. */
static struct value *answer_all(int nth, const struct value *request)
{
    const char *op = value_get_string(request, "op");
    struct value *reply = answer_ok(nth, request);
    struct value *list = value_new(VALUE_ARRAY);
    struct value *dictionary = value_new(VALUE_DICTIONARY);

    if (strcmp(op, "kickstart") == 0) {
        value_add_int64(reply, "pid", 4711);
    }
    else if (strcmp(op, "blame") == 0) {
        value_add_string(reply, "because", "loaded\nwith RunAtLoad");
    }
    else if (strcmp(op, "getenv") == 0) {
        value_add_string(reply, "value", "a b\tc");
    }
    else if (strcmp(op, "print-disabled") == 0) {
        value_add_bool(dictionary, "com.example.off", true);
        value_add_bool(dictionary, "com.example.\"on\"", false);
        value_add(reply, "services", dictionary);
        dictionary = NULL;
        if (state_problem != NULL) {
            value_add_string(reply, "problem", state_problem);
        }
        if (state_problem_error != 0) {
            value_add_int64(reply, "problem_error", state_problem_error);
        }
    }
    else if (strcmp(op, "limit") == 0) {
        value_add(list, NULL, limit("cpu", UINT64_MAX, INT64_MAX));
        value_add(list, NULL, limit("maxfiles", 256, 1024));
        value_add(reply, "limits", list);
        list = NULL;
    }
    else if (strcmp(op, "list") == 0 && value_get(request, "label") != NULL) {
        struct value *s = service("com.example.a", 12, 3, 0);

        value_add_string(list, NULL, "a");
        value_add_string(list, NULL, "\"b\"");
        value_add(s, "arguments", list);
        list = NULL;
        value_add_string(s, "program", "/bin/a");
        value_add(reply, "service", s);
    }
    else if (strcmp(op, "list") == 0) {
        value_add(list, NULL, service("com.example.a", 12, 0, 0));
        value_add(list, NULL, service("com.example.b", 0, 78, 0));
        value_add(list, NULL, service("com.example.c", 0, 0, 9));
        value_add(reply, "services", list);
        list = NULL;
    }
    else if (strcmp(op, "print") == 0 && strstr(value_get_string(request, "target"), "/a")) {
        struct value *s = service("a", 12, 3, 0);

        value_add_uint64(s, "throttle_ms", 10000);
        value_add_string(dictionary, "PATH", "/bin\x1b]0;evil\a");
        value_add(s, "environment", dictionary);
        dictionary = NULL;
        value_add(reply, "service", s);
    }
    else if (strcmp(op, "print") == 0) {
        value_add_string(dictionary, "type", "Aqua");
        value_add(list, NULL, service("com.example.a", 12, 0, 0));
        value_add(dictionary, "services", list);
        list = NULL;
        value_add(reply, "domain", dictionary);
        dictionary = NULL;
    }
    value_free(list);
    value_free(dictionary);
    if (cut) {
        value_add_bool(reply, "truncated", true);
    }
    return reply;
}

/* ---- tests ---- */

static void test_parse(void)
{
    static const char *const bad[] = {
        "", "-1", "+1", " 1", "1 ", "01", "1x", "0x1", "18446744073709551616"};
    uint64_t n = 0;
    int32_t code = 0;

    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        CHECK(!parse_number(bad[i], UINT64_MAX, &n));
    }
    CHECK(parse_number("18446744073709551615", UINT64_MAX, &n) && n == UINT64_MAX);
    CHECK(parse_number("0", 0, &n) && n == 0);
    CHECK(parse_number("31", 31, &n) && !parse_number("32", 31, &n));
    CHECK(!parse_number("9", 5, &n));
    CHECK(parse_signal("9") == 9 && parse_signal("SIGKILL") == SIGKILL);
    CHECK(parse_signal("term") == SIGTERM && parse_signal("sigHUP") == SIGHUP);
    CHECK(parse_signal("0") == 0 && parse_signal("32") == 0 && parse_signal("-9") == 0);
    CHECK(parse_signal("SIG") == 0 && parse_signal("") == 0 && parse_signal("SIGSIGHUP") == 0);
    CHECK(parse_limit("unlimited", &n) && n == LIMIT_UNLIMITED);
    CHECK(parse_limit("9223372036854775806", &n) && !parse_limit("9223372036854775807", &n));
    CHECK(parse_error_code("0xffffffff", &code) && code == -1);
    CHECK(parse_error_code("0x1000000A", &code) && code == 0x1000000a);
    CHECK(parse_error_code("-2147483648", &code) && code == INT32_MIN);
    CHECK(!parse_error_code("2147483648", &code) && !parse_error_code("0x100000000", &code));
    CHECK(!parse_error_code("0x", &code) && !parse_error_code("-0x1", &code));
    CHECK(!parse_error_code("0xg", &code) && !parse_error_code("--1", &code));
}

static void test_output(void)
{
    static const struct {
        const char *text;
        const char *want;
    } cases[] = {
        {"plain \xc3\xa9 \xe2\x82\xac \xf0\x9f\x98\x80",
         "plain \xc3\xa9 \xe2\x82\xac \xf0\x9f\x98\x80"},
        {"a\nb\tc\r", "a\\nb\\tc\\x0d"},
        {"\x1b[2J\x7f", "\\x1b[2J\\x7f"},
        {"\xc2\x9b", "\\xc2\\x9b"}, /* CSI as a character */
        {"\x9b", "\\x9b"},          /* and as a byte */
        {"\xc0\x80", "\\xc0\\x80"}, /* longer than need be */
        {"\xe0\x80\x9b", "\\xe0\\x80\\x9b"},
        {"\xed\xa0\x80", "\\xed\\xa0\\x80"}, /* a surrogate */
        {"\xf4\x90\x80\x80", "\\xf4\\x90\\x80\\x80"},
        {"\xe2\x80\xaetxt", "\\xe2\\x80\\xaetxt"}, /* right to left */
        {"\xe2\x82", "\\xe2\\x82"},                /* cut short */
        {"%s%n", "%s%n"},
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        char *text = NULL;
        size_t length;
        FILE *file = open_memstream(&text, &length);

        output(file, "<%s>", cases[i].text);
        fclose(file);
        CHECK(length == strlen(cases[i].want) + 2 &&
              memcmp(text + 1, cases[i].want, length - 2) == 0);
        free(text);
    }
}

static void test_values(void)
{
    struct value *dictionary = value_new(VALUE_DICTIONARY);
    int64_t number = 7;
    uint64_t natural = 7;

    value_add_uint64(dictionary, "large", (uint64_t)INT64_MAX + 1);
    value_add_int64(dictionary, "negative", -1);
    value_add_uint64(dictionary, "good", 5);
    /* A number that does not fit is not there, and never another number. */
    CHECK(!value_get_int64(dictionary, "large", &number) && number == 7);
    CHECK(!value_get_uint64(dictionary, "negative", &natural) && natural == 7);
    CHECK(value_get_int64(dictionary, "good", &number) && number == 5);
    CHECK(!value_get_int64(dictionary, "absent", &number) && !value_get_int64(NULL, "", &number));
    value_free(dictionary);
}

static void test_requests(void)
{
    fake.answer = answer_all;
    fake.euid = 501;
    CHECK(run("bootout", "gui/501/a", NULL) == 0 && asked("op=bootout target=gui/501/a;"));
    CHECK(run("bootout", "user/501", NULL) == 0 && asked("op=bootout target=user/501;"));
    CHECK(run("kickstart", "gui/501/a", NULL) == 0 &&
          asked("op=kickstart target=gui/501/a kill=false;") && fake.out[0] == '\0');
    CHECK(run("kickstart", "-kp", "gui/501/a", NULL) == 0 &&
          asked("op=kickstart target=gui/501/a kill=true;") && strcmp(fake.out, "4711\n") == 0);
    CHECK(run("kickstart", "-k", "-p", "--", "system/a", NULL) == 0 &&
          asked("op=kickstart target=system/a kill=true;"));
    CHECK(run("kill", "SIGTERM", "system/a", NULL) == 0 &&
          asked("op=kill target=system/a signal=15;"));
    CHECK(run("bootstrap", "system", NULL) == 0 && asked("op=bootstrap target=system;"));
    CHECK(run("setenv", "A", "b=c", NULL) == 0 && asked("op=setenv name=A value=b=c;"));
    CHECK(run("setenv", "A", "", NULL) == 0 && asked("op=setenv name=A value=;"));
    CHECK(run("unsetenv", "A", NULL) == 0 && asked("op=unsetenv name=A;"));
    CHECK(run("getenv", "A", NULL) == 0 && asked("op=getenv name=A;") && printed("a b\\tc\n"));
    CHECK(run("start", "a", NULL) == 0 && asked("op=start label=a;"));
    CHECK(run("stop", "a", NULL) == 0 && asked("op=stop label=a;"));
    CHECK(run("remove", "a", NULL) == 0 && asked("op=remove label=a;"));
    CHECK(run("enable", "gui/501/a", NULL) == 0 && asked("op=enable target=gui/501/a;"));
    CHECK(run("disable", "gui/501/a", NULL) == 0 && asked("op=disable target=gui/501/a;"));
    CHECK(fake.err[0] == '\0');
    fake.euid = 0;
    CHECK(run("remove", "a", NULL) == 0 && asked("op=remove target=system label=a;"));
    CHECK(run("list", NULL) == 0 && asked("op=list target=system;"));
    CHECK(run("getenv", "A", NULL) == 0 && asked("op=getenv target=system name=A;"));
    CHECK(run("limit", "maxfiles", "10", NULL) == 0 &&
          asked("op=limit target=system name=maxfiles soft=10u hard=10u;"));
    CHECK(run("limit", "maxfiles", "10", "unlimited", NULL) == 0 &&
          asked("op=limit target=system name=maxfiles soft=10u hard=9223372036854775807u;"));
}

static void test_reboot(void)
{
    static const struct {
        const char *name;
        const char *asked;
    } modes[] = {
        {NULL, "op=reboot target=system mode=restart;"},
        {"system", "op=reboot target=system mode=restart;"},
        {"halt", "op=reboot target=system mode=halt;"},
        {"userspace", "op=reboot target=system mode=userspace;"},
        {"logout", "op=reboot target=system mode=logout;"},
        {"apps", "op=reboot target=system mode=apps;"},
    };
    static const int64_t refusals[] = {EPERM, EINVAL, ENOTSUP, EALREADY, ENOMEM, -1, 100000};

    for (size_t i = 0; i < sizeof(modes) / sizeof(modes[0]); i++) {
        fake.answer = answer_bare;
        CHECK(run("reboot", modes[i].name, NULL) == 0 && asked(modes[i].asked));
        CHECK(fake.out[0] == '\0' && fake.err[0] == '\0');
        fake.answer = answer_error;
        for (size_t j = 0; j < sizeof(refusals) / sizeof(refusals[0]); j++) {
            error_number = refusals[j];
            CHECK(run("reboot", modes[i].name, NULL) ==
                      (refusals[j] > 0 && refusals[j] < 256 ? refusals[j] : 1) &&
                  asked(modes[i].asked));
            CHECK(said(modes[i].name != NULL ? modes[i].name : "system") && said("reason: ") &&
                  fake.out[0] == '\0');
        }
    }
    fake.send_error = EPIPE;
    CHECK(run("reboot", NULL) == 1 && said("no answer from launchd"));
    fake.send_error = 0;
}

static void test_printing(void)
{
    fake.answer = answer_all;
    CHECK(run("print", "gui/501/a", NULL) == 0);
    CHECK(strcmp(fake.out, "gui/501/a = {\n\tlabel = a\n\tpid = 12\n\tlast exit code = 3\n"
                           "\tthrottle interval = 10000 ms\n\tenvironment = {\n"
                           "\t\tPATH = /bin\\x1b]0;evil\\x07\n\t}\n}\n") == 0);
    CHECK(run("print", "gui/501", NULL) == 0);
    CHECK(strcmp(fake.out, "gui/501 = {\n\ttype = Aqua\n\tservices = {\n"
                           "\t\t12\t0\tcom.example.a\n\t}\n}\n") == 0);
    CHECK(run("print-disabled", "gui/501", NULL) == 0);
    CHECK(strcmp(fake.out, "disabled services = {\n\t\"com.example.off\" => disabled\n"
                           "\t\"com.example.\\\"on\\\"\" => enabled\n}\n") == 0);
    CHECK(fake.err[0] == '\0');
    state_problem = "it is too large";
    CHECK(run("print-disabled", "gui/501", NULL) == 0 && printed("com.example.off") &&
          said("gui/501: some saved settings do not count: it is too large\n"));
    state_problem = "it could not be read";
    state_problem_error = EIO;
    CHECK(run("print-disabled", "gui/501", NULL) == 0 &&
          said("do not count: it could not be read: Input/output error"));
    state_problem = NULL;
    state_problem_error = 0;
    CHECK(run("blame", "gui/501/a", NULL) == 0 && printed("loaded\\nwith RunAtLoad\n"));
    CHECK(run("list", NULL) == 0);
    CHECK(strcmp(fake.out, "PID\tStatus\tLabel\n12\t0\tcom.example.a\n-\t78\tcom.example.b\n"
                           "-\t-9\tcom.example.c\n") == 0);
    CHECK(run("list", "com.example.a", NULL) == 0);
    CHECK(strcmp(fake.out, "{\n\t\"Label\" = \"com.example.a\";\n\t\"LastExitStatus\" = 768;\n"
                           "\t\"PID\" = 12;\n\t\"Program\" = \"/bin/a\";\n"
                           "\t\"ProgramArguments\" = (\n\t\t\"a\";\n\t\t\"\\\"b\\\"\";\n\t);\n"
                           "};\n") == 0);
    CHECK(run("limit", NULL) == 0);
    CHECK(strcmp(fake.out, "\tcpu\tunlimited\tunlimited\n\tmaxfiles\t256\t1024\n") == 0);
    CHECK(run("limit", "maxfiles", NULL) == 0);
    CHECK(strcmp(fake.out, "\tmaxfiles\t256\t1024\n") == 0);
    CHECK(run("limit", "rss", NULL) == 1 && said("did not tell the limit rss"));

    /* A list that is cut is printed, and said to be. */
    cut = true;
    CHECK(run("list", NULL) == 1 && printed("com.example.c") && said("not complete"));
    CHECK(run("list", "a", NULL) == 1 && said("not complete"));
    CHECK(run("print", "system", NULL) == 1 && said("not complete"));
    CHECK(run("print-disabled", "system", NULL) == 1 && said("not complete"));
    CHECK(run("limit", NULL) == 1 && said("not complete"));
    cut = false;
}

/* Every command that asks launchd, with arguments that are right. */
static const char *const asking[][5] = {
    {"bootstrap", "gui/501"},
    {"bootout", "gui/501/a"},
    {"enable", "gui/501/a"},
    {"disable", "gui/501/a"},
    {"kickstart", "-kp", "gui/501/a"},
    {"kill", "9", "gui/501/a"},
    {"print", "gui/501"},
    {"print", "gui/501/a"},
    {"print-disabled", "gui/501"},
    {"blame", "gui/501/a"},
    {"list"},
    {"list", "a"},
    {"setenv", "A", "b"},
    {"getenv", "A"},
    {"unsetenv", "A"},
    {"limit"},
    {"limit", "cpu", "1", "2"},
    {"reboot"},
    {"start", "a"},
    {"stop", "a"},
    {"remove", "a"},
    {"submit", "-l", "a", "--", "/bin/a"},
};
#define ASKING (sizeof(asking) / sizeof(asking[0]))

static int run_asking(size_t i)
{
    char *argv[7] = {(char *)(uintptr_t) "launchctl"};
    int argc = 1;

    for (size_t j = 0; j < 5 && asking[i][j] != NULL; j++) {
        argv[argc++] = (char *)(uintptr_t)asking[i][j];
    }
    return run_arguments(argc, argv);
}

static void test_errors(void)
{
    static const int64_t numbers[] = {1,   3,   37,  112, 113,       119,
                                      134, 255, 256, -1,  INT64_MIN, INT64_MAX};

    for (size_t i = 0; i < ASKING; i++) {
        fake.answer = answer_error;
        for (size_t j = 0; j < sizeof(numbers) / sizeof(numbers[0]); j++) {
            int64_t n = error_number = numbers[j];
            char text[32];

            snprintf(text, sizeof(text), "(%lld)", (long long)n);
            CHECK(run_asking(i) == (n > 0 && n < 256 ? n : 1));
            CHECK(said(text) && said(asking[i][0]) && fake.out[0] == '\0');
            CHECK(said("reason: because \\x1b[31mred"));
            CHECK(fake.requests == 1);
        }
        fake.answer = answer_ok;
        fake.send_error = EPIPE;
        CHECK(run_asking(i) == 1 && said("no answer from launchd") && fake.out[0] == '\0');
        fake.send_error = 0;
    }
    error_number = 113;
    fake.answer = answer_error;
    CHECK(run("blame", "system/a", NULL) == 113 && said("blame system/a: no such service (113)"));

    /* What says too little is no success. */
    fake.answer = answer_unsaved;
    CHECK(run("enable", "system/a", NULL) == 1 && said("not saved") &&
          said("reason: Read-only file system"));
    CHECK(run("disable", "system/a", NULL) == 1 && said("not saved"));
    fake.answer = answer_bare;
    CHECK(run("enable", "system/a", NULL) == 1 && said("not saved"));
    CHECK(run("kickstart", "-p", "system/a", NULL) == 1 && said("which process"));
    CHECK(run("getenv", "A", NULL) == 1 && run("blame", "system/a", NULL) == 1);
    CHECK(run("list", NULL) == 1 && run("list", "a", NULL) == 1 && run("limit", NULL) == 1);
    CHECK(run("print", "system", NULL) == 1 && run("print", "system/a", NULL) == 1);
    CHECK(run("print-disabled", "system", NULL) == 1);
}

static int bad_reply_kind;

static struct value *answer_bad(int nth, const struct value *request)
{
    struct value *reply = value_new(VALUE_DICTIONARY);

    (void)nth;
    (void)request;
    switch (bad_reply_kind) {
    case 0: /* empty */
        return reply;
    case 1: /* no dictionary */
        value_free(reply);
        return value_bytes(VALUE_STRING, "x", 1);
    case 2: /* of another version */
        value_add_uint64(reply, "version", 2);
        value_add_int64(reply, "error", 0);
        return reply;
    default: /* an error of another type */
        value_add_uint64(reply, "version", 1);
        value_add_string(reply, "error", "0");
        return reply;
    }
}

static void test_bad_replies(void)
{
    fake.answer = answer_bad;
    for (size_t i = 0; i < ASKING; i++) {
        for (bad_reply_kind = 0; bad_reply_kind < 4; bad_reply_kind++) {
            CHECK(run_asking(i) == 1 && said("cannot be understood") && fake.out[0] == '\0');
        }
    }
}

static void test_bad_arguments(void)
{
    static const char *const bad[][6] = {
        {"bootstrap"},
        {"bootstrap", "gui/501/a"},
        {"bootstrap", "nowhere"},
        {"bootout"},
        {"bootout", "gui/501/a", "/tmp/a"},
        {"enable"},
        {"enable", "gui/501"},
        {"enable", "gui/501/a", "b"},
        {"kickstart", "gui/501"},
        {"kickstart", "-x", "gui/501/a"},
        {"kickstart", "-k"},
        {"kill", "gui/501/a"},
        {"kill", "0", "gui/501/a"},
        {"kill", "09", "gui/501/a"},
        {"kill", "SIGNOT", "gui/501/a"},
        {"kill", "9", "gui/501"},
        {"print"},
        {"print", "gui/0501"},
        {"print", "gui/-1"},
        {"print-disabled", "gui/501/a"},
        {"blame", "gui/501"},
        {"list", "a", "b"},
        {"list", "a/b"},
        {"setenv", "A"},
        {"setenv", "", "b"},
        {"setenv", "A=", "b"},
        {"getenv"},
        {"limit", "nothing"},
        {"limit", "cpu", "-1"},
        {"limit", "cpu", "1k"},
        {"limit", "cpu", "1", "2", "3"},
        {"reboot", "now"},
        {"reboot", "system", "now"},
        {"error"},
        {"error", "x"},
        {"error", "hurd", "1"},
        {"load"},
        {"load", "-w"},
        {"load", "-S"},
        {"load", "-S", "Mars", "/tmp"},
        {"load", "-D", "mars"},
        {"load", "-D", "user"},
        {"start"},
        {"start", ""},
        {"submit", "-l", "a"},
        {"submit", "--", "a"},
        {"submit", "-l", "a/b", "a"},
        {"submit", "-l", "a", "\x01"},
        {"submit", "-l", "a", "\xff"},
        {"submit", "-l", "a", "\xef\xbf\xbf"},
        {"help", "a", "b"},
        {"nonsense"},
        {"\x1b[31m"},
    };
    static const char *const unsupported[][4] = {
        {"attach", "system/a"},
        {"version"},
        {"bsexec", "1", "ls"},
        {"managerpid"},
        {"reboot", "-s"},
        {"list", "-x"},
        {"load", "-S", "LoginWindow", "/tmp"},
        {"print", "login/100001"},
    };

    char *only_name[] = {(char *)(uintptr_t) "launchctl", NULL};

    fake.answer = answer_ok;
    CHECK(run_arguments(1, only_name) == 64 && said("bootstrap"));
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        const char *const *a = bad[i];

        CHECK(run(a[0], a[1], a[2], a[3], a[4], a[5], NULL) == 64);
        CHECK(fake.requests == 0 && fake.out[0] == '\0' && !said("\x1b") && !said("\x01"));
    }
    for (size_t i = 0; i < sizeof(unsupported) / sizeof(unsupported[0]); i++) {
        const char *const *a = unsupported[i];

        CHECK(run(a[0], a[1], a[2], a[3], NULL) == 1 && said("not supported"));
        CHECK(fake.requests == 0 && fake.out[0] == '\0');
    }
}

static void test_error_command(void)
{
    CHECK(run("error", "2", NULL) == 0 && printed(strerror(2)));
    CHECK(run("error", "112", NULL) == 0 && printed("112: no such domain\n"));
    CHECK(run("error", "113", NULL) == 0 && printed("113: no such service\n"));
    CHECK(run("error", "119", NULL) == 0 && printed("disabled"));
    CHECK(run("error", "134", NULL) == 0 && printed("session"));
    CHECK(run("error", "posix", "113", NULL) == 1 && said("113: unknown error"));
    CHECK(run("error", "107", NULL) == 0);
    CHECK(run("error", "108", NULL) == 1 && fake.out[0] == '\0');
    CHECK(run("error", "0x10000003", NULL) == 0 && printed("268435459: (a Mach error)"));
    CHECK(run("error", "mach", "5", NULL) == 0 && printed("(a Mach error)"));
    CHECK(run("error", "bootstrap", "1102", NULL) == 0 && printed("(a bootstrap error)"));
    CHECK(run("error", "1102", NULL) == 0 && printed("(a bootstrap error)"));
    CHECK(run("error", "bootstrap", "7", NULL) == 1);
    CHECK(fake.requests == 0);
    CHECK(run("help", NULL) == 0 && printed("print-disabled <domain-target>") && printed("bsexec"));
    CHECK(run("help", "kill", NULL) == 0 && printed("<signal>"));
    CHECK(run("help", "bsexec", NULL) == 1 && said("not supported"));
}

static void test_submit(void)
{
    char *large = malloc(2 * PLIST_FILE_MAX);

    fake.answer = answer_ok;
    fake.euid = 501;
    CHECK(run("submit", "-l", "a", "-p", "/bin/<x>", "-o", "/o", "-e", "/e", "--", "x&y", "-l",
              "\r\xc3\xa9", NULL) == 0);
    CHECK(asked("op=submit plist;"));
    CHECK(strcmp(fake.plist,
                 "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<plist version=\"1.0\">\n<dict>\n"
                 "<key>Label</key><string>a</string>\n"
                 "<key>Program</key><string>/bin/&lt;x&gt;</string>\n"
                 "<key>ProgramArguments</key><array>\n<string>x&amp;y</string>\n"
                 "<string>-l</string>\n<string>&#13;\xc3\xa9</string>\n</array>\n"
                 "<key>StandardOutPath</key><string>/o</string>\n"
                 "<key>StandardErrorPath</key><string>/e</string>\n"
                 "<key>RunAtLoad</key><true/>\n"
                 "<key>KeepAlive</key><dict><key>SuccessfulExit</key><false/></dict>\n"
                 "</dict>\n</plist>\n") == 0);
    memset(large, '&', 2 * PLIST_FILE_MAX);
    large[PLIST_FILE_MAX - 1] = '\0';
    CHECK(run("submit", "-l", "a", large, NULL) == 64 && said("too long") && fake.requests == 0);
    /* launchd's limit is that of the whole request. */
    CHECK(run("setenv", "A", large, NULL) == 0);
    large[PLIST_FILE_MAX - 1] = '&';
    large[PLIST_FILE_MAX + 65536] = '\0';
    CHECK(run("setenv", "A", large, NULL) == 1 && said("too much for one request") &&
          fake.requests == 0);
    free(large);
}

/* The output cannot be written: that is no success. */
static void test_full_output(void)
{
    char *argv[] = {(char *)(uintptr_t) "launchctl", (char *)(uintptr_t) "list"};
    struct context c = {.platform = &fake_platform, .euid = 501, .root = ""};
    char *text = NULL;
    size_t length;

    if (access("/dev/full", W_OK) != 0) {
        return;
    }
    fake.answer = answer_all;
    c.out = fopen("/dev/full", "w");
    c.err = open_memstream(&text, &length);
    CHECK(launchctl_run(&c, 2, argv) == 1);
    fclose(c.out);
    fclose(c.err);
    CHECK(strstr(text, "cannot write the output") != NULL);
    free(text);
}

static void test_allocations(void)
{
    fake.euid = 501;
    fake.answer = answer_all;
    for (size_t i = 0; i < ASKING; i++) {
        for (long n = 1;; n++) {
            int status;

            allocation_failed = false;
            fail_at = n;
            status = run_asking(i);
            fail_at = 0;
            if (!allocation_failed) {
                CHECK(status == 0 && n > 1);
                break;
            }
            CHECK(status == 1 && said("out of memory") && fake.requests == 0);
        }
    }
}

/* ---- random replies ---- */

static uint64_t random_state;

static uint32_t random_next(void)
{
    random_state ^= random_state << 13;
    random_state ^= random_state >> 7;
    random_state ^= random_state << 17;
    return (uint32_t)(random_state >> 16);
}

static const char *random_string(void)
{
    static const char *const strings[] = {
        "",         "com.example.a", "x\nEVIL",  "\x1b[2J",      "\xc2\x9b[31m",
        "\xff\xfe", "%s%n",          "\"\\",     "\xe2\x80\xae", "a\rEVIL",
        "\xe2\x80", "cpu",           "\x7f\x08", "\xe2\x80\xa8q"};

    return strings[random_next() % (sizeof(strings) / sizeof(strings[0]))];
}

static const char *random_key(void)
{
    static const char *const keys[] = {"version",
                                       "error",
                                       "reason",
                                       "saved",
                                       "disabled",
                                       "truncated",
                                       "pid",
                                       "domain",
                                       "service",
                                       "services",
                                       "because",
                                       "value",
                                       "limits",
                                       "name",
                                       "soft",
                                       "hard",
                                       "label",
                                       "program",
                                       "arguments",
                                       "endpoints",
                                       "environment",
                                       "throttle_ms",
                                       "last_exit_status",
                                       "last_exit_signal"};

    return random_next() % 8 == 0 ? random_string()
                                  : keys[random_next() % (sizeof(keys) / sizeof(keys[0]))];
}

static struct value *random_value(unsigned depth)
{
    static const int64_t numbers[] = {0, 1, -1, 9, 255, INT32_MAX, INT64_MIN, INT64_MAX};
    enum value_type type = (enum value_type)(random_next() % (VALUE_OTHER + 1));
    struct value *value;

    if (depth > 4 && type >= VALUE_ARRAY) {
        type = VALUE_STRING;
    }
    if (type == VALUE_STRING || type == VALUE_DATA) {
        const char *string = random_string();

        return value_bytes(type, string, strlen(string));
    }
    value = value_new(type);
    if (type == VALUE_BOOL) {
        value->u.boolean = random_next() % 2 == 0;
    }
    else if (type == VALUE_INT64) {
        value->u.int64 = numbers[random_next() % 8];
    }
    else if (type == VALUE_UINT64) {
        value->u.uint64 = (uint64_t)numbers[random_next() % 8];
    }
    else if (type != VALUE_OTHER) {
        for (uint32_t i = random_next() % 6; i > 0; i--) {
            value_add(value, type == VALUE_DICTIONARY ? random_key() : NULL,
                      random_value(depth + 1));
        }
    }
    return value;
}

static struct value *answer_random(int nth, const struct value *request)
{
    static const struct {
        const char *key;
        enum value_type type;
    } expected[] = {
        {"services", VALUE_ARRAY},     {"services", VALUE_DICTIONARY}, {"limits", VALUE_ARRAY},
        {"service", VALUE_DICTIONARY}, {"domain", VALUE_DICTIONARY},
    };
    struct value *reply;

    (void)nth;
    (void)request;
    if (random_next() % 8 == 0) {
        return random_value(0);
    }
    /* Mostly right at the top, so that what is below is read. */
    reply = reply_error(random_next() % 8 == 0 ? (int64_t)random_next() : 0);
    for (uint32_t i = random_next() % 4; i > 0; i--) {
        size_t which = random_next() % 5;
        struct value *list = value_new(expected[which].type);

        for (uint32_t j = random_next() % 8; j > 0; j--) {
            value_add(list, list->type == VALUE_DICTIONARY ? random_key() : NULL, random_value(1));
        }
        value_add(reply, expected[which].key, list);
    }
    for (uint32_t i = random_next() % 8; i > 0; i--) {
        value_add(reply, random_key(), random_value(1));
    }
    return reply;
}

/* Printable characters, and no line that a text from outside began. */
static bool is_clean(const char *text)
{
    const unsigned char *bytes = (const unsigned char *)text;
    size_t length = strlen(text);

    for (size_t i = 0; i < length;) {
        unsigned c;
        size_t size = utf8_decode(bytes + i, length - i, &c);

        if (size == 0 || (c < 0x20 && c != '\n' && c != '\t') || (c >= 0x7f && c < 0xa0) ||
            (c >= 0x2028 && c <= 0x202e)) {
            return false;
        }
        i += size;
    }
    return strstr(text, "\nEVIL") == NULL;
}

static void test_random_replies(void)
{
    const char *rounds = getenv("FUZZ_ROUNDS");
    const char *seed = getenv("FUZZ_SEED");
    long count = rounds != NULL ? atol(rounds) : 40000;

    random_state = 0x9e3779b97f4a7c15u ^ (seed != NULL ? strtoull(seed, NULL, 10) : 1);
    fake.answer = answer_random;
    for (long i = 0; i < count; i++) {
        fake.euid = i % 2 == 0 ? 0 : 501;
        (void)run_asking(random_next() % ASKING);
        CHECK(is_clean(fake.out) && is_clean(fake.err));
    }
}

static struct value *answer_deep(int nth, const struct value *request)
{
    struct value *reply = reply_ok();
    struct value *value = value_new(VALUE_DICTIONARY);

    (void)nth;
    (void)request;
    for (int i = 0; i < 200000; i++) {
        struct value *outer = value_new(i % 2 == 0 ? VALUE_ARRAY : VALUE_DICTIONARY);

        value_add(outer, i % 2 == 0 ? NULL : "k", value);
        value = outer;
    }
    value_add(reply, "domain", value);
    return reply;
}

static struct value *answer_huge(int nth, const struct value *request)
{
    struct value *reply = reply_ok();
    struct value *list = value_new(VALUE_ARRAY);

    (void)nth;
    (void)request;
    for (int i = 0; i < 300000; i++) {
        value_add(list, NULL, service("a", i, 0, 0));
    }
    value_add(reply, "services", list);
    return reply;
}

static void test_large_replies(void)
{
    fake.answer = answer_deep;
    CHECK(run("print", "system", NULL) == 0 && printed("nested too deeply"));
    fake.answer = answer_huge;
    CHECK(run("list", NULL) == 0 && printed("\n299999\t0\ta\n"));
}

int main(int argc, char **argv)
{
    /* No standard directory of this machine is read. */
    snprintf(fake.root, sizeof(fake.root), "%s/none", argc > 1 ? argv[1] : "/nonexistent");
    snprintf(fake.home, sizeof(fake.home), "/home");
    test_parse();
    test_output();
    test_values();
    test_requests();
    test_reboot();
    test_printing();
    test_errors();
    test_bad_replies();
    test_bad_arguments();
    test_error_command();
    test_submit();
    test_full_output();
    test_allocations();
    test_random_replies();
    test_large_replies();
    if (argc > 1) {
        run_files_tests(argv[1]);
    }
    free(fake.out);
    free(fake.err);
    printf("launchctl: %d checks, %d failed\n", checks, failures);
    return failures == 0 && argc > 1 ? 0 : 1;
}
