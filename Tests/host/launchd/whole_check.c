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

static int take_reply(void *ctx, uint64_t reply, const unsigned char *bytes, size_t length)
{
    (void)ctx;
    if (reply == 0 || reply > sent || replied[reply - 1] != 0) {
        CHECK(!"a reply right is used once");
        return 0;
    }
    replied[reply - 1] = 1;
    answered++;
    dropped += bytes == NULL;
    free(last);
    last = bytes != NULL ? reply_text(bytes, length, reply) : NULL;
    CHECK(bytes == NULL || last != NULL);
    return 0;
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

/* ---- the end ---- */

static pid_t start_job(const char *target, const char *label, const char *keys)
{
    char plist[512];
    char want[128];

    snprintf(plist, sizeof(plist),
             "<plist><dict><key>Label</key><string>%s</string><key>Program</key>"
             "<string>/bin/j</string><key>RunAtLoad</key><true/>%s</dict></plist>",
             label, keys);
    snprintf(want, sizeof(want), "{version:1u error:0 label:\"%s\" disabled:false}", label);
    ASK(0, want, "op", "s", "bootstrap", "target", "s", target, "plist", "d", plist, strlen(plist));
    return f.last_pid;
}

static bool asked(pid_t pid)
{
    const struct fake_child *c = fake_child_of(&f, pid);

    return c != NULL && c->terminated;
}

static bool killed(pid_t pid)
{
    const struct fake_child *c = fake_child_of(&f, pid);

    return c != NULL && c->killed;
}

/* How the job j ends, after a minute; whether KeepAlive starts it again. */
static bool comes_back(const char *keys, bool stop, int status, uint32_t space, uint64_t code)
{
    pid_t pid;
    bool back;

    open_world();
    pid = start_job("system", "j", keys);
    f.now_ms += 60000;
    turn();
    if (stop) {
        ASK(0, "{version:1u error:0}", "op", "s", "stop", "label", "s", "j");
    }
    for (size_t i = 0; i < f.nchildren; i++) {
        if (f.children[i].pid == pid) {
            f.children[i].reason.space = space;
            f.children[i].reason.code = code;
        }
    }
    fake_exit_child(&f, pid, status);
    turn();
    turn();
    back = f.last_pid != pid;
    close_world();
    return back;
}

/* What is a success and what a crash, of a job that says when it is busy and of others. */
static void test_keep_alive_ends(void)
{
#define UNLESS_SUCCESS "<key>KeepAlive</key><dict><key>SuccessfulExit</key><false/></dict>"
#define AFTER_CRASH "<key>KeepAlive</key><dict><key>Crashed</key><true/></dict>"
#define PRESSURED "<key>EnablePressuredExit</key><true/>"
#define TRANSACTIONS "<key>EnableTransactions</key><true/>"
    CHECK(!comes_back(PRESSURED UNLESS_SUCCESS, false, 0, 0, 0));
    CHECK(comes_back(PRESSURED UNLESS_SUCCESS, false, 3 << 8, 0, 0));
    CHECK(!comes_back(PRESSURED UNLESS_SUCCESS, false, SIGKILL, 1, 9));
    /* Memory was so short that a busy one had to go; and somebody's kill -9. */
    CHECK(comes_back(PRESSURED UNLESS_SUCCESS, false, SIGKILL, 1, 7));
    CHECK(comes_back(PRESSURED UNLESS_SUCCESS, false, SIGKILL, 2, 9));
    CHECK(comes_back(UNLESS_SUCCESS, false, SIGKILL, 1, 9));
    CHECK(!comes_back(TRANSACTIONS UNLESS_SUCCESS, true, SIGKILL, 0, 0));
    CHECK(comes_back(TRANSACTIONS UNLESS_SUCCESS, true, SIGABRT, 0, 0));

    CHECK(comes_back(AFTER_CRASH, false, SIGABRT, 0, 0));
    CHECK(!comes_back(AFTER_CRASH, true, SIGABRT, 0, 0));
    CHECK(!comes_back(AFTER_CRASH, false, SIGKILL, 0, 0));
}

/* A job of a user, two of the system and one process that is no job's: all in their order. */
static void test_reboot(void)
{
    pid_t user;
    pid_t kept;
    pid_t plain;
    struct fake_helper *disks;

    open_world();
    ASK(0, "{version:1u error:0}", "op", "s", "bootstrap", "target", "s", "gui/501");
    user = start_job("gui/501", "u", "");
    kept = start_job("system", "k", "<key>KeepAlive</key><true/>");
    plain = start_job("system", "p", "");
    f.strangers[f.nstrangers++] = 90001;

    ASK(501, "{version:1u error:1}", "op", "s", "reboot");
    CHECK(!rt.shutting_down);
    begin();
    message_add(&m, "op", "s", "reboot", "mode", "s", "halt", NULL);
    send(0, 0);
    expect(__LINE__, "{version:1u error:0}");
    CHECK(!asked(user) && !asked(kept) && !asked(plain)); /* the answer goes first */
    turn();
    CHECK(asked(user) && !asked(kept) && !asked(plain));
    begin();
    message_add(&m, "op", "s", "reboot", NULL);
    send(0, 0);
    CHECK(strstr(last, "error:114") != NULL || strstr(last, "error:37") != NULL);

    /* A service that ends while the users' jobs are asked does not come back. */
    fake_exit_child(&f, kept, 0);
    turn();
    CHECK_INT(f.last_pid, plain);
    CHECK(!asked(plain));
    fake_exit_child(&f, user, 0);
    turn();
    CHECK(asked(plain));
    CHECK_INT(f.nstrangers, 1);
    fake_exit_child(&f, plain, 0);
    turn();
    CHECK_INT(f.nstrangers, 0);
    for (int i = 0; i < 4 && fake_helper_of(&f, "launchd_unmount") == NULL; i++) {
        runtime_turn(&rt, -1);
    }
    disks = fake_helper_of(&f, "launchd_unmount");
    CHECK(disks != NULL);
    CHECK_INT(f.machine_ends, 0);
    if (disks != NULL) {
        fake_helper_ends(&f, disks, 0);
        turn();
        turn();
    }
    CHECK_INT(f.machine_ends, 1);
    CHECK(f.machine_halt && !f.machine_quick);
    close_world();
    CHECK_INT(fake_coalition_count(&f), 0);
}

/* Nobody ends by himself, and the disk hangs. */
static void test_reboot_that_hangs(void)
{
    uint64_t begun;
    pid_t user;
    pid_t plain;

    open_world();
    ASK(0, "{version:1u error:0}", "op", "s", "bootstrap", "target", "s", "gui/501");
    user = start_job("gui/501", "u", "<key>ExitTimeOut</key><integer>0</integer>");
    plain = start_job("system", "p", "<key>ExitTimeOut</key><integer>600</integer>");
    f.strangers[f.nstrangers++] = 90001;
    f.strangers_stay = true;
    begun = f.now_ms;
    ASK(0, "{version:1u error:0}", "op", "s", "reboot");
    while (!killed(user) && f.now_ms - begun < 100000) {
        runtime_turn(&rt, -1);
    }
    CHECK_INT(f.now_ms - begun, SHUTDOWN_USERS_MS - 2000);
    fake_exit_child(&f, user, SIGKILL);
    turn();
    CHECK(asked(plain) && !killed(plain));
    while (f.machine_ends == 0 && f.now_ms - begun < 100000) {
        runtime_turn(&rt, -1);
    }
    CHECK(killed(plain)); /* and it stays in the kernel */
    CHECK_INT(f.machine_ends, 1);
    CHECK(!f.machine_halt && f.machine_quick);
    CHECK(f.now_ms - begun <= SHUTDOWN_TOTAL_MS);
    f.machine_error = EPERM;
    runtime_run(&rt, 0);
    CHECK_INT(f.machine_ends, 3);
    CHECK_INT(rt.shutdown.state, SHUTDOWN_STAYED);
    close_world();
}

/* Each run has a coalition, and none is left, whatever becomes of the run. */
static void test_coalitions(void)
{
    open_world();
    ASK(0, "{version:1u error:0 label:\"j\" disabled:false}", "op", "s", "bootstrap", "target", "s",
        "system", "plist", "d", job, sizeof(job) - 1);
    for (int i = 0; i < 3000; i++) {
        sent = answered = 0;
        memset(replied, 0, 2);
        begin();
        message_add(&m, "op", "s", "kickstart", "target", "s", "system/j", NULL);
        f.spawn_error = i % 5 == 1 ? EACCES : 0;
        f.hold_set_up = i % 5 == 2;
        f.now_ms += 20000;
        send(0, 0);
        turn();
        if (i % 5 == 1) {
            continue;
        }
        CHECK_INT(fake_coalition_count(&f), 1);
        CHECK(fake_child_of(&f, f.last_pid)->coalition != 0);
        if (i % 5 == 2) {
            fake_fail_child(&f, f.last_pid, "exec", ENOENT);
        }
        else {
            fake_exit_child(&f, f.last_pid, i % 5 == 3 ? SIGSEGV : 0);
        }
        turn();
        CHECK_INT(fake_coalition_count(&f), 0);
    }
    f.spawn_error = 0;
    close_world();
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
/* Once in a while, as nothing else happens after it. */
#define REBOOT_IN 400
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

    if (next_random(&seed) % REBOOT_IN == 0) {
        begin();
        message_add(&m, "op", "s", "reboot", NULL);
        send(uid, 0);
        *state = seed;
        return;
    }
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
    test_keep_alive_ends();
    test_reboot();
    test_reboot_that_hangs();
    test_coalitions();
    for (uint32_t seed = 1; seed <= 300; seed++) {
        test_random(seed, seed % 2 == 0);
    }
}
