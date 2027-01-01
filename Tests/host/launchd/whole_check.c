/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Control requests to the whole runtime, as launchctl sends them: a fixed story, then
 * random requests of several users among exits, slow disks, failed starts and refused
 * memory. Every request gets exactly one reply, and nothing is left at the end.
 */

#include "check.h"
#include "control.h"
#include "fake_platform.h"
#include "manage.h"
#include "message.h"
#include "store.h"

#include <errno.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>

#define REPLIES 4096

static struct fake_platform f;
static struct runtime rt;
static struct message m;
static void (*handle)(void *handler, const struct control_request *request);
static void *handler;
static unsigned char replied[REPLIES];
static unsigned sent;
static unsigned answered;
static unsigned dropped;
static char *last; /* text of the last reply */

static void take_reply(void *ctx, uint64_t reply, const unsigned char *bytes, size_t length)
{
    (void)ctx;
    if (reply == 0 || reply > sent || replied[reply - 1] != 0) {
        CHECK(!"a reply right is used once");
        return;
    }
    replied[reply - 1] = 1;
    answered++;
    dropped += bytes == NULL;
    free(last);
    last = bytes != NULL ? reply_text(bytes, length, reply) : NULL;
    CHECK(bytes == NULL || last != NULL);
}

static void attach(void *ctx, void (*to)(void *handler, const struct control_request *request),
                   void *with)
{
    (void)ctx;
    handle = to;
    handler = with;
}

static void open_world(void)
{
    fake_platform_init(&f);
    f.p.control_attach = attach;
    f.p.control_reply = take_reply;
    f.now_ms = 1000;
    memset(replied, 0, sizeof(replied));
    sent = 0;
    answered = 0;
    dropped = 0;
    CHECK_INT(runtime_init(&rt, &f.p, NULL, 0), 0);
    CHECK_INT(runtime_load(&rt), 0);
    message_init(&m);
}

static void close_world(void)
{
    runtime_free(&rt);
    CHECK(handle == NULL);
    CHECK_INT(answered, sent);
    CHECK_INT(f.live, 0);
    CHECK_INT(fake_live_ports(&f), 0);
    CHECK_INT(fake_bad_releases(&f), 0);
    fake_platform_free(&f);
    message_free(&m);
    free(last);
    last = NULL;
}

static void begin(void)
{
    message_begin(&m, sent + 1);
    message_add(&m, "version", "u", (uint64_t)1, NULL);
}

static void send(uid_t euid, uint64_t scope)
{
    struct control_request request = {
        .bytes = m.bytes, .length = m.length, .euid = euid, .pid = 4242, .scope = scope};

    request.reply = ++sent;
    handle(handler, &request);
}

static void turn(void)
{
    runtime_turn(&rt, 0);
}

static void expect(int line, const char *want)
{
    checks++;
    if (last == NULL || strcmp(last, want) != 0) {
        failures++;
        printf("%s:%d: failed: got %s\n    want %s\n", __FILE__, line,
               last != NULL ? last : "nothing", want);
    }
}

#define ASK(euid, want, ...)                                                                       \
    do {                                                                                           \
        begin();                                                                                   \
        message_add(&m, __VA_ARGS__, NULL);                                                        \
        send(euid, 0);                                                                             \
        turn();                                                                                    \
        if (f.state_running) {                                                                     \
            fake_state_end(&f, f.state_write ? 0 : ENOENT, NULL);                                  \
            turn();                                                                                \
        }                                                                                          \
        expect(__LINE__, want);                                                                    \
    } while (0)

static const char job[] = "<plist><dict><key>Label</key><string>j</string>"
                          "<key>ProgramArguments</key><array><string>/bin/j</string></array>"
                          "<key>MachServices</key><dict><key>svc.j</key><true/></dict>"
                          "</dict></plist>";

static void test_story(void)
{
    char want[256];

    open_world();
    ASK(0, "{version:1u error:0}", "op", "s", "bootstrap", "target", "s", "gui/501");
    ASK(501, "{version:1u error:0 label:\"j\" disabled:false}", "op", "s", "bootstrap", "target",
        "s", "gui/501", "plist", "d", job, sizeof(job) - 1);
    begin();
    message_add(&m, "op", "s", "kickstart", "target", "s", "gui/501/j", NULL);
    send(501, 0);
    turn();
    snprintf(want, sizeof(want), "{version:1u error:0 pid:%d}", (int)f.last_pid);
    expect(__LINE__, want);
    CHECK_INT(f.last_uid, 501);
    snprintf(want, sizeof(want), "{version:1u error:0 services:[{label:\"j\" pid:%d}]}",
             (int)f.last_pid);
    ASK(0, want, "op", "s", "list", "target", "s", "gui/501");
    ASK(501, "{version:1u error:0 saved:true}", "op", "s", "disable", "target", "s", "user/501/j");
    ASK(501, "{version:1u error:0 services:{j:true}}", "op", "s", "print-disabled", "target", "s",
        "gui/501");
    ASK(0, "{version:1u error:0}", "op", "s", "limit", "name", "s", "maxfiles", "soft", "u",
        (uint64_t)5, "hard", "u", UINT64_MAX);
    ASK(0, "{version:1u error:0 limits:[{name:\"maxfiles\" soft:5u hard:18446744073709551615u}]}",
        "op", "s", "limit", "name", "s", "maxfiles");
    /* It has to end first. */
    begin();
    message_add(&m, "op", "s", "bootout", "target", "s", "gui/501", NULL);
    send(501, 0);
    turn();
    CHECK_INT(answered, sent - 1);
    fake_exit_child(&f, f.last_pid, 0);
    turn();
    expect(__LINE__, "{version:1u error:0}");
    CHECK_INT(answered, sent);
    close_world();
    CHECK_INT(dropped, 0);
}

static const char *pick(const char *const *from, size_t count, uint32_t *seed)
{
    return from[next_random(seed) % count];
}
#define PICK(list) pick(list, sizeof(list) / sizeof(list[0]), &seed)

static const char *const domains[] = {"system", "user/501", "gui/501", "user/502", "gui/502"};
static const char *const ops[] = {
    "bootstrap", "bootstrap",      "bootstrap", "bootout", "enable", "disable",  "kickstart",
    "kickstart", "kill",           "print",     "blame",   "list",   "submit",   "remove",
    "start",     "print-disabled", "stop",      "setenv",  "getenv", "unsetenv", "limit"};
static const char *const labels[] = {"a", "b", "c"};
static const char *const extras[] = {
    "",
    "<key>RunAtLoad</key><true/>",
    "<key>KeepAlive</key><true/>",
    "<key>KeepAlive</key><true/><key>ThrottleInterval</key><integer>1</integer>",
    "<key>LaunchOnlyOnce</key><true/><key>RunAtLoad</key><true/>",
    "<key>Disabled</key><true/><key>RunAtLoad</key><true/>",
    "<key>MachServices</key><dict><key>svc.x</key><true/></dict>",
    "<key>ExitTimeOut</key><integer>1</integer>"};
static const uid_t uids[] = {0, 0, 0, 501, 502};

static void random_request(uint32_t *state)
{
    uint32_t seed = *state;
    const char *op = PICK(ops);
    const char *domain = PICK(domains);
    const char *label = PICK(labels);
    uid_t uid = uids[next_random(&seed) % 5];
    bool of_service =
        strcmp(op, "enable") == 0 || strcmp(op, "disable") == 0 || strcmp(op, "kickstart") == 0 ||
        strcmp(op, "kill") == 0 || strcmp(op, "blame") == 0 ||
        ((strcmp(op, "print") == 0 || strcmp(op, "bootout") == 0) && next_random(&seed) % 4 != 0);
    char target[64];

    snprintf(target, sizeof(target), of_service ? "%s/%s" : "%s", domain, label);
    begin();
    message_add(&m, "op", "s", op, "target", "s", target, NULL);
    if (strcmp(op, "submit") == 0 ||
        (strcmp(op, "bootstrap") == 0 && next_random(&seed) % 4 != 0)) {
        char plist[1024];

        snprintf(plist, sizeof(plist),
                 "<plist><dict><key>Label</key><string>%s</string><key>Program</key>"
                 "<string>/bin/j</string><key>LimitLoadToSessionType</key><array>"
                 "<string>Aqua</string><string>Background</string></array>%s</dict></plist>",
                 label, PICK(extras));
        message_add(&m, "plist", "d", plist, strlen(plist), NULL);
    }
    else if (strcmp(op, "kickstart") == 0) {
        message_add(&m, "kill", "b", (int)(next_random(&seed) % 2), NULL);
    }
    else if (strcmp(op, "kill") == 0) {
        message_add(&m, "signal", "i", (int64_t)(1 + next_random(&seed) % 31), NULL);
    }
    else if (strcmp(op, "remove") == 0 || strcmp(op, "start") == 0 || strcmp(op, "stop") == 0) {
        message_add(&m, "label", "s", label, NULL);
    }
    else if (strcmp(op, "limit") == 0) {
        begin();
        message_add(&m, "op", "s", op, "name", "s", "core", "soft", "u",
                    (uint64_t)(next_random(&seed) % 9), "hard", "u",
                    (uint64_t)(next_random(&seed) % 9), NULL);
    }
    else if (strstr(op, "env") != NULL) {
        message_add(&m, "name", "s", label, "value", "s", "v", NULL);
    }
    send(uid, 0);
    *state = seed;
}

static void random_event(uint32_t *state)
{
    uint32_t seed = *state;

    switch (next_random(&seed) % 9) {
    case 0:
        f.now_ms += next_random(&seed) % 40000;
        break;
    case 1:
        f.spawn_error = next_random(&seed) % 2 != 0 ? EAGAIN : EACCES;
        break;
    case 2:
        f.spawn_error = 0;
        break;
    case 3:
        if (f.state_running) {
            static const int errors[] = {0, ENOENT, EROFS, 0};
            int error = errors[next_random(&seed) % 4];

            fake_state_end(&f, error,
                           error == 0 && !f.state_write
                               ? "<plist><dict><key>a</key><true/></dict></plist>"
                               : NULL);
        }
        break;
    case 4:
        f.hold_set_up = next_random(&seed) % 2 != 0;
        break;
    case 5:
        f.state_error = next_random(&seed) % 4 == 0 ? ENOENT : 0;
        break;
    default:
        for (size_t i = 0; i < f.nchildren; i++) {
            struct fake_child *c = &f.children[i];

            if (!c->exited && !c->reaped && next_random(&seed) % 3 == 0) {
                if (next_random(&seed) % 4 == 0 && c->set_up_due) {
                    fake_fail_child(&f, c->pid, "exec", ENOENT);
                }
                else {
                    fake_exit_child(&f, c->pid, (int)(next_random(&seed) % 3) << 8);
                }
            }
        }
        break;
    }
    *state = seed;
}

static void test_random(uint32_t seed, bool no_memory)
{
    open_world();
    for (unsigned i = 0; i < 1500; i++) {
        if (no_memory && next_random(&seed) % 4 == 0) {
            f.fail_at = f.alloc_calls + 1 + (long)(next_random(&seed) % 12);
        }
        if (next_random(&seed) % 2 == 0) {
            random_request(&seed);
        }
        else {
            random_event(&seed);
        }
        if (next_random(&seed) % 3 != 0) {
            turn();
        }
        f.fail_at = 0;
    }
    if (next_random(&seed) % 2 == 0) {
        fake_add_signal(&f, SIGTERM);
        turn();
        random_request(&seed);
        random_event(&seed);
        turn();
    }
    close_world();
}

void run_whole_tests(void)
{
    test_story();
    for (uint32_t seed = 1; seed <= 300; seed++) {
        test_random(seed, seed % 2 == 0);
    }
}
